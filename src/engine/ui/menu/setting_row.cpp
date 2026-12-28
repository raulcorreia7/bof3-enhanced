#include "engine/ui/menu/setting_row.h"

#include "engine/core/feature_flags.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/toolkit/localization.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{

constexpr float kPercentF = 100.0F;

std::vector<DynamicChoice> EffectiveDynamicChoices(const SettingSpec& spec, const Settings& st,
                                                   const DynamicChoicesRegistry* registry)
{
    std::vector<DynamicChoice> choices =
        registry != nullptr ? registry->Resolve(spec) : std::vector<DynamicChoice>{};
    if (choices.empty())
    {
        choices.push_back({"", "Default"});
    }
    const std::string cur = spec.get_string != nullptr ? spec.get_string(st) : std::string{};
    if (!cur.empty() &&
        std::ranges::none_of(choices, [&](const DynamicChoice& c) { return c.config_name == cur; }))
    {
        choices.push_back({cur, cur + " (unavailable)"});
    }
    return choices;
}

Row DynamicChoiceRow(const SettingSpec& spec, Settings& st, const DynamicChoicesRegistry* registry)
{
    const std::vector<DynamicChoice> choices = EffectiveDynamicChoices(spec, st, registry);
    std::vector<std::string> labels;
    labels.reserve(choices.size());
    for (const DynamicChoice& c : choices)
    {
        labels.push_back(c.label);
    }
    return Choice(
        std::string(spec.label), std::move(labels),
        [&st, &spec, choices]()
        {
            const std::string val =
                spec.get_string != nullptr ? spec.get_string(st) : std::string{};
            const auto it = std::ranges::find_if(choices, [&](const DynamicChoice& c)
                                                 { return c.config_name == val; });
            return it == choices.end() ? 0 : static_cast<int>(it - choices.begin());
        },
        [&st, &spec, choices](int idx)
        {
            if (spec.set_string != nullptr && idx >= 0 && std::cmp_less(idx, choices.size()))
            {
                spec.set_string(st, choices[static_cast<std::size_t>(idx)].config_name);
            }
        },
        std::string(spec.help));
}

Row BoolRow(const SettingSpec& spec, Settings& st)
{
    Row row = Choice(
        std::string(spec.label), {"Off", "On"},
        [&st, &spec] { return (spec.get_bool != nullptr && spec.get_bool(st)) ? 1 : 0; },
        [&st, &spec](int v)
        {
            if (spec.set_bool != nullptr)
            {
                spec.set_bool(st, v != 0);
            }
        },
        std::string(spec.help));
    row.toggle = true;
    return row;
}

Row ChoiceRow(const SettingSpec& spec, Settings& st)
{
    std::vector<std::string> opts;
    opts.reserve(spec.choices.size());
    for (const ChoiceOption& c : spec.choices)
    {
        opts.emplace_back(c.label);
    }
    auto row = Choice(
        std::string(spec.label), std::move(opts),
        [&st, &spec]
        {
            return ChoiceIndexForValue(spec, spec.get_int != nullptr ? spec.get_int(st)
                                                                     : spec.default_int);
        },
        [&st, &spec](int idx)
        {
            if (spec.set_int != nullptr)
            {
                spec.set_int(st, ChoiceValueForIndex(spec, idx));
            }
        },
        std::string(spec.help));
    // Custom describes manual edits; keep its label without a no-op preset step.
    constexpr std::array<std::string_view, 2> kPresets{"video.look_preset", "video.scene_preset"};
    if (std::ranges::contains(kPresets, spec.id))
    {
        --row.max;
    }
    return row;
}

