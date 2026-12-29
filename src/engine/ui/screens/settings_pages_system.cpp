#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/log/log.h"
#include "engine/core/log/log_core.h"
#include "engine/core/math/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/menu_contracts.h"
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
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace ui::detail
{
using namespace runtime;

namespace
{

void AddLanguageRow(OverlayState& ov, ui::PageBuilder& builder)
{
    if (ov.cfg.host.vanilla || ov.cfg.host.languages.empty() || !ov.cfg.host.language_index ||
        !ov.cfg.host.select_language)
    {
        return;
    }
    constexpr std::string_view kLabel = "Language";
    const auto translated = ov.localization.Text("action.language.label", kLabel);
    auto label =
        translated == kLabel ? std::string(kLabel) : std::format("{} / {}", kLabel, translated);
    const auto help = ov.localization.Text(
        "action.language.help",
        "Choose the menu and game language. Story dialogue needs localization/ tables or a "
        "regional disc import.");
    ui::Row row = ui::Choice(
        std::move(label), ov.cfg.host.languages, ov.cfg.host.language_index,
        [&ov](int index)
        {
            if (!ov.cfg.host.select_language(index))
            {
                PushToast(ov, "Could not change language", ui::kDanger);
            }
        },
        std::string(help));
    row.id = "action.language";
    builder.Add(std::move(row));
}

void AppendDiagnosticsActions(OverlayState& ov, ui::PageBuilder& builder)
{
    static constexpr std::array<const char*, 4> kLogNames = {"error", "warn", "info", "debug"};
    ui::Row log_level = ui::Choice(
        "Log Level", {"Error", "Warn", "Info", "Debug"},
        [] { return static_cast<int>(core::Log::GetLevel()); },
        [&ov](int idx)
        {
            const auto lvl = static_cast<core::LogLevel>(core::math::Clamp(idx, 0, 3));
            core::Log::SetLevel(lvl);
            if (ov.cfg.host.settings != nullptr)
            {
                ov.cfg.host.settings->log_level = kLogNames[static_cast<std::size_t>(lvl)];
            }
        },
        "Set runtime log verbosity immediately.");
    log_level.id = "log.level";
    builder.Add(std::move(log_level));
    const CmdRowSpec console_command{
        ActiveDevice(ov) == ui::Device::Keyboard && ov.cfg.host.settings &&
                ov.cfg.host.settings->developer_mode
            ? "Open Console (~)"
            : "Open Console",
        OverlayCommand::OpenConsole, "", "Open the live log and command console."};
    ui::Row console = MakeCommandRow(ov, console_command);
    console.id = "action:console";
    builder.Add(std::move(console));
    ui::Row diagnostics = ui::Action(
        "Run Diagnostics",
        [&ov]
        {
            OpenConsole(ov);
            ui::ExecuteConsoleCommand(ov.console, "status", ov);
        },
        {}, {}, "Open console and print current runtime diagnostic status.");
    diagnostics.id = "action:diagnostics";
    builder.Add(std::move(diagnostics));
    if (!ov.cfg.host.settings_file.has_parent_path() && ov.cfg.host.save_dir.empty())
    {
        return;
    }
    ui::Row folder = ui::Action(
        "Open Config Folder", [&ov] { OpenConfigFolder(ov); }, {}, {},
        "Open the folder containing bof3.toml and saves.");
    folder.id = "action:config_folder";
    builder.Add(std::move(folder));
}

void AddResetAllRow(OverlayState& ov, ui::PageBuilder& builder)
{
    ui::Row reset = LocalizeAction(ov.localization, "action.reset_all",
                                   ui::Action(
                                       "Reset All Settings", [&ov] { ResetAllSettings(ov); }, {},
                                       "Reset every setting and binding to the defaults?",
                                       "Restore all port settings and bindings to defaults."));
    reset.id = "action:reset_all";
    builder.Add(std::move(reset));
}

void ApplyAccessibilityPreset(OverlayState& ov, Settings& st, const SettingPreset& preset,
                              ui::IMenuHost* host)
{
    ui::ApplySettingPreset(preset, st);
    if (host != nullptr)
    {
        host->ApplySetting(preset.id);
        host->Toast(std::string(preset.label) + " applied");
        return;
    }
    SaveCurrentSettings(ov);
    PushToast(ov, std::string(preset.label) + " applied", ActiveTheme(ov).accent);
}

void ResetAccessibilitySettings(OverlayState& ov, Settings& st, ui::IMenuHost* host)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.accessibility || !spec.preset_tags.empty())
        {
            ui::ResetSettingToDefault(spec, st);
        }
    }
    if (host != nullptr)
    {
        host->ApplySetting("preset.reset");
        host->Toast("Accessibility settings reset to defaults");
        return;
    }
    SaveCurrentSettings(ov);
    PushToast(ov, "Accessibility settings reset to defaults", ActiveTheme(ov).accent);
}

