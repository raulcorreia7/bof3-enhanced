#include "console/memcard.h"

#include "base/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheat_settings.h"
#include "runtime/gameplay.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace runtime::detail
{
namespace
{

// Choice values in the table stay ints; the rng_mode field itself is typed.
int GetRngModeField(const Settings& s)
{
    return static_cast<int>(s.rng_mode);
}

void SetRngModeField(Settings& s, int v)
{
    switch (v)
    {
    case static_cast<int>(runtime::RngMode::Modern):
        s.rng_mode = runtime::RngMode::Modern;
        break;
    case static_cast<int>(runtime::RngMode::Lucky):
        s.rng_mode = runtime::RngMode::Lucky;
        break;
    case static_cast<int>(runtime::RngMode::RawModern):
        s.rng_mode = runtime::RngMode::RawModern;
        break;
    default:
        s.rng_mode = runtime::RngMode::Original;
        break;
    }
}

template <int Port, std::string Settings::* Field>
void SetCardNameField(Settings& s, std::string_view v)
{
    s.*Field = psx::CDiskCardStore::NormalizeCardName(Port, v);
}

template <std::size_t Slot> std::string GetRadialSlot(const Settings& s)
{
    return s.radial_slots[Slot];
}

template <std::size_t Slot> void SetRadialSlot(Settings& s, std::string_view v)
{
    s.radial_slots[Slot] = std::string(v);
}

constexpr std::array<ChoiceOption, 6> kFeedbackPresetChoices = {{
    {"vanilla_off", "Vanilla (Off)", static_cast<int>(FeedbackPreset::VanillaOff)},
    {"subtle_tactile", "Subtle Tactile", static_cast<int>(FeedbackPreset::SubtleTactile)},
    {"modern_impact", "Modern Impact", static_cast<int>(FeedbackPreset::ModernImpact)},
    {"arcade_heavy", "Arcade Heavy", static_cast<int>(FeedbackPreset::ArcadeHeavy)},
    {"haptics_only", "Haptics Only", static_cast<int>(FeedbackPreset::HapticsOnly)},
    {"custom", "Custom", static_cast<int>(FeedbackPreset::Custom)},
}};

constexpr std::array<ChoiceOption, 4> kMessageSpeedChoices = {{
    {"1", "1x", 1},
    {"2", "2x", 2},
    {"4", "4x", 4},
    {"instant", "Instant", kInstantMessageSpeed},
}};

constexpr std::array<ChoiceOption, 4> kRngChoices = {{
    {"original", "Legacy (PS1)", static_cast<int>(runtime::RngMode::Original)},
    {"modern", "Modern (Fair)", static_cast<int>(runtime::RngMode::Modern)},
    {"lucky", "Lucky (Assisted)", static_cast<int>(runtime::RngMode::Lucky)},
    {"raw_modern", "Modern (xoshiro)", static_cast<int>(runtime::RngMode::RawModern)},
}};

constexpr std::array<ChoiceOption, 4> kGlyphStyleChoices = {{
    {"auto", "Auto", 0},
    {"playstation", "PlayStation", 1},
    {"xbox", "Xbox", 2},
    {"switch", "Switch", 3},
}};

constexpr std::array<ChoiceOption, 3> kTouchLayoutChoices = {{
    {"compact", "Compact", 0},
    {"standard", "Standard", 1},
    {"spread", "Spread", 2},
}};

constexpr std::array<ChoiceOption, 2> kTouchStickModeChoices = {{
    {"dpad", "D-Pad", 0},
    {"analog", "Analog Stick", 1},
}};

constexpr std::array<ChoiceOption, 7> kGameplayPresetChoices = {{
    {"vanilla", "Vanilla", static_cast<int>(GameplayPreset::Vanilla)},
    {"modern", "Modern", static_cast<int>(GameplayPreset::Modern)},
    {"story", "Story", static_cast<int>(GameplayPreset::Story)},
    {"fast_grind", "Fast Grind", static_cast<int>(GameplayPreset::FastGrind)},
    {"hardcore", "Hardcore", static_cast<int>(GameplayPreset::Hardcore)},
    {"sandbox", "Sandbox", static_cast<int>(GameplayPreset::Sandbox)},
    {"custom", "Custom", static_cast<int>(GameplayPreset::Custom)},
}};

int GetGameplayPresetField(const Settings& s)
{
    return DetectGameplayPreset(s);
}

void SetGameplayPresetField(Settings& s, int v)
{
    ApplyGameplayPreset(s, v);
}

constexpr auto kGameplaySettings = std::to_array<SettingSpec>({
    {
        .id = "gameplay.mode_preset",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "mode_preset",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Game Mode Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
        .help = "Curated gameplay preset (vanilla, modern, story, fast_grind, hardcore, sandbox, "
                "or custom)",
        .menu_help = "Vanilla is retail PS1; Modern adds balanced QoL and scaling; Story skips "
                     "random battles with instant text; Fast Grind boosts rewards; Hardcore "
                     "raises challenge; Sandbox unlocks effortless exploration.",
        .default_int = static_cast<int>(GameplayPreset::Vanilla),
        .choices = kGameplayPresetChoices,
        .get_int = &GetGameplayPresetField,
        .set_int = &SetGameplayPresetField,
    },
    {
        .id = "qol.always_run",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "always_run",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Always Run",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep the game's auto-run option switched on",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::always_run>,
        .set_bool = &SetCheatBool<&CheatSettings::always_run>,
    },
    {
        .id = "qol.always_sort",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "always_sort",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Always Sort",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep inventory and ability lists sorted in the last chosen order",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::always_sort>,
        .set_bool = &SetCheatBool<&CheatSettings::always_sort>,
    },
    {
        .id = "gameplay.suspend_on_quit",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "suspend_on_quit",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Suspend and Resume on Quit",
        .apply_mode = ApplyMode::OnQuit,
        .vanilla_off = true,
        .help = "Save a suspend state on exit and resume on next launch",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::suspend_on_quit>,
        .set_bool = &SetBoolField<&Settings::suspend_on_quit>,
    },
    {
        .id = "gameplay.crash_backup_minutes",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "crash_backup_minutes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Crash Backup Interval",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Rolling crash-recovery backup interval in minutes (0 disables, up to 1440)",
        .default_int = 0,
        .int_min = kMinCrashBackupMinutes,
        .int_max = kMaxCrashBackupUiMinutes,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = kMinCrashBackupMinutes,
        .hard_int_max = kMaxCrashBackupMinutes,
        .unit = "min",
        .get_int = &GetIntField<&Settings::crash_backup_minutes>,
        .set_int = &SetIntField<&Settings::crash_backup_minutes>,
        .normalize_int =
            [](std::int64_t raw)
        {
            return static_cast<int>(
                core::Clamp<std::int64_t>(raw, kMinCrashBackupMinutes, kMaxCrashBackupMinutes));
        },
    },
    {
        .id = "qol.fast_cd_load",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "fast_cd_load",
        .cli_flag = "--fast-cd-load",
        .cli_usage = "--fast-cd-load",
        .cli_group = "Settings",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast CD Loading",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Accelerate non-streaming CD loads within the game's sector buffer limit "
                "([qol] fast_cd_load)",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fast_cd_load>,
        .set_bool = &SetBoolField<&Settings::fast_cd_load>,
    },
    {
        .id = "qol.fast_story",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "fast_story",
        .cli_flag = "--fast-story",
        .cli_usage = "--fast-story",
        .cli_group = "Settings",
        .save_in_bulk = false,
        .help = "Set Message Speed to Instant",
        .set_bool = [](Settings& settings, bool enabled)
        { settings.message_speed = enabled ? kInstantMessageSpeed : 1; },
    },
    {
        .id = "qol.message_speed",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "message_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Message Speed",
        .vanilla_off = true,
        .help = "Dialogue reveal speed (0/instant, or 1-64x; quick presets: 1, 2, 4, instant)",
        .default_int = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = kInstantMessageSpeed,
        .hard_int_max = kMaxMessageSpeed,
        .choices = kMessageSpeedChoices,
        .get_int = &GetIntField<&Settings::message_speed>,
        .set_int = &SetIntField<&Settings::message_speed>,
        .normalize_int =
            [](std::int64_t raw)
        {
            return static_cast<int>(
                core::Clamp<std::int64_t>(raw, kInstantMessageSpeed, kMaxMessageSpeed));
        },
    },
    {
        .id = "qol.intro_fade",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "intro_fade",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Intro Fade-In",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Smoothly fade in the first frame on launch",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::intro_fade>,
        .set_bool = &SetBoolField<&Settings::intro_fade>,
    },
    {
        .id = "qol.battle_fast_forward",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "battle_fast_forward",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Battle Fast-Forward",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Speed up simulation automatically while in battle",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::battle_fast_forward>,
        .set_bool = &SetBoolField<&Settings::battle_fast_forward>,
    },
    {
        .id = "qol.skip_logo",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "skip_logo",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Skip Logo Movie",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Skip the startup publisher logo movie",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::skip_logo>,
        .set_bool = &SetBoolField<&Settings::skip_logo>,
    },
    {
        .id = "qol.quick_title",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "quick_title",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Faster Title Load",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shorten the loading pause after the logo without skipping the movie",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::quick_title>,
        .set_bool = &SetBoolField<&Settings::quick_title>,
    },
    {
        .id = "gameplay.loading_turbo",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "loading_turbo",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast Loading Turbo",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Accelerate pure area, menu, and archive loads only; never speeds up gameplay, "
                "battles, or transitions",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::loading_turbo>,
        .set_bool = &SetBoolField<&Settings::loading_turbo>,
    },
    {
        .id = "gameplay.asset_cache",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "asset_cache",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "EMI/Asset LRU Cache",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep recently loaded game files in memory for faster area changes and loading",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::asset_cache>,
        .set_bool = &SetBoolField<&Settings::asset_cache>,
    },
    {
        .id = "gameplay.async_texture_decode",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "async_texture_decode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Async Mod Texture Decode",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Prepare replacement textures in the background to reduce stutters while playing",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::async_texture_decode>,
        .set_bool = &SetBoolField<&Settings::async_texture_decode>,
    },
    {
        .id = "gameplay.async_rewind",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "async_rewind",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Async Rewind Compression",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Save rewind history in the background so gameplay stays smooth",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::async_rewind>,
        .set_bool = &SetBoolField<&Settings::async_rewind>,
    },
    {
        .id = "cheats.rng_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "rng_mode",
        .cli_flag = "--rng-mode",
        .cli_usage = "--rng-mode MODE",
        .cli_group = "Settings",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Random Rolls",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Classic (PS1) uses the original game luck. Modern (Fair) gives smoother, fairer "
                "rolls with gentle bad-luck protection. Lucky (Assisted) leans slightly in your "
                "favor. Modern (Unbiased) uses clean modern random rolls with no bad-luck boost.",
        .default_int = static_cast<int>(runtime::RngMode::Original),
        .choices = kRngChoices,
        .get_int = &GetRngModeField,
        .set_int = &SetRngModeField,
    },
    {
        .id = "fixes.fix_desert_notes",
        .type = SettingType::Bool,
        .section = "fixes",
        .key = "fix_desert_notes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Desert Directions",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Correct two wrong turns in the written desert route",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fix_desert_notes>,
        .set_bool = &SetBoolField<&Settings::fix_desert_notes>,
    },
    {
        .id = "fixes.fix_item_rollback",
        .type = SettingType::Bool,
        .section = "fixes",
        .key = "fix_item_rollback",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Keep Unequipped Gear",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Preserve gear when cancelling a queued battle item after changing equipment",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fix_item_rollback>,
        .set_bool = &SetBoolField<&Settings::fix_item_rollback>,
    },
    {
        .id = "qol.title_settings_shortcut",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "title_settings_shortcut",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Title Settings Shortcut",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Offer a shortcut to Enhanced settings on the title screen",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::title_settings_shortcut>,
        .set_bool = &SetBoolField<&Settings::title_settings_shortcut>,
    },
    {
        .id = "gameplay.auto_save_area",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "auto_save_area",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Auto-Save on Area Change",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Automatically write an auto-save state when entering a new area",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::auto_save_area>,
        .set_bool = &SetBoolField<&Settings::auto_save_area>,
    },
    {
        .id = "gameplay.developer_mode",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "developer_mode",
        .cli_flag = "--dev",
        .cli_usage = "--dev",
        .cli_group = "Developer",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Developer Mode",
        .apply_mode = ApplyMode::Immediate,
        .help = "Reveal the Developer tab and enable the debug console",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::developer_mode>,
        .set_bool = &SetBoolField<&Settings::developer_mode>,
    },
    {
        .id = "mods.allow_native_mods",
        .type = SettingType::Bool,
        .section = "mods",
        .key = "allow_native_mods",
        .menu_page = SettingPage::None,
        .label = "Allow Native Code Mods",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Allow unsandboxed native code (.so/.dll) mod plugins to load",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::allow_native_mods>,
        .set_bool = &SetBoolField<&Settings::allow_native_mods>,
    },
    {
        .id = "mods.catalog_urls",
        .type = SettingType::StringList,
        .section = "mods",
        .key = "catalog_urls",
        .menu_page = SettingPage::None,
        .label = "Custom Mod Catalog URLs",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Extra HTTPS mod catalog URLs as a TOML array, in addition to the official catalog",
        .get_string_list = &GetStringListField<&Settings::mod_catalog_urls>,
        .set_string_list = &SetStringListField<&Settings::mod_catalog_urls>,
    },
    {
        .id = "gameplay.glyph_style",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "glyph_style",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Button Icons",
        .apply_mode = ApplyMode::Immediate,
        .help = "Button icons in prompts. Auto matches the connected controller.",
        .default_int = 0,
        .choices = kGlyphStyleChoices,
        .get_int = &GetIntField<&Settings::glyph_style>,
        .set_int = &SetIntField<&Settings::glyph_style>,
    },
    {
        .id = "feedback.preset",
        .type = SettingType::Choice,
        .section = "feedback",
        .key = "preset",
        .config_section = "controls.options",
        .config_key = "feedback_preset",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Feedback Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
        .help = "Curated preset for controller vibration, screen shake, categories, and impact "
                "audio ducking",
        .default_int = static_cast<int>(FeedbackPreset::VanillaOff),
        .choices = kFeedbackPresetChoices,
        .get_int = &DetectFeedbackPreset,
        .set_int = &ApplyFeedbackPreset,
    },
    {
        .id = "feedback.audio_ducking",
        .type = SettingType::Bool,
        .section = "feedback",
        .key = "audio_ducking",
        .config_section = "controls.options",
        .config_key = "feedback_audio_ducking",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Impact Audio Ducking",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Briefly duck background music during critical hits, boss roars, and dragon shifts",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::feedback_audio_ducking>,
        .set_bool = &SetBoolField<&Settings::feedback_audio_ducking>,
    },
    {
        .id = "gameplay.vibration_strength",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "vibration_strength",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Controller Vibration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Master controller vibration strength (0 disables)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::vibration_strength>,
        .set_int = &SetIntField<&Settings::vibration_strength>,
    },
    {
        .id = "gameplay.vibration_combat",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "vibration_combat",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Combat Vibration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Vibrate on hits, crits, spells, status, and battle outcomes",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::vibration_combat>,
        .set_bool = &SetBoolField<&Settings::vibration_combat>,
    },
    {
        .id = "gameplay.vibration_field",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "vibration_field",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Field & Minigame Vibration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Vibrate on chests, encounters, floor hazards, fishing, and minigames",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::vibration_field>,
        .set_bool = &SetBoolField<&Settings::vibration_field>,
    },
    {
        .id = "gameplay.vibration_ui",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "vibration_ui",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Menu & UI Vibration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle controller ticks for menu cursors, confirms, errors, and saves",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::vibration_ui>,
        .set_bool = &SetBoolField<&Settings::vibration_ui>,
    },
    {
        .id = "gameplay.screen_shake",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "screen_shake",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Impact Screen Shake",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle visual micro-shake on heavy impacts (0 disables)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 100,
        .int_step = 10,
        .unit = "%",
        .get_int = &GetIntField<&Settings::screen_shake>,
        .set_int = &SetIntField<&Settings::screen_shake>,
    },
    {
        .id = "gameplay.turbo_confirm",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "turbo_confirm",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Turbo Confirm",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Rapid-fire confirm button while held",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::turbo_confirm>,
        .set_bool = &SetBoolField<&Settings::turbo_confirm>,
    },
    {
        .id = "gameplay.touch_opacity",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "touch_opacity",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Touch Overlay Opacity",
        .apply_mode = ApplyMode::Immediate,
        .help = "Opacity of on-screen virtual touch controls (15%-100%)",
        .default_int = 65,
        .int_min = 15,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::touch_opacity>,
        .set_int = &SetIntField<&Settings::touch_opacity>,
    },
    {
        .id = "gameplay.touch_scale",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "touch_scale",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Touch Controls Scale",
        .apply_mode = ApplyMode::Immediate,
        .help = "Size multiplier for on-screen virtual touch controls (75%-135%)",
        .default_int = 100,
        .int_min = 75,
        .int_max = 135,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::touch_scale>,
        .set_int = &SetIntField<&Settings::touch_scale>,
    },
    {
        .id = "gameplay.touch_layout",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "touch_layout",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Touch Layout Preset",
        .apply_mode = ApplyMode::Immediate,
        .help = "Spacing preset for on-screen touch controls (Compact, Standard, Spread)",
        .default_int = 1,
        .choices = kTouchLayoutChoices,
        .get_int = &GetIntField<&Settings::touch_layout>,
        .set_int = &SetIntField<&Settings::touch_layout>,
    },
    {
        .id = "gameplay.touch_stick_mode",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "touch_stick_mode",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Touch Movement Style",
        .apply_mode = ApplyMode::Immediate,
        .help = "Switch between 8-way virtual D-Pad and Analog Stick",
        .default_int = 0,
        .choices = kTouchStickModeChoices,
        .get_int = &GetIntField<&Settings::touch_stick_mode>,
        .set_int = &SetIntField<&Settings::touch_stick_mode>,
    },
    {
        .id = "gameplay.touch_haptics",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "touch_haptics",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Touch Button Haptics",
        .apply_mode = ApplyMode::Immediate,
        .help = "Short tactile pulse when pressing on-screen virtual controls",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::touch_haptics>,
        .set_bool = &SetBoolField<&Settings::touch_haptics>,
    },
    {
        .id = "gameplay.touch_auto_dim",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "touch_auto_dim",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Touch Idle Auto-Dim",
        .apply_mode = ApplyMode::Immediate,
        .help = "Gently dim touch controls after a few seconds without touch input",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::touch_auto_dim>,
        .set_bool = &SetBoolField<&Settings::touch_auto_dim>,
    },
    {
        .id = "saves.card1",
        .type = SettingType::String,
        .section = "saves",
        .key = "card1",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Memory card image file name for Slot 1",
        .default_string = "card1.mcr",
        .get_string = &GetStrField<&Settings::memcard_slot1>,
        .set_string = &SetCardNameField<0, &Settings::memcard_slot1>,
    },
    {
        .id = "saves.card2",
        .type = SettingType::String,
        .section = "saves",
        .key = "card2",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Memory card image file name for Slot 2",
        .default_string = "card2.mcr",
        .get_string = &GetStrField<&Settings::memcard_slot2>,
        .set_string = &SetCardNameField<1, &Settings::memcard_slot2>,
    },
    {
        .id = "radial.slot_1",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_1",
        .menu_page = SettingPage::None,
        .label = "Radial North (1)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 1 (North)",
#if defined(ENHANCED_SAVE_STATES) && ENHANCED_SAVE_STATES
        .default_string = "save",
#else
        .default_string = "card_save",
#endif
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<0>,
        .set_string = &SetRadialSlot<0>,
    },
    {
        .id = "radial.slot_2",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_2",
        .menu_page = SettingPage::None,
        .label = "Radial North-East (2)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 2 (North-East)",
#if defined(ENHANCED_SAVE_STATES) && ENHANCED_SAVE_STATES
        .default_string = "load",
#else
        .default_string = "screenshot",
#endif
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<1>,
        .set_string = &SetRadialSlot<1>,
    },
    {
        .id = "radial.slot_3",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_3",
        .menu_page = SettingPage::None,
        .label = "Radial South-East (3)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 3 (South-East)",
#if defined(ENHANCED_SAVE_STATES) && ENHANCED_SAVE_STATES
        .default_string = "rewind",
#else
        .default_string = "pause",
#endif
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<2>,
        .set_string = &SetRadialSlot<2>,
    },
    {
        .id = "radial.slot_4",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_4",
        .menu_page = SettingPage::None,
        .label = "Radial South (4)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 4 (South)",
        .default_string = "fast_forward",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<3>,
        .set_string = &SetRadialSlot<3>,
    },
    {
        .id = "radial.slot_5",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_5",
        .menu_page = SettingPage::None,
        .label = "Radial South-West (5)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 5 (South-West)",
        .default_string = "fast_story",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<4>,
        .set_string = &SetRadialSlot<4>,
    },
    {
        .id = "radial.slot_6",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_6",
        .menu_page = SettingPage::None,
        .label = "Radial North-West (6)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 6 (North-West)",
        .default_string = "menu",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<5>,
        .set_string = &SetRadialSlot<5>,
    },
});

}

std::span<const SettingSpec> GameplaySettings() noexcept
{
    return kGameplaySettings;
}

}
