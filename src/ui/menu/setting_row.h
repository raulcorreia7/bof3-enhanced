#pragma once

#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "ui/screens/menu.h"

#include <span>
#include <string>
#include <string_view>

namespace engine
{
class Localization;
}

namespace engine::ui
{

struct SettingRowFlags
{
    bool enabled = true;
    bool assists_locked = false;
};

[[nodiscard]] bool HasRealChoice(const SettingSpec& spec, const Settings& st,
                                 const DynamicChoicesRegistry* choices = nullptr);

[[nodiscard]] Row MakeSettingRow(const SettingSpec& spec, Settings& st,
                                 const DynamicChoicesRegistry* choices = nullptr,
                                 const SettingRowFlags& flags = {});

[[nodiscard]] std::vector<std::string> SettingBadges(const SettingSpec& spec,
                                                     bool assists_locked = false);

[[nodiscard]] std::string SettingTextId(std::string_view setting_id);

void LocalizeSettingRows(const Localization& localization, std::span<Row> rows);

[[nodiscard]] bool IsSettingModified(const SettingSpec& spec, const Settings& st);

void ApplySettingPreset(const SettingPreset& preset, Settings& st);

void ResetSettingToDefault(const SettingSpec& spec, Settings& st);

} // namespace engine::ui