void AppendAccessibilityPresetRows(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    Settings& st = *context.settings;
    ui::IMenuHost* host = context.host;
    for (const SettingPreset& preset : AccessibilityPresets())
    {
        const SettingPreset applied = preset;
        ui::Row row = ui::Action(
            std::string(applied.label),
            [&ov, &st, applied, host]() { ApplyAccessibilityPreset(ov, st, applied, host); },
            [] { return std::string("Apply preset"); }, {}, std::string(applied.help));
        row.id = "preset:" + std::string(applied.id);
        builder.Add(std::move(row));
    }
    ui::Row reset = ui::Action(
        "Reset Accessibility Settings",
        [&ov, &st, host]() { ResetAccessibilitySettings(ov, st, host); }, {},
        "Reset all accessibility preset settings to their defaults?",
        "Restore HUD, flash, volume and input settings to defaults.");
    reset.id = "preset:reset";
    builder.Add(std::move(reset));
}

void AppendCompactBuildRows(ui::PageBuilder& builder, std::string_view prefix)
{
    const core::BuildInfo& build = core::GetBuildInfo();
    const core::RuntimeModuleInfo mod = core::GetActiveGameModuleInfo();
    const core::ResolvedBuildCommits commits = core::ResolveBuildCommits(build, mod);
    const auto add_info = [&](std::string label, std::string_view suffix, std::string_view help)
    {
        ui::Row row = ui::Header(std::move(label));
        row.id = std::format("{}.{}", prefix, suffix);
        row.help = std::string(help);
        builder.Add(std::move(row));
    };
    add_info(std::format("Engine {}", core::FormatDisplayVersion(build.version, build.git_commit)),
             "version", "Current engine version and commit.");
    add_info(std::format("Game module {} ({}, ABI {})", core::FormatDisplayVersion(mod.version),
                         commits.module_commit, mod.abi_version),
             "game_module", "Loaded game module version, commit, and ABI version.");
    add_info(std::format("Decomp {}", commits.decomp_commit), "decomp",
             "Pinned PlayStation decompilation commit.");
}

void AppendUpdateChannelRow(ui::PageBuilder& builder, OverlayState& ov)
{
    static constexpr std::array<std::string_view, 3> kChannels = {"stable", "beta", "dev"};
    ui::Row row = ui::Choice(
        "Release Channel", {"Stable", "Beta", "Dev"},
        [&ov]
        {
            if (ov.cfg.host.settings == nullptr)
            {
                return 0;
            }
            const auto it = std::ranges::find(kChannels, ov.cfg.host.settings->update_channel);
            return it == kChannels.end() ? 0 : static_cast<int>(it - kChannels.begin());
        },
        [&ov](int value)
        {
            if (ov.cfg.host.settings == nullptr)
            {
                return;
            }
            const auto idx = static_cast<std::size_t>(
                core::math::Clamp(value, 0, static_cast<int>(kChannels.size()) - 1));
            ov.cfg.host.settings->update_channel = std::string(kChannels[idx]);
            SaveCurrentSettings(ov);
            if (ov.cfg.updater.on_channel_change)
            {
                ov.cfg.updater.on_channel_change(kChannels[idx]);
            }
        },
        "Select update release channel: Stable, Beta, or Dev. Takes effect immediately.");
    row.id = "updates.channel_selector";
    row.setting_id = "updates.channel";
    builder.Add(std::move(row));
}

void AppendUpdateActionRow(ui::PageBuilder& builder, OverlayState& ov, std::string id,
                           std::string label, std::string help, std::function<void()> callback,
                           std::string toast_msg, std::string confirm = {})
{
    if (!callback)
    {
        return;
    }
    ui::Row row = ui::Action(
        std::move(label),
        [&ov, fn = std::move(callback), msg = std::move(toast_msg)]
        {
            fn();
            PushToast(ov, msg, ActiveTheme(ov).accent);
        },
        {}, std::move(confirm), std::move(help));
    row.id = std::move(id);
    builder.Add(std::move(row));
}

