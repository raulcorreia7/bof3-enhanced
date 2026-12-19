#pragma once

#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheats.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::settings_detail
{

template <bool Settings::* Field> bool GetBoolField(const Settings& s)
{
    return s.*Field;
}

template <bool Settings::* Field> void SetBoolField(Settings& s, bool v)
{
    s.*Field = v;
}

template <int Settings::* Field> int GetIntField(const Settings& s)
{
    return s.*Field;
}

template <int Settings::* Field> void SetIntField(Settings& s, int v)
{
    s.*Field = v;
}

template <unsigned Settings::* Field> int GetUIntField(const Settings& s)
{
    return static_cast<int>(s.*Field);
}

template <unsigned Settings::* Field> void SetUIntField(Settings& s, int v)
{
    s.*Field = v > 0 ? static_cast<unsigned>(v) : 0U;
}

template <float Settings::* Field> float GetFloatField(const Settings& s)
{
    return s.*Field;
}

template <float Settings::* Field> void SetFloatField(Settings& s, float v)
{
    s.*Field = v;
}

template <std::string Settings::* Field> std::string GetStrField(const Settings& s)
{
    return s.*Field;
}

template <std::string Settings::* Field> void SetStrField(Settings& s, std::string_view v)
{
    s.*Field = std::string(v);
}

template <std::vector<std::string> Settings::* Field>
std::vector<std::string> GetStringListField(const Settings& s)
{
    return s.*Field;
}

template <std::vector<std::string> Settings::* Field>
void SetStringListField(Settings& s, std::vector<std::string> value)
{
    s.*Field = std::move(value);
}

template <std::filesystem::path Settings::* Field> std::string GetPathField(const Settings& s)
{
    return (s.*Field).generic_string();
}

template <std::filesystem::path Settings::* Field>
void SetPathField(Settings& s, std::string_view v)
{
    s.*Field = std::filesystem::path(v);
}

template <bool CheatSettings::* Field> bool GetCheatBool(const Settings& s)
{
    return s.cheats.*Field;
}

template <bool CheatSettings::* Field> void SetCheatBool(Settings& s, bool v)
{
    s.cheats.*Field = v;
}

[[nodiscard]] std::span<const SettingSpec> DisplaySettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> SceneSettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> AudioSettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> CheatsSettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> GameplaySettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> UpdatesSettings() noexcept;

}
