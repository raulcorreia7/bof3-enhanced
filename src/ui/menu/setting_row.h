#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
class DynamicChoicesRegistry;
struct SettingConditionContext;
struct SettingPreset;
struct SettingSpec;
struct Settings;
} // namespace runtime

namespace ui
{
class Localization;
struct Row;

struct SettingRowFlags
{
    bool enabled = true;
    bool assists_locked = false;
    std::uint8_t indent = 0U;
};

[[nodiscard]] bool
EvaluateSettingVisibility(const runtime::SettingSpec& spec, const runtime::Settings* settings,
                          const runtime::SettingConditionContext& conditions,
                          const runtime::DynamicChoicesRegistry* choices = nullptr);

[[nodiscard]] bool EvaluateSettingEnabled(const runtime::SettingSpec& spec,
                                          const runtime::Settings* settings,
                                          const runtime::SettingConditionContext& conditions);

[[nodiscard]] std::uint8_t EvaluateSettingIndent(const runtime::SettingSpec& spec) noexcept;

[[nodiscard]] bool HasRealChoice(const runtime::SettingSpec& spec, const runtime::Settings& st,
                                 const runtime::DynamicChoicesRegistry* choices = nullptr);

[[nodiscard]] Row MakeSettingRow(const runtime::SettingSpec& spec, runtime::Settings& st,
                                 const runtime::DynamicChoicesRegistry* choices = nullptr,
                                 const SettingRowFlags& flags = {});

[[nodiscard]] std::vector<std::string> SettingBadges(const runtime::SettingSpec& spec,
                                                     bool assists_locked = false);

[[nodiscard]] std::string SettingTextID(std::string_view setting_id);

void LocalizeSettingRows(const Localization& localization, std::span<Row> rows);

[[nodiscard]] bool IsSettingModified(const runtime::SettingSpec& spec, const runtime::Settings& st);

void ApplySettingPreset(const runtime::SettingPreset& preset, runtime::Settings& st);

void ResetSettingToDefault(const runtime::SettingSpec& spec, runtime::Settings& st);

} // namespace ui