void AppendUpdateActionsGroup(ui::PageBuilder& builder, OverlayState& ov)
{
    builder.Group("Update Actions", "group:update_actions");
    AppendUpdateActionRow(builder, ov, "action:updates_check", "Check for Updates",
                          "Check the selected release channel for a newer version.",
                          ov.cfg.updater.check_async, "Checking for updates...");
    AppendUpdateActionRow(builder, ov, "action:updates_apply_now", "Update Now (Restart)",
                          "Download, verify, and restart the game to apply the latest update.",
                          ov.cfg.updater.apply_now_async, "Starting update...",
                          "Download, verify, and restart to install the update now?");
    AppendUpdateActionRow(builder, ov, "action:updates_stage_next_launch", "Stage for Next Launch",
                          "Download, verify, and prepare an update to apply on the next launch.",
                          ov.cfg.updater.stage_next_launch_async,
                          "Staging update for next launch...");
    if (ov.cfg.host.settings != nullptr && !ov.cfg.host.settings->update_skip_version.empty())
    {
        ui::Row clear_skip = ui::Action(
            "Clear Skipped Version",
            [&ov]
            {
                if (ov.cfg.updater.clear_skip_version)
                {
                    ov.cfg.updater.clear_skip_version();
                }
                ov.cfg.host.settings->update_skip_version.clear();
                SaveCurrentSettings(ov);
                PushToast(ov, "Cleared skipped update version", ActiveTheme(ov).accent);
            },
            [&ov] { return core::FormatDisplayVersion(ov.cfg.host.settings->update_skip_version); },
            {}, "Stop ignoring the skipped release so automatic prompts can show it again.");
        clear_skip.id = "action:updates_clear_skip";
        builder.Add(std::move(clear_skip));
    }
    builder.EndGroup();
}

void AddDevRoomWarpRow(ui::PageBuilder& builder, OverlayState& ov, const runtime::DevRoom* svc,
                       bool in_world_room)
{
    if (in_world_room)
    {
        ui::Row leave_room = ui::Action(
            "Leave Dev Room",
            [&ov, svc]
            {
                if (svc->exit_world_room != nullptr && svc->exit_world_room())
                {
                    CloseAllMenus(ov);
                }
            },
            {}, {}, "Return to the saved area and position outside the Dev Room hall.");
        leave_room.id = "action:dev_room_exit";
        builder.Add(std::move(leave_room));
        return;
    }
    ui::Row enter_room = ui::Action(
        "Enter Dev Room",
        [&ov, svc]
        {
            if (svc != nullptr && svc->enter_world_room != nullptr && svc->enter_world_room())
            {
                CloseAllMenus(ov);
                return;
            }
            OpenDevRoom(ov);
        },
        {}, {}, "Visit the Dev Room hall. If travel is blocked, open the workbench.");
    enter_room.id = "action:dev_room";
    builder.Add(std::move(enter_room));
}

void AppendDevRoomActions(ui::PageBuilder& builder, OverlayState& ov)
{
    if (AssistsLocked(ov))
    {
        return;
    }
    const runtime::DevRoom* svc =
        ov.cfg.host.game != nullptr ? &ov.cfg.host.game->dev_room : nullptr;
    runtime::DevRoomDiagnostics diag{};
    const bool in_world_room = svc != nullptr && svc->diagnostics != nullptr &&
                               svc->diagnostics(diag) && diag.in_world_room;
    if (svc == nullptr || !svc->area_count)
    {
        return;
    }
    if (in_world_room ? svc->exit_world_room != nullptr
                      : svc->enter_world_room != nullptr && HasGameSession(ov))
    {
        AddDevRoomWarpRow(builder, ov, svc, in_world_room);
    }
    ui::Row workbench = ui::Action(
        ActiveDevice(ov) == ui::Device::Keyboard ? "Open Workbench (F9)" : "Open Workbench",
        [&ov] { OpenDevRoom(ov); }, {}, {},
        "Inspect areas, battles, bosses, items, abilities, party, flags, and live state.");
    workbench.id = "action:dev_room_overlay";
    builder.Add(std::move(workbench));
}

