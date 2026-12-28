#pragma once

#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime::detail
{

template <auto Field> bool GetBoolField(const Settings& s)
{
    return s.*Field;
}

template <auto Field> void SetBoolField(Settings& s, bool v)
{
    s.*Field = v;
}

template <auto Field> int GetIntField(const Settings& s)
{
    return s.*Field;
}

template <auto Field> void SetIntField(Settings& s, int v)
{
    s.*Field = v;
}

template <auto Field> int GetUIntField(const Settings& s)
{
    return static_cast<int>(s.*Field);
}

template <auto Field> void SetUIntField(Settings& s, int v)
{
    s.*Field = v > 0 ? static_cast<unsigned>(v) : 0U;
}

template <auto Field> float GetFloatField(const Settings& s)
{
    return s.*Field;
}

template <auto Field> void SetFloatField(Settings& s, float v)
{
    s.*Field = v;
}

template <auto Field> std::string GetStrField(const Settings& s)
{
    return s.*Field;
}

template <auto Field> void SetStrField(Settings& s, std::string_view v)
{
    s.*Field = std::string(v);
}

template <auto Field> std::vector<std::string> GetStringListField(const Settings& s)
{
    return s.*Field;
}

template <auto Field> void SetStringListField(Settings& s, std::vector<std::string> value)
{
    s.*Field = std::move(value);
}

template <auto Field> std::string GetPathField(const Settings& s)
{
    return (s.*Field).generic_string();
}

template <auto Field> void SetPathField(Settings& s, std::string_view v)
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
void ClearSceneVisualEffects(Settings& settings) noexcept;
[[nodiscard]] std::span<const SettingSpec> AudioSettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> CheatsSettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> GameplaySettings() noexcept;
[[nodiscard]] std::span<const SettingSpec> UpdatesSettings() noexcept;

}
