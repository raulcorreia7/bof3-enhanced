#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace runtime
{

struct SettingSpec;

struct SettingConditionContext
{
    bool vanilla = false;
    bool assists_locked = false;
    bool developer = false;
    bool save_states = false;
    bool mods_manageable = false;
    bool mod_store = false;
    bool party_editor = false;
    bool language = false;
    bool open_card_save = false;
    bool dragon_trial_mode = false;
    bool enemy_level_mode = false;
    bool difficulty_scaling_active = false;
};

/// Outcome of evaluating a schema visibility/enabled condition string.
[[nodiscard]] bool EvaluateSettingCondition(std::string_view expression,
                                            const SettingConditionContext& context) noexcept;

struct SettingMetadata
{
    std::string_view id;
    std::string_view group;
    std::string_view section;
    int order = 0;
    std::string_view visible_when;
    std::string_view enabled_when;
    std::string_view synonyms;
    std::string_view preset_tags;
    bool advanced = false;
    bool accessibility = false;
    bool experimental = false;
    bool restart_required = false;
};

[[nodiscard]] const SettingMetadata* FindSettingMetadata(std::string_view id) noexcept;

void ApplySettingMetadata(std::span<SettingSpec> specs) noexcept;

struct SettingPresetOverride
{
    std::string_view setting_id;
    int value = 0;
};

struct SettingPreset
{
    std::string_view id;
    std::string_view label;
    std::string_view help;
    std::string_view tags;
    std::span<const SettingPresetOverride> overrides;
};

[[nodiscard]] std::span<const SettingPreset> AccessibilityPresets() noexcept;

} // namespace runtime