void AppendDevLiveToolToggles(ui::PageBuilder& builder, OverlayState& ov)
{
    ui::Row console = ui::Action(
        ActiveDevice(ov) == ui::Device::Keyboard ? "Open Console (~)" : "Open Console",
        [&ov] { OpenConsole(ov); }, {}, {}, "Inspect the live log and run commands.");
    console.id = "action:dev_console_toggle";
    builder.Add(std::move(console));
    ui::Row profiler = ui::Action(
        ActiveDevice(ov) == ui::Device::Keyboard ? "Toggle Profiler HUD (F10)"
                                                 : "Toggle Profiler HUD",
        [&ov]
        {
            ov.dev_hud.profiler_visible = !ov.dev_hud.profiler_visible;
            PushToast(ov,
                      ov.dev_hud.profiler_visible ? "Profiler HUD enabled" : "Profiler HUD hidden",
                      ActiveTheme(ov).accent);
        },
        [&ov] { return std::string(ov.dev_hud.profiler_visible ? "On" : "Off"); }, {},
        "Show or hide the live frame-time sparkline and GPU counters.");
    profiler.id = "action:dev_profiler_toggle";
    builder.Add(std::move(profiler));
    ui::Row inspector = ui::Action(
        ActiveDevice(ov) == ui::Device::Keyboard ? "Toggle Live Inspector (F11)"
                                                 : "Toggle Live Inspector",
        [&ov]
        {
            ov.dev_hud.inspector_visible = !ov.dev_hud.inspector_visible;
            PushToast(ov,
                      ov.dev_hud.inspector_visible ? "Live Inspector enabled"
                                                   : "Live Inspector hidden",
                      ActiveTheme(ov).accent);
        },
        [&ov] { return std::string(ov.dev_hud.inspector_visible ? "On" : "Off"); }, {},
        "Show or hide the tabbed Frame, Profiler, Entities, and Reloads inspector.");
    inspector.id = "action:dev_inspector_toggle";
    builder.Add(std::move(inspector));
}

} // namespace

void BuildSystemPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    builder.Group("Accessibility & Guides", "group:accessibility_guides");
    LinkIfVisible(builder, context, "system.accessibility");
    LinkIfVisible(builder, context, "system.languages");
    BuildGuidesPage(builder, context);
    if (auto* ov = context.overlay)
    {
        ui::Row search = ui::Action(
            std::string(ov->localization.Text("search.title", "Search Settings")),
            [ov] { OpenSettingsSearch(*ov); }, {}, {}, "Find a setting by name or keyword.");
        search.id = "action:search";
        builder.Add(std::move(search));
    }
    builder.EndGroup();
    builder.Group("Mods & Community", "group:mods_community");
    const auto* ov = context.overlay;
    if (!context.conditions.mod_store || (ov && ov->cfg.mods.count && ov->cfg.mods.count() > 0U) ||
        (context.settings && context.settings->allow_native_mods))
    {
        LinkIfVisible(builder, context, "system.mods");
    }
    LinkIfVisible(builder, context, "system.mod_store");
    LinkIfVisible(builder, context, "system.achievements");
    builder.EndGroup();
    builder.Group(core::kUpdaterEnabled ? "Updates & Tools" : "Tools", "group:updates_tools");
    LinkWithModifiedSummary(builder, context, "system.updates");
    LinkWithModifiedSummary(builder, context, "system.diagnostics");
    LinkWithModifiedSummary(builder, context, "system.developer");
    builder.EndGroup();
}

void BuildAccessibilityPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    builder.Group("Presets", "group:presets");
    AppendAccessibilityPresetRows(builder, context);
    builder.EndGroup();
    AppendSchemaSettings(builder, context, "system.accessibility");
    builder.Group("Related Settings", "group:related");
    LinkIfVisible(builder, context, "display.hud");
    LinkIfVisible(builder, context, "audio");
    LinkIfVisible(builder, context, "controls");
    LinkIfVisible(builder, context, "gameplay");
    builder.EndGroup();
}

void BuildAchievementsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Group("RetroAchievements", "group:achievements");
    (void)builder.Setting("achievements.enabled");
    (void)builder.Setting("achievements.hardcore");
    (void)builder.Setting("achievements.notifications");
    (void)builder.Setting("achievements.username");
    builder.EndGroup();
    if (!context.settings || !context.settings->achievements_enabled)
    {
        return;
    }
    const std::string status =
        ov.cfg.host.achievements_status ? ov.cfg.host.achievements_status() : std::string{};
    if (!status.empty())
    {
        builder.Header(std::format("Status: {}", status), "achievements.status");
    }
    if (ov.cfg.host.achievements_logout &&
        (status.starts_with("Active") || status.starts_with("Ready")))
    {
        ui::Row sign_out = ui::Action(
            "Sign Out", ov.cfg.host.achievements_logout, {}, {},
            "Clear the saved token from the private local credentials file and sign out.");
        sign_out.id = "action:achievements_logout";
        builder.Add(std::move(sign_out));
    }
    builder.Header("Tokens stay in retroachievements.cred", "achievements.token_note");
}

void BuildUpdatesPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Group("Installed Build & Status", "group:installed_build");
    builder.Header(ov.cfg.updater.status ? ov.cfg.updater.status()
                                         : std::string("Use the launcher to update."),
                   "updates.status");
    AppendCompactBuildRows(builder, "updates");
    builder.EndGroup();
    AppendUpdateActionsGroup(builder, ov);
    builder.Group("Preferences", "group:updates");
    AppendUpdateChannelRow(builder, ov);
    for (const std::string_view id :
         {"updates.check_automatically", "updates.prompt_enabled", "updates.auto_apply",
          "updates.show_changelog", "content.enabled", "content.auto_update"})
    {
        (void)builder.Setting(id);
    }
    builder.EndGroup();
    const bool show_adv =
        context.expander_open ? context.expander_open("system.updates:advanced", false) : false;
    builder.Expander("Recovery & Advanced Sources", "system.updates:advanced", false, {},
                     [] { return std::string("Verify, repair & custom URLs"); });
    if (!show_adv)
    {
        return;
    }
    AppendUpdateActionRow(builder, ov, "action:updates_verify_files", "Verify Files",
                          "Verify installation integrity and any staged next-launch update.",
                          ov.cfg.updater.verify_files_async, "Verifying files...");
    AppendUpdateActionRow(builder, ov, "action:updates_force_reinstall", "Force Reinstall / Repair",
                          "Re-download and verify even if already on the latest version.",
                          ov.cfg.updater.force_reinstall_async, "Starting force reinstall...",
                          "Re-download and verify this installation? Saves and settings are kept.");
    for (const std::string_view id :
         {"updates.target", "updates.repository", "updates.feed_url", "updates.download_base",
          "updates.allow_custom_source", "updates.prompt_timeout_seconds",
          "updates.check_frequency_hours", "content.manifest_url", "content.manifest_file",
          "content.allow_custom_source"})
    {
        (void)builder.Setting(id);
    }
}

void BuildLanguagesPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Group("Language", "group:language");
    AddLanguageRow(ov, builder);
    const bool game_text_active = ov.localization.ContainsPrefix("game.") ||
                                  ov.localization.ContainsPrefix("master.") ||
                                  ov.localization.ContainsPrefix("area.");
    ui::Row game_status =
        ui::Header(std::format("Game Text: {}", game_text_active ? "Active" : "Menu only"));
    game_status.id = "languages.game_text_status";
    game_status.help =
        "Shows whether translated in-game tables ([game.*], [master], [area]) are active. "
        "Place override tables under localization/ or import regional story dialogue with "
        "tools/l10n_tool.py import.";
    builder.Add(std::move(game_status));
    builder.EndGroup();
}

void BuildDiagnosticsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Group("Developer", "group:developer");
    (void)builder.Setting("gameplay.developer_mode");
    builder.EndGroup();
    AppendGpuCapabilityRow(builder);
    const core::BuildInfo& build = core::GetBuildInfo();
    const core::RuntimeModuleInfo mod = core::GetActiveGameModuleInfo();
    const core::ResolvedBuildCommits commits = core::ResolveBuildCommits(build, mod);
    builder.Group("Build & Modules", "group:build_modules");
    builder.Header(
        std::format("Engine {}", core::FormatDisplayVersion(build.version, build.git_commit)),
        "diag.engine");
    builder.Header(
        std::format("Module {} ({}, ABI {})", mod.version, commits.module_commit, mod.abi_version),
        "diag.game_module");
    builder.Header(std::format("Decomp {}", commits.decomp_commit), "diag.decomp");
    builder.EndGroup();
    builder.Group("Diagnostics", "group:diagnostics");
    AppendDiagnosticsActions(ov, builder);
    builder.EndGroup();
    builder.Group("Reset", "group:reset");
    AddResetAllRow(ov, builder);
    builder.EndGroup();
    builder.ModifiedFilter();
}

void BuildDeveloperPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Group("Developer Sanctuary & Live Tools", "group:dev_room");
    AppendDevRoomActions(builder, ov);
    if (FindSetting("debug.noclip") != nullptr)
    {
        (void)builder.Setting("debug.noclip");
    }
    AppendDevLiveToolToggles(builder, ov);
    builder.EndGroup();
    builder.Group("Visualizers & Audio Debug", "group:debug");
    (void)builder.Setting("video.debug_vram");
    (void)builder.Setting("audio.mute_output");
    builder.EndGroup();
    builder.Group("Diagnostics & Build Info", "group:diagnostics");
    AppendCompactBuildRows(builder, "dev.build");
    AppendDiagnosticsActions(ov, builder);
    builder.EndGroup();
    builder.ModifiedFilter();
}

} // namespace ui::detail