void ApplyHardIntBounds(Row& row, const SettingSpec& spec) noexcept
{
    if (!spec.has_hard_int_bounds)
    {
        return;
    }
    row.has_hard_bounds = true;
    row.hard_min = static_cast<int>(std::clamp<std::int64_t>(
        spec.hard_int_min, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    row.hard_max = static_cast<int>(std::clamp<std::int64_t>(
        spec.hard_int_max, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}

Row RangeRow(const SettingSpec& spec, Settings& st)
{
    if (spec.type == runtime::SettingType::IntRange)
    {
        Row row = Slider(
            std::string(spec.label), spec.int_min, spec.int_max, spec.int_step,
            std::string(spec.unit),
            [&st, &spec] { return spec.get_int != nullptr ? spec.get_int(st) : spec.default_int; },
            [&st, &spec](int v)
            {
                if (spec.set_int != nullptr)
                {
                    spec.set_int(st, v);
                }
            },
            std::string(spec.help));
        ApplyHardIntBounds(row, spec);
        return row;
    }
    return Slider(
        std::string(spec.label), static_cast<int>(std::lround(spec.float_min * kPercentF)),
        static_cast<int>(std::lround(spec.float_max * kPercentF)),
        static_cast<int>(std::lround(spec.float_step * kPercentF)), std::string(spec.unit),
        [&st, &spec]
        {
            const float v = spec.get_float != nullptr ? spec.get_float(st) : spec.default_float;
            return static_cast<int>(std::lround(v * kPercentF));
        },
        [&st, &spec](int v)
        {
            if (spec.set_float != nullptr)
            {
                spec.set_float(st, static_cast<float>(v) / kPercentF);
            }
        },
        std::string(spec.help));
}

std::string_view LocalizedSettingText(const Localization& localization, const SettingSpec& spec,
                                      std::string_view suffix, std::string_view fallback)
{
    return localization.Text(SettingTextID(spec.id).append(suffix), fallback);
}

} // namespace

bool EvaluateSettingVisibility(const SettingSpec& spec, const Settings* settings,
                               const SettingConditionContext& conditions,
                               const DynamicChoicesRegistry* choices)
{
    if ((!core::kRetroAchievementsEnabled && spec.menu_group == "system.achievements") ||
        (!core::kUpdaterEnabled && spec.menu_group == "system.updates"))
    {
        return false;
    }
    const SettingSpec* cur = &spec;
    for (int depth = 0; depth < 8 && cur != nullptr; ++depth)
    {
        if (!EvaluateSettingCondition(cur->visible_when, conditions) ||
            (conditions.vanilla && cur->vanilla_off) || (cur->cheat && conditions.assists_locked))
        {
            return false;
        }
        if (settings != nullptr && cur->is_visible != nullptr &&
            !cur->is_visible(*settings, conditions))
        {
            return false;
        }
        if (cur->parent_id.empty())
        {
            break;
        }
        cur = FindSetting(cur->parent_id);
    }
    return settings == nullptr || HasRealChoice(spec, *settings, choices);
}

bool EvaluateSettingEnabled(const SettingSpec& spec, const Settings* settings,
                            const SettingConditionContext& conditions)
{
    if (!EvaluateSettingCondition(spec.enabled_when, conditions))
    {
        return false;
    }
    return settings == nullptr || spec.is_enabled == nullptr ||
           spec.is_enabled(*settings, conditions);
}

std::uint8_t EvaluateSettingIndent(const SettingSpec& spec) noexcept
{
    if (spec.parent_id.empty())
    {
        return 0U;
    }
    const SettingSpec* parent = FindSetting(spec.parent_id);
    if (parent == nullptr || parent->menu_group != spec.menu_group ||
        parent->menu_section != spec.menu_section || parent->menu_order >= spec.menu_order)
    {
        return 0U;
    }
    return 1U;
}

bool HasRealChoice(const SettingSpec& spec, const Settings& st,
                   const DynamicChoicesRegistry* choices)
{
    if (spec.type == runtime::SettingType::Choice)
    {
        return spec.choices.size() > 1U;
    }
    if (spec.type == runtime::SettingType::String && spec.has_dynamic_choices)
    {
        return EffectiveDynamicChoices(spec, st, choices).size() > 1U;
    }
    return true;
}

std::vector<std::string> SettingBadges(const SettingSpec& spec, bool assists_locked)
{
    constexpr std::size_t kMaxSettingBadges = 4U;
    std::vector<std::string> badges;
    badges.reserve(kMaxSettingBadges);
    if (spec.experimental)
    {
        badges.emplace_back("Experimental");
    }
    if (spec.restart_required || spec.apply_mode == ApplyMode::Restart)
    {
        badges.emplace_back("Requires Restart");
    }
    else if (spec.apply_mode == ApplyMode::OnQuit)
    {
        badges.emplace_back("On Exit");
    }
    if (spec.advanced)
    {
        badges.emplace_back("Advanced");
    }
    if (spec.cheat)
    {
        if (assists_locked)
        {
            badges.emplace_back("Hardcore Locked");
        }
        else if (!spec.id.starts_with("cheats."))
        {
            badges.emplace_back("Cheat");
        }
    }
    else if (spec.hardcore_locked && assists_locked)
    {
        badges.emplace_back("Hardcore Locked");
    }
    return badges;
}

Row MakeSettingRow(const SettingSpec& spec, Settings& st, const DynamicChoicesRegistry* choices,
                   const SettingRowFlags& flags)
{
    Row row = [&]() -> Row
    {
        if (spec.type == runtime::SettingType::Bool)
        {
            return BoolRow(spec, st);
        }
        if (spec.type == runtime::SettingType::Choice)
        {
            return ChoiceRow(spec, st);
        }
        if (spec.type == runtime::SettingType::String && spec.has_dynamic_choices)
        {
            return DynamicChoiceRow(spec, st, choices);
        }
        if (spec.type == runtime::SettingType::IntRange ||
            spec.type == runtime::SettingType::FloatRange)
        {
            return RangeRow(spec, st);
        }
        Row header;
        header.kind = Row::Kind::Header;
        header.label = std::string(spec.label);
        return header;
    }();
    row.id = spec.id;
    row.setting_id = spec.id;
    row.enabled = flags.enabled;
    row.indent = flags.indent;
    if (!flags.enabled && !spec.disabled_reason.empty())
    {
        row.disabled_reason = std::string(spec.disabled_reason);
    }
    row.visible = true;
    row.badges = SettingBadges(spec, flags.assists_locked);
    if (!spec.menu_help.empty())
    {
        row.help = spec.menu_help;
    }
    if (!row.disabled_reason.empty())
    {
        if (!row.help.empty())
        {
            row.help.append(" (");
            row.help.append(row.disabled_reason);
            row.help.push_back(')');
        }
        else
        {
            row.help = row.disabled_reason;
        }
    }
    return row;
}

std::string SettingTextID(std::string_view setting_id)
{
    return std::string("setting.").append(setting_id);
}

void LocalizeSettingRows(const Localization& localization, std::span<Row> rows)
{
    for (Row& row : rows)
    {
        if (row.setting_id.empty())
        {
            continue;
        }
        const auto* spec = FindSetting(row.setting_id);
        if (spec == nullptr)
        {
            continue;
        }
        row.label = LocalizedSettingText(localization, *spec, ".label", row.label);
        row.help = LocalizedSettingText(localization, *spec, ".help", row.help);
        if (spec->type == runtime::SettingType::Bool && row.options.size() == 2U)
        {
            row.options.front() = localization.Text("value.off", row.options.front());
            row.options.back() = localization.Text("value.on", row.options.back());
        }
        for (std::size_t i = 0U; i < std::min(spec->choices.size(), row.options.size()); ++i)
        {
            const std::string suffix = std::string(".choice.").append(spec->choices[i].config_name);
            row.options[i] = LocalizedSettingText(localization, *spec, suffix, row.options[i]);
        }
    }
}

bool IsSettingModified(const SettingSpec& spec, const Settings& st)
{
    if (spec.type == runtime::SettingType::Bool && spec.get_bool != nullptr)
    {
        return spec.get_bool(st) != spec.default_bool;
    }
    if ((spec.type == runtime::SettingType::Choice ||
         spec.type == runtime::SettingType::IntRange) &&
        spec.get_int != nullptr)
    {
        return spec.get_int(st) != spec.default_int;
    }
    if (spec.type == runtime::SettingType::FloatRange && spec.get_float != nullptr)
    {
        constexpr float kEpsilon = 0.01F;
        return std::fabs(spec.get_float(st) - spec.default_float) > kEpsilon;
    }
    if (spec.type == runtime::SettingType::String && spec.get_string != nullptr)
    {
        return spec.get_string(st) != spec.default_string;
    }
    if (spec.type == runtime::SettingType::StringList && spec.get_string_list != nullptr)
    {
        return !spec.get_string_list(st).empty();
    }
    return false;
}

void ApplySettingPreset(const SettingPreset& preset, Settings& st)
{
    for (const SettingPresetOverride& override_value : preset.overrides)
    {
        const SettingSpec* spec = FindSetting(override_value.setting_id);
        if (spec == nullptr)
        {
            continue;
        }
        if (spec->type == runtime::SettingType::Bool && spec->set_bool != nullptr)
        {
            spec->set_bool(st, override_value.value != 0);
        }
        else if ((spec->type == runtime::SettingType::Choice ||
                  spec->type == runtime::SettingType::IntRange) &&
                 spec->set_int != nullptr)
        {
            spec->set_int(st, override_value.value);
        }
        else if (spec->type == runtime::SettingType::FloatRange && spec->set_float != nullptr)
        {
            spec->set_float(st, static_cast<float>(override_value.value) / kPercentF);
        }
    }
}

void ResetSettingToDefault(const SettingSpec& spec, Settings& st)
{
    if (spec.type == runtime::SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(st, spec.default_bool);
    }
    else if ((spec.type == runtime::SettingType::Choice ||
              spec.type == runtime::SettingType::IntRange) &&
             spec.set_int != nullptr)
    {
        spec.set_int(st, spec.default_int);
    }
    else if (spec.type == runtime::SettingType::FloatRange && spec.set_float != nullptr)
    {
        spec.set_float(st, spec.default_float);
    }
    else if (spec.type == runtime::SettingType::String && spec.set_string != nullptr)
    {
        spec.set_string(st, spec.default_string);
    }
    else if (spec.type == runtime::SettingType::StringList && spec.set_string_list != nullptr)
    {
        spec.set_string_list(st, {});
    }
}

} // namespace ui
