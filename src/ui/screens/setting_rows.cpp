#include "engine/input/keybindings.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheats.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/localization.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ui::detail
{
using namespace runtime;

namespace
{

void CopySettingValue(const SettingSpec& spec, const Settings& from, Settings& to)
{
    if (spec.get_bool != nullptr && spec.set_bool != nullptr)
    {
        spec.set_bool(to, spec.get_bool(from));
    }
    else if (spec.get_int != nullptr && spec.set_int != nullptr)
    {
        spec.set_int(to, spec.get_int(from));
    }
    else if (spec.get_float != nullptr && spec.set_float != nullptr)
    {
        spec.set_float(to, spec.get_float(from));
    }
    else if (spec.get_string != nullptr && spec.set_string != nullptr)
    {
        spec.set_string(to, spec.get_string(from));
    }
    else if (spec.get_string_list != nullptr && spec.set_string_list != nullptr)
    {
        spec.set_string_list(to, spec.get_string_list(from));
    }
}

} // namespace

void ResetBindings(OverlayState& ov)
{
    ov.bindings = DefaultKeybindings();
    ov.rebind.Cancel();
    SaveCurrentKeybindings(ov);
    PushToast(ov, "Controls reset to defaults", ActiveTheme(ov).accent);
}

void ResetAllSettings(OverlayState& ov)
{
    if (ov.cfg.host.settings != nullptr)
    {
        const std::filesystem::path saved_disc = ov.cfg.host.settings->disc;
        *ov.cfg.host.settings = Settings{};
        ov.cfg.host.settings->disc = saved_disc;
        if (ov.cfg.host.cheats != nullptr)
        {
            ov.cfg.host.cheats->SetSettings(ov.cfg.host.settings->cheats);
        }
        SaveCurrentSettings(ov);
    }
    ResetBindings(ov);
}

void ResetSettingsGroup(OverlayState& ov, std::string_view group_id, std::string_view toast)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    Settings& st = *ov.cfg.host.settings;
    const Settings defaults{};
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_group == group_id ||
            (!group_id.empty() && spec.menu_group.starts_with(group_id) &&
             spec.menu_group.size() > group_id.size() && spec.menu_group[group_id.size()] == '.'))
        {
            CopySettingValue(spec, defaults, st);
        }
    }
    if (ov.cfg.host.cheats != nullptr)
    {
        ov.cfg.host.cheats->SetSettings(st.cheats);
    }
    SaveCurrentSettings(ov);
    PushToast(ov, std::string(toast), ActiveTheme(ov).accent);
}

void ResetSettingsSection(OverlayState& ov, std::string_view group_id,
                          std::string_view section_name, std::string_view toast)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    Settings& st = *ov.cfg.host.settings;
    const Settings defaults{};
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_group == group_id && spec.menu_section == section_name)
        {
            CopySettingValue(spec, defaults, st);
        }
    }
    if (ov.cfg.host.cheats != nullptr)
    {
        ov.cfg.host.cheats->SetSettings(st.cheats);
    }
    SaveCurrentSettings(ov);
    PushToast(ov, std::string(toast), ActiveTheme(ov).accent);
}

void ResetSettingsPage(OverlayState& ov, SettingPage page, std::string_view toast)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    Settings& st = *ov.cfg.host.settings;
    const Settings defaults{};
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page)
        {
            CopySettingValue(spec, defaults, st);
        }
    }
    if (ov.cfg.host.cheats != nullptr)
    {
        ov.cfg.host.cheats->SetSettings(st.cheats);
    }
    SaveCurrentSettings(ov);
    PushToast(ov, std::string(toast), ActiveTheme(ov).accent);
}

std::string SlotDetail(const OverlayState& ov, int slot)
{
    const SaveSlotSummary& s = ov.slots[static_cast<std::size_t>(slot - 1)].summary;
    if (s.corrupted)
    {
        return std::string(ov.localization.Text("value.unreadable", "unreadable"));
    }
    return s.occupied ? FormatSlotTimestamp(s.timestamp_sec)
                      : std::string(ov.localization.Text("value.empty", "empty"));
}

ui::Row MakeCommandRow(OverlayState& ov, const CmdRowSpec& s)
{
    return ui::Action(
        s.label, [&ov, cmd = s.cmd] { DispatchCommand(ov, cmd); }, {}, s.confirm, s.help);
}

ui::Row LocalizeAction(const ui::Localization& localization, std::string_view id, ui::Row row)
{
    const std::string key(id);
    row.label = localization.Text(key + ".label", row.label);
    if (!row.help.empty())
    {
        row.help = localization.Text(key + ".help", row.help);
    }
    if (!row.confirm.empty())
    {
        row.confirm = localization.Text(key + ".confirm", row.confirm);
    }
    return row;
}

} // namespace ui::detail
