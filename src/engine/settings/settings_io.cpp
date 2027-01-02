#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"
#include "engine/core/toml/toml_table.h"
#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/gameplay.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{

int MatchChoiceString(std::string_view lower, const SettingSpec& spec)
{
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.config_name == lower)
        {
            return opt.value;
        }
    }
    return -1;
}

int MatchChoiceInt(std::int64_t raw, const SettingSpec& spec)
{
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value == raw)
        {
            return opt.value;
        }
    }
    return -1;
}

int ChoiceValueFromString(const SettingSpec& spec, std::string_view raw)
{
    const std::string trimmed = core::string::LowerAscii(core::string::TrimAscii(raw));
    if (const int matched = MatchChoiceString(trimmed, spec); matched >= 0)
    {
        return matched;
    }
    if (!spec.has_hard_int_bounds)
    {
        return -1;
    }
    const auto num = core::string::ParseInt<std::int64_t>(trimmed);
    return (num && *num >= spec.hard_int_min && *num <= spec.hard_int_max) ? static_cast<int>(*num)
                                                                           : -1;
}

int ChoiceValueFromNode(const SettingSpec& spec, const toml::node& node)
{
    if (const auto* raw = node.as_integer())
    {
        const std::int64_t num = raw->get();
        if (spec.has_hard_int_bounds && num >= spec.hard_int_min && num <= spec.hard_int_max)
        {
            return static_cast<int>(num);
        }
        return spec.config_as_int ? MatchChoiceInt(num, spec) : -1;
    }
    const auto* text = spec.config_as_int ? nullptr : node.as_string();
    return text == nullptr ? -1 : ChoiceValueFromString(spec, text->get());
}

int NormalizedIntValue(std::int64_t raw, const SettingSpec& spec)
{
    if (spec.normalize_int != nullptr)
    {
        return spec.normalize_int(raw);
    }
    return static_cast<int>(
        core::math::Clamp<std::int64_t>(raw, SettingHardIntMin(spec), SettingHardIntMax(spec)));
}

std::string DottedPath(std::string_view section, std::string_view key)
{
    std::string path;
    path.reserve(section.size() + key.size() + 1U);
    path.append(section);
    path.push_back('.');
    path.append(key);
    return path;
}

toml::node_view<const toml::node> FindPathNode(const toml::table& table, std::string_view section,
                                               std::string_view key)
{
    return table.at_path(DottedPath(section, key));
}

const SettingSpec* FindCanonicalSetting(std::string_view section, std::string_view key)
{
    return FindSettingByKey(section, key);
}

bool ApplyGlowColorsNode(const toml::node& node, Settings& out)
{
    const auto* colors = node.as_array();
    if (colors == nullptr || colors->size() > out.glow_colors.size())
    {
        return false;
    }
    constexpr std::int64_t kMaxRgb24 = 0xFFFFFF;
    auto palette = Settings{}.glow_colors;
    for (std::size_t i = 0; i < colors->size(); ++i)
    {
        const auto* color = (*colors)[i].as_integer();
        if (color == nullptr || color->get() < 0 || color->get() > kMaxRgb24)
        {
            return false;
        }
        palette[i] = static_cast<int>(color->get());
    }
    out.glow_colors = palette;
    return true;
}

bool ApplySortOrdersNode(const toml::node& node, Settings& out)
{
    const auto* orders = node.as_array();
    if (orders == nullptr || orders->size() > out.sort_orders.size())
    {
        return false;
    }
    auto values = kDefaultSortOrders;
    for (std::size_t i = 0; i < orders->size(); ++i)
    {
        const auto* entry = (*orders)[i].as_integer();
        if (entry == nullptr || entry->get() < runtime::kSortOrderNone ||
            entry->get() > runtime::kMaxSortOrder)
        {
            return false;
        }
        values[i] = static_cast<int>(entry->get());
    }
    out.sort_orders = values;
    return true;
}

bool ApplyFloatNode(const toml::node& node, const SettingSpec& spec, Settings& out)
{
    std::optional<double> raw;
    if (const auto* real = node.as_floating_point())
    {
        raw = real->get();
    }
    else if (const auto* integer = node.as_integer())
    {
        raw = static_cast<double>(integer->get());
    }
    if (!raw || !std::isfinite(*raw) || *raw < spec.float_min || *raw > spec.float_max ||
        spec.set_float == nullptr)
    {
        return false;
    }
    spec.set_float(out, static_cast<float>(*raw));
    return true;
}

bool ApplyStringListNode(const toml::node& node, const SettingSpec& spec, Settings& out)
{
    const auto* array = node.as_array();
    if (array == nullptr || spec.set_string_list == nullptr)
    {
        return false;
    }
    std::vector<std::string> items;
    items.reserve(array->size());
    for (const toml::node& item : *array)
    {
        const auto* text = item.as_string();
        if (text == nullptr)
        {
            return false;
        }
        items.emplace_back(text->get());
    }
    spec.set_string_list(out, std::move(items));
    return true;
}

bool ApplyBoolNode(const SettingSpec& spec, const toml::node& node, Settings& out)
{
    const auto* value = node.as_boolean();
    if (value == nullptr || spec.set_bool == nullptr)
    {
        return false;
    }
    spec.set_bool(out, value->get());
    return true;
}

bool ApplyChoiceNode(const SettingSpec& spec, const toml::node& node, Settings& out)
{
    const int value = ChoiceValueFromNode(spec, node);
    if (value < 0 || spec.set_int == nullptr)
    {
        return false;
    }
    spec.set_int(out, value);
    return true;
}

bool ApplyIntRangeNode(const SettingSpec& spec, const toml::node& node, Settings& out)
{
    const auto* value = node.as_integer();
    if (value == nullptr || value->get() < SettingHardIntMin(spec) ||
        value->get() > SettingHardIntMax(spec) || spec.set_int == nullptr)
    {
        return false;
    }
    spec.set_int(out, static_cast<int>(value->get()));
    return true;
}

bool ApplyStringNode(const SettingSpec& spec, const toml::node& node, Settings& out)
{
    const auto* value = node.as_string();
    if (value == nullptr || spec.set_string == nullptr)
    {
        return false;
    }
    spec.set_string(out, value->get());
    return true;
}

bool ApplySettingNode(const SettingSpec& spec, const toml::node& node, Settings& out)
{
    switch (spec.type)
    {
    case SettingType::Bool:
        return ApplyBoolNode(spec, node, out);
    case SettingType::Choice:
        return ApplyChoiceNode(spec, node, out);
    case SettingType::IntRange:
        return ApplyIntRangeNode(spec, node, out);
    case SettingType::FloatRange:
        return ApplyFloatNode(node, spec, out);
    case SettingType::String:
    case SettingType::Path:
        return ApplyStringNode(spec, node, out);
    case SettingType::StringList:
        return ApplyStringListNode(node, spec, out);
    }
    return false;
}

bool IsKnownSectionPath(std::string_view path)
{
    return std::ranges::any_of(SettingsTable(), [path](const SettingSpec& spec)
                               { return SettingConfigSection(spec) == path; });
}

bool IsCanonicalTablePrefix(std::string_view path)
{
    if (IsKnownSectionPath(path))
    {
        return true;
    }
    return std::ranges::any_of(SettingsTable(),
                               [path](const SettingSpec& spec)
                               {
                                   const std::string_view section = SettingConfigSection(spec);
                                   return section.size() > path.size() &&
                                          section.starts_with(path) && section[path.size()] == '.';
                               });
}

bool ValidateInputValue(const toml::node& node)
{
    if (node.as_string() != nullptr)
    {
        return true;
    }
    const auto* array = node.as_array();
    if (array == nullptr)
    {
        return false;
    }
    return std::ranges::all_of(*array,
                               [](const toml::node& item) { return item.as_string() != nullptr; });
}

bool IsInputAction(std::string_view name)
{
    return std::ranges::any_of(ActionRegistry(),
                               [name](const ActionSpec& spec) { return spec.name == name; });
}

const InputSettingSpec* FindInputSetting(std::string_view name)
{
    for (const InputSettingSpec& spec : InputSettingsRegistry())
    {
        if (spec.key == name)
        {
            return &spec;
        }
    }
    return nullptr;
}

bool ValidateInputBindings(const toml::node& node)
{
    const auto* table = node.as_table();
    if (table == nullptr)
    {
        return false;
    }
    return std::ranges::all_of(
        *table, [](const auto& entry)
        { return IsInputAction(entry.first.str()) && ValidateInputValue(entry.second); });
}

bool ValidateInputStick(const InputSettingSpec& spec, const toml::node& node)
{
    const auto raw = node.value<double>();
    if (!raw || !std::isfinite(*raw))
    {
        return false;
    }
    const auto value = static_cast<float>(*raw);
    return value >= spec.min_value && value <= spec.max_value;
}

bool ValidateInputTable(const toml::table& table)
{
    return std::ranges::all_of(table,
                               [](const auto& entry)
                               {
                                   const std::string_view key = entry.first.str();
                                   if (key == "keys" || key == "pad")
                                   {
                                       return ValidateInputBindings(entry.second);
                                   }
                                   if (key == "keymap" || key == "confirm_layout")
                                   {
                                       const auto value = entry.second.value_or(std::string_view{});
                                       return key == "keymap"
                                                  ? std::ranges::contains(kKeymaps, value)
                                                  : std::ranges::contains(kConfirmLayouts, value);
                                   }
                                   const InputSettingSpec* spec = FindInputSetting(key);
                                   return spec != nullptr &&
                                          ValidateInputStick(*spec, entry.second);
                               });
}

constexpr std::array<std::string_view, 14> kRetiredVideoKeys = {
    "shadow_maps",           "gi_bounce",        "environment_light",  "mist",
    "footstep_particles",    "yoshikawa_style",  "sprite_lighting",    "character_micro_fx",
    "reactive_world_light",  "dynamic_caustics", "cinematic_vignette", "transition_polish",
    "spell_geometry_polish", "light_shafts",
};

[[nodiscard]] bool IsRetiredSettingKey(std::string_view key) noexcept
{
    constexpr std::string_view kVideoPrefix = "video.";
    if (key.starts_with(kVideoPrefix))
    {
        key.remove_prefix(kVideoPrefix.size());
    }
    return std::ranges::find(kRetiredVideoKeys, key) != kRetiredVideoKeys.end();
}

bool ValidateCanonicalLeaf(std::string_view section, std::string_view key, const toml::node& node,
                           Settings& scratch)
{
    if (section == "display.atmosphere" && key == "glow_colors")
    {
        return ApplyGlowColorsNode(node, scratch);
    }
    if (section == "display.atmosphere" && IsRetiredSettingKey(key))
    {
        return true;
    }
    if (section == "gameplay.qol" && key == "sort_orders")
    {
        return ApplySortOrdersNode(node, scratch);
    }
    const SettingSpec* spec = FindCanonicalSetting(section, key);
    return spec != nullptr && ApplySettingNode(*spec, node, scratch);
}

bool ValidateCanonicalSubtable(const toml::table& table, std::string_view prefix, Settings& scratch)
{
    for (const auto& [name, node] : table)
    {
        const std::string path = DottedPath(prefix, name.str());
        if (node.is_table())
        {
            if (!IsCanonicalTablePrefix(path) ||
                !ValidateCanonicalSubtable(*node.as_table(), path, scratch))
            {
                return false;
            }
            continue;
        }
        if (!ValidateCanonicalLeaf(prefix, name.str(), node, scratch))
        {
            return false;
        }
    }
    return true;
}

bool HasCanonicalSchemaVersion(const toml::table& root)
{
    const toml::node* version = root.get("schema_version");
    const toml::node* schema = root.get("schema");
    if (version == nullptr && schema == nullptr)
    {
        return false;
    }
    if (version != nullptr &&
        (!version->is_integer() || version->value<std::int64_t>() != kSettingsSchemaVersion))
    {
        return false;
    }
    if (schema != nullptr &&
        (!schema->is_integer() || schema->value<std::int64_t>() != kSettingsSchemaVersion))
    {
        return false;
    }
    return true;
}

bool IsPresetMetaKey(std::string_view prefix, std::string_view key) noexcept
{
    return prefix.empty() &&
           (key == "schema" || key == "schema_version" || key == "name" || key == "description");
}

bool ValidatePresetMetaNode(std::string_view key, const toml::node& node) noexcept
{
    return (key != "name" && key != "description") || node.is_string();
}

const SettingSpec* FindPresetSpec(std::string_view prefix, std::string_view key,
                                  std::string_view path) noexcept
{
    const SettingSpec* spec = prefix.empty() ? FindSetting(key) : FindCanonicalSetting(prefix, key);
    return spec != nullptr ? spec : FindSetting(path);
}

bool ValidatePresetLeaf(std::string_view prefix, std::string_view key, std::string_view path,
                        const toml::node& node, Settings& scratch)
{
    if (IsRetiredSettingKey(key) || IsRetiredSettingKey(path))
    {
        return true;
    }
    const SettingSpec* spec = FindPresetSpec(prefix, key, path);
    return spec != nullptr && ApplySettingNode(*spec, node, scratch);
}

bool ValidatePresetSubtable(const toml::table& table, std::string_view prefix, Settings& scratch)
{
    for (const auto& [name, node] : table)
    {
        const std::string_view key = name.str();
        if (IsPresetMetaKey(prefix, key))
        {
            if (!ValidatePresetMetaNode(key, node))
            {
                return false;
            }
            continue;
        }
        const std::string path = prefix.empty() ? std::string(key) : DottedPath(prefix, key);
        const bool ok = node.is_table() ? ValidatePresetSubtable(*node.as_table(), path, scratch)
                                        : ValidatePresetLeaf(prefix, key, path, node, scratch);
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

bool ValidatePresetsTable(const toml::table& table, Settings& scratch)
{
    return std::ranges::all_of(table,
                               [&scratch](const auto& entry)
                               {
                                   const auto* child = entry.second.as_table();
                                   return child != nullptr &&
                                          ValidatePresetSubtable(*child, {}, scratch);
                               });
}

bool ValidateRootEntry(std::string_view key, const toml::node& node, Settings& scratch)
{
    const auto* table = node.as_table();
    if (table == nullptr)
    {
        return false;
    }
    if (key == "input")
    {
        return ValidateInputTable(*table);
    }
    if (key == "presets")
    {
        return ValidatePresetsTable(*table, scratch);
    }
    return IsCanonicalTablePrefix(key) && ValidateCanonicalSubtable(*table, key, scratch);
}

bool ValidateCanonicalTable(const toml::table& root)
{
    if (!HasCanonicalSchemaVersion(root))
    {
        return false;
    }
    Settings scratch;
    return std::ranges::all_of(root,
                               [&scratch](const auto& entry)
                               {
                                   const auto key = entry.first.str();
                                   return key == "schema_version" || key == "schema" ||
                                          ValidateRootEntry(key, entry.second, scratch);
                               });
}

Settings DecodeCanonicalTable(const toml::table& table)
{
    Settings out;
    for (const std::string_view early_id :
         {"gameplay.mode_preset", "cheats.scaling_curve", "video.ui_scale"})
    {
        if (const SettingSpec* spec = FindSetting(early_id); spec != nullptr)
        {
            const auto node =
                FindPathNode(table, SettingConfigSection(*spec), SettingConfigKey(*spec));
            if (const toml::node* raw = node.node(); raw != nullptr)
            {
                (void)ApplySettingNode(*spec, *raw, out);
            }
        }
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.id == "gameplay.mode_preset" || spec.id == "cheats.scaling_curve" ||
            spec.id == "video.ui_scale")
        {
            continue;
        }
        const auto node = FindPathNode(table, SettingConfigSection(spec), SettingConfigKey(spec));
        if (const toml::node* raw = node.node(); raw != nullptr)
        {
            (void)ApplySettingNode(spec, *raw, out);
        }
    }
    if (const toml::node* glow = FindPathNode(table, "display.atmosphere", "glow_colors").node();
        glow != nullptr)
    {
        (void)ApplyGlowColorsNode(*glow, out);
    }
    if (const toml::node* orders = FindPathNode(table, "gameplay.qol", "sort_orders").node();
        orders != nullptr)
    {
        (void)ApplySortOrdersNode(*orders, out);
    }
    return out;
}

toml::table& SubTable(toml::table& table, std::string_view name)
{
    if (!table[name].is_table())
    {
        table.insert_or_assign(name, toml::table{});
    }
    return *table[name].as_table();
}

toml::table& SubTablePath(toml::table& table, std::string_view dotted)
{
    toml::table* current = &table;
    std::size_t pos = 0U;
    while (pos <= dotted.size())
    {
        const std::size_t dot = dotted.find('.', pos);
        const std::string_view part =
            dotted.substr(pos, dot == std::string_view::npos ? std::string_view::npos : dot - pos);
        current = &SubTable(*current, part);
        if (dot == std::string_view::npos)
        {
            break;
        }
        pos = dot + 1U;
    }
    return *current;
}

bool ErasePathFromTable(toml::table& table, std::string_view section, std::string_view key)
{
    const std::size_t dot = section.find('.');
    if (dot == std::string_view::npos)
    {
        auto* child = table[section].as_table();
        if (child == nullptr || child->erase(key) == 0U)
        {
            return false;
        }
        if (child->empty())
        {
            table.erase(section);
        }
        return true;
    }
    const std::string_view head = section.substr(0U, dot);
    auto* child = table[head].as_table();
    if (child == nullptr || !ErasePathFromTable(*child, section.substr(dot + 1U), key))
    {
        return false;
    }
    if (child->empty())
    {
        table.erase(head);
    }
    return true;
}

void ErasePath(toml::table& table, std::string_view section, std::string_view key)
{
    (void)ErasePathFromTable(table, section, key);
}

void WriteChoiceToTOML(toml::table& section, const SettingSpec& spec, const Settings& settings)
{
    int value = spec.get_int(settings);
    if (spec.normalize_int != nullptr)
    {
        value = spec.normalize_int(value);
    }
    if (spec.config_as_int || (spec.has_hard_int_bounds && MatchChoiceInt(value, spec) < 0))
    {
        section.insert_or_assign(SettingConfigKey(spec), static_cast<std::int64_t>(value));
        return;
    }
    section.insert_or_assign(SettingConfigKey(spec), ChoiceConfigName(spec, value));
}

void WriteScalarSettingToTOML(toml::table& section, const SettingSpec& spec,
                              const Settings& settings)
{
    switch (spec.type)
    {
    case SettingType::Bool:
        if (spec.get_bool != nullptr)
        {
            section.insert_or_assign(SettingConfigKey(spec), spec.get_bool(settings));
        }
        break;
    case SettingType::Choice:
        if (spec.get_int != nullptr)
        {
            WriteChoiceToTOML(section, spec, settings);
        }
        break;
    case SettingType::IntRange:
        if (spec.get_int != nullptr)
        {
            const int value = NormalizedIntValue(spec.get_int(settings), spec);
            section.insert_or_assign(SettingConfigKey(spec), static_cast<std::int64_t>(value));
        }
        break;
    case SettingType::FloatRange:
        if (spec.get_float != nullptr)
        {
            const float value =
                core::math::Clamp(spec.get_float(settings), spec.float_min, spec.float_max);
            section.insert_or_assign(SettingConfigKey(spec), static_cast<double>(value));
        }
        break;
    case SettingType::String:
    case SettingType::Path:
        if (spec.get_string != nullptr)
        {
            section.insert_or_assign(SettingConfigKey(spec), spec.get_string(settings));
        }
        break;
    case SettingType::StringList:
        break;
    }
}

void WriteSettingToTOML(toml::table& table, const SettingSpec& spec, const Settings& settings)
{
    toml::table& section = SubTablePath(table, SettingConfigSection(spec));
    if (spec.type == SettingType::StringList && spec.get_string_list != nullptr)
    {
        toml::array values;
        for (const std::string& item : spec.get_string_list(settings))
        {
            values.push_back(item);
        }
        section.insert_or_assign(SettingConfigKey(spec), std::move(values));
        return;
    }
    WriteScalarSettingToTOML(section, spec, settings);
}

bool SameSettingValue(const SettingSpec& spec, const Settings& lhs, const Settings& rhs);
bool KeepsLaunchOverride(const SettingSpec& spec, const Settings& settings,
                         const LaunchOverrides* overrides);

void WriteSavedSetting(toml::table& table, const SettingSpec& spec, const Settings& normalized,
                       const LaunchOverrides* overrides)
{
    if (spec.id == "video.look_preset")
    {
        ErasePath(table, SettingConfigSection(spec), SettingConfigKey(spec));
        if (DetectLookPreset(normalized) != static_cast<int>(LookPreset::Custom))
        {
            WriteSettingToTOML(table, spec, normalized);
        }
        return;
    }
    if (spec.id == "gameplay.mode_preset")
    {
        ErasePath(table, SettingConfigSection(spec), SettingConfigKey(spec));
        if (DetectGameplayPreset(normalized) != static_cast<int>(GameplayPreset::Custom))
        {
            WriteSettingToTOML(table, spec, normalized);
        }
        return;
    }
    if (spec.save_in_bulk && !KeepsLaunchOverride(spec, normalized, overrides))
    {
        WriteSettingToTOML(table, spec, normalized);
    }
}

void WriteGlowColorsToTable(toml::table& table, std::span<const int> colors)
{
    toml::array encoded;
    std::size_t active = colors.size();
    while (active > 0U && colors[active - 1U] < 0)
    {
        --active;
    }
    for (std::size_t i = 0U; i < active; ++i)
    {
        encoded.push_back(static_cast<std::int64_t>(colors[i]));
    }
    SubTablePath(table, "display.atmosphere").insert_or_assign("glow_colors", std::move(encoded));
}

void WriteSavedGlowColors(toml::table& table, const Settings& normalized)
{
    const Settings default_glow{};
    if (normalized.glow_colors == default_glow.glow_colors)
    {
        ErasePath(table, "display.atmosphere", "glow_colors");
        return;
    }
    WriteGlowColorsToTable(table, normalized.glow_colors);
}

void WriteSortOrdersToTable(toml::table& table, std::span<const int> orders)
{
    std::size_t active_len = 0U;
    const std::size_t limit = std::min(orders.size(), runtime::kMaxSortLists);
    for (std::size_t i = 0U; i < limit; ++i)
    {
        if (orders[i] >= 0 && orders[i] <= runtime::kMaxSortOrder)
        {
            active_len = i + 1U;
        }
    }
    if (active_len == 0U)
    {
        ErasePath(table, "gameplay.qol", "sort_orders");
        return;
    }
    toml::array encoded;
    for (std::size_t i = 0U; i < active_len; ++i)
    {
        const int value =
            (orders[i] >= runtime::kSortOrderNone && orders[i] <= runtime::kMaxSortOrder)
                ? orders[i]
                : runtime::kSortOrderNone;
        encoded.push_back(static_cast<std::int64_t>(value));
    }
    SubTablePath(table, "gameplay.qol").insert_or_assign("sort_orders", std::move(encoded));
}

bool SameSettingValue(const SettingSpec& spec, const Settings& lhs, const Settings& rhs)
{
    toml::table lhs_table;
    toml::table rhs_table;
    WriteSettingToTOML(lhs_table, spec, lhs);
    WriteSettingToTOML(rhs_table, spec, rhs);
    return lhs_table == rhs_table;
}

bool KeepsLaunchOverride(const SettingSpec& spec, const Settings& settings,
                         const LaunchOverrides* overrides)
{
    return overrides != nullptr && !SameSettingValue(spec, overrides->file, overrides->launch) &&
           SameSettingValue(spec, settings, overrides->launch);
}

toml::table BuildCanonicalDefaultTable()
{
    toml::table table;
    table.insert_or_assign("schema_version", static_cast<std::int64_t>(kSettingsSchemaVersion));
    const Settings defaults{};
    for (const SettingSpec& spec : SettingsTable())
    {
        WriteSavedSetting(table, spec, defaults, nullptr);
    }
    return table;
}

std::string SerializeTable(const toml::table& table)
{
    return core::toml::SerializeTable(table, core::toml::StringQuoteStyle::PreferLiteral);
}

bool WriteTableFile(const std::filesystem::path& file, const toml::table& table)
{
    const std::string text = SerializeTable(table);
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    std::string error;
    if (core::fs::WriteFileAtomic(file, bytes, &error))
    {
        return true;
    }
    core::Log::Warn("settings", "cannot write \"{}\": {}", file.string(), error);
    return false;
}

bool WriteCanonicalDefaults(const std::filesystem::path& file)
{
    if (file.empty())
    {
        return false;
    }
    return WriteTableFile(file, BuildCanonicalDefaultTable());
}

bool LoadCanonicalTable(const std::filesystem::path& file, toml::table& out)
{
    std::error_code ec;
    if (!std::filesystem::exists(file, ec))
    {
        return false;
    }
    toml::parse_result parsed = toml::parse_file(file.string());
    if (!parsed || !ValidateCanonicalTable(parsed.table()))
    {
        return false;
    }
    out = std::move(parsed).table();
    return true;
}

template <typename Fn> bool UpdateSettingsFile(const std::filesystem::path& file, Fn&& mutate)
{
    if (file.empty())
    {
        return false;
    }
    toml::table table;
    if (!LoadCanonicalTable(file, table))
    {
        table = BuildCanonicalDefaultTable();
    }
    std::forward<Fn>(mutate)(table);
    if (!ValidateCanonicalTable(table))
    {
        core::Log::Warn("settings", "refusing to write invalid settings to \"{}\"", file.string());
        return false;
    }
    return WriteTableFile(file, table);
}

bool SetAssignmentError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
    return false;
}

bool AssignChoiceIntValue(const SettingSpec& spec, std::int64_t num, std::string_view trimmed,
                          Settings& settings, std::string* error_out)
{
    const int value = MatchChoiceInt(num, spec);
    if (value >= 0)
    {
        spec.set_int(settings, value);
        return true;
    }
    if (spec.has_hard_int_bounds && num >= spec.hard_int_min && num <= spec.hard_int_max)
    {
        spec.set_int(settings, static_cast<int>(num));
        return true;
    }
    return SetAssignmentError(error_out,
                              std::format(R"(invalid choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignChoiceValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    // A numeric choice name such as the 1080p movie tier can differ from its stored ID.
    const int value = MatchChoiceString(core::string::LowerAscii(trimmed), spec);
    if (value >= 0)
    {
        spec.set_int(settings, value);
        return true;
    }
    if (const auto num = core::string::ParseInt<std::int64_t>(trimmed))
    {
        return AssignChoiceIntValue(spec, *num, trimmed, settings, error_out);
    }
    return SetAssignmentError(error_out,
                              std::format(R"(unknown choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignFloatValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                      std::string* error_out)
{
    const auto val =
        spec.set_float != nullptr ? core::string::ParseFiniteFloat<float>(trimmed) : std::nullopt;
    if (!val)
    {
        return SetAssignmentError(
            error_out, std::format(R"(expected number for "{}" (got "{}"))", spec.id, trimmed));
    }
    spec.set_float(settings, core::math::Clamp(*val, spec.float_min, spec.float_max));
    return true;
}

bool AssignScalarValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        const auto parsed = ParseBoolText(trimmed);
        if (!parsed)
        {
            return SetAssignmentError(
                error_out, std::format(R"(invalid boolean "{}" for "{}")", trimmed, spec.id));
        }
        spec.set_bool(settings, *parsed);
        return true;
    }
    if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        const auto num = core::string::ParseInt<std::int64_t>(trimmed);
        if (!num)
        {
            return SetAssignmentError(
                error_out,
                std::format(R"(expected integer for "{}" (got "{}"))", spec.id, trimmed));
        }
        spec.set_int(settings, NormalizedIntValue(*num, spec));
        return true;
    }
    return AssignFloatValue(spec, trimmed, settings, error_out);
}

bool AssignStringListValue(const SettingSpec& spec, std::string_view raw_val, Settings& settings,
                           std::string* error_out)
{
    const std::string text = std::format("value = {}", raw_val);
    toml::parse_result parsed = toml::parse(text);
    const toml::node* node = parsed ? parsed.table()["value"].node() : nullptr;
    if (node == nullptr || !ApplySettingNode(spec, *node, settings))
    {
        return SetAssignmentError(error_out,
                                  std::format(R"(expected TOML string array for "{}")", spec.id));
    }
    return true;
}

void BackupInvalidSettingsFile(const std::filesystem::path& file) noexcept
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec))
    {
        return;
    }
    std::filesystem::path backup = file;
    backup += ".bak";
    std::filesystem::copy_file(file, backup, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        core::Log::Warn("settings", "failed to back up invalid \"{}\" to \"{}\": {}", file.string(),
                        backup.string(), ec.message());
    }
}

Settings DecodeSettings(toml::parse_result parsed, const std::filesystem::path& file)
{
    if (!parsed)
    {
        core::Log::Warn("settings", "cannot read \"{}\": {}; resetting to defaults", file.string(),
                        parsed.error().description());
        BackupInvalidSettingsFile(file);
        (void)WriteCanonicalDefaults(file);
        return {};
    }
    if (!ValidateCanonicalTable(parsed.table()))
    {
        core::Log::Warn("settings",
                        "\"{}\" is not valid canonical schema {}; resetting to defaults",
                        file.string(), kSettingsSchemaVersion);
        BackupInvalidSettingsFile(file);
        (void)WriteCanonicalDefaults(file);
        return {};
    }
    return DecodeCanonicalTable(parsed.table());
}

}

Settings ReadSettings(const std::filesystem::path& file)
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec))
    {
        return {};
    }
    return DecodeSettings(toml::parse_file(file.string()), file);
}

Settings ReadLaunchSettings(const Options& options, const std::filesystem::path& file)
{
    if (!options.packed_config)
    {
        return ReadSettings(file);
    }
    auto parsed = toml::parse(*options.packed_config);
    if (!parsed)
    {
        core::Log::Warn("settings", "cannot read packed config \"{}\": {}", file.string(),
                        parsed.error().description());
        return {};
    }
    // A profile may change presentation and gameplay, never host file locations.
    parsed.table().erase("disc");
    parsed.table().erase("saves");
    if (!ValidateCanonicalTable(parsed.table()))
    {
        core::Log::Warn("settings",
                        "packed config \"{}\" is not valid canonical schema {}; "
                        "rejecting it without changing user settings",
                        file.string(), kSettingsSchemaVersion);
        return {};
    }
    return DecodeCanonicalTable(parsed.table());
}

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc)
{
    return !disc.empty() &&
           UpdateSettingsFile(
               file, [&](toml::table& table)
               { SubTable(table, "disc").insert_or_assign("path", disc.generic_string()); });
}

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height)
{
    return width != 0 && height != 0 &&
           UpdateSettingsFile(
               file,
               [&](toml::table& table)
               {
                   toml::table& window = SubTablePath(table, "display.window");
                   window.insert_or_assign("width", static_cast<std::int64_t>(width));
                   window.insert_or_assign("height", static_cast<std::int64_t>(height));
               });
}

bool SaveSortOrders(const std::filesystem::path& file, std::span<const int> orders)
{
    return !file.empty() && UpdateSettingsFile(file, [&](toml::table& table)
                                               { WriteSortOrdersToTable(table, orders); });
}

int MatchSettingChoiceToken(const SettingSpec& spec, std::string_view text)
{
    return MatchChoiceString(core::string::LowerAscii(core::string::TrimAscii(text)), spec);
}

int MatchSettingChoiceIntValue(const SettingSpec& spec, std::int64_t raw)
{
    return MatchChoiceInt(raw, spec);
}

bool SaveSettings(const std::filesystem::path& file, const Settings& settings,
                  const LaunchOverrides* overrides)
{
    Settings normalized = settings;
    constexpr int kMaxHUDMode = 2;
    normalized.metrics_hud_mode = core::math::Clamp(normalized.metrics_hud_mode, 0, kMaxHUDMode);
    return UpdateSettingsFile(file,
                              [&](toml::table& table)
                              {
                                  table.insert_or_assign(
                                      "schema_version",
                                      static_cast<std::int64_t>(kSettingsSchemaVersion));
                                  for (const SettingSpec& spec : SettingsTable())
                                  {
                                      WriteSavedSetting(table, spec, normalized, overrides);
                                  }
                                  // Mod-profile glow palettes are owned by the pack profile; keep
                                  // the user's saved palette on disk while overrides are active.
                                  if (overrides == nullptr)
                                  {
                                      WriteSavedGlowColors(table, normalized);
                                  }
                                  WriteSortOrdersToTable(table, normalized.sort_orders);
                              });
}

bool UpdateConfigSection(const std::filesystem::path& file, std::string_view section,
                         std::string_view section_toml)
{
    toml::parse_result parsed_section = toml::parse(section_toml);
    if (!parsed_section)
    {
        return false;
    }
    toml::table section_table = std::move(parsed_section).table();
    return UpdateSettingsFile(
        file,
        [&](toml::table& table)
        {
            const std::size_t dot = section.rfind('.');
            if (dot == std::string_view::npos)
            {
                table.insert_or_assign(std::string(section), std::move(section_table));
                return;
            }
            SubTablePath(table, section.substr(0U, dot))
                .insert_or_assign(std::string(section.substr(dot + 1U)), std::move(section_table));
        });
}

bool ApplySettingAssignment(Settings& settings, std::string_view assignment, std::string* error_out)
{
    const std::size_t eq = assignment.find('=');
    if (eq == std::string_view::npos)
    {
        return SetAssignmentError(error_out,
                                  std::format(R"(expected KEY=VALUE (got "{}"))", assignment));
    }
    const std::string_view key = core::string::TrimAscii(assignment.substr(0U, eq));
    if (IsRetiredSettingKey(key))
    {
        return true;
    }
    const std::string_view raw_val = assignment.substr(eq + 1U);
    const std::string_view trimmed = core::string::TrimAscii(raw_val);
    const SettingSpec* spec = FindSetting(key);
    if (spec == nullptr)
    {
        return SetAssignmentError(error_out, std::format(R"(unknown setting "{}")", key));
    }
    if (spec->type == SettingType::Choice && spec->set_int != nullptr)
    {
        return AssignChoiceValue(*spec, trimmed, settings, error_out);
    }
    if ((spec->type == SettingType::String || spec->type == SettingType::Path) &&
        spec->set_string != nullptr)
    {
        spec->set_string(settings, raw_val);
        return true;
    }
    if (spec->type == SettingType::StringList && spec->set_string_list != nullptr)
    {
        return AssignStringListValue(*spec, raw_val, settings, error_out);
    }
    return AssignScalarValue(*spec, trimmed, settings, error_out);
}

namespace
{

bool FormatTomlLeafAssignment(const toml::node& node, std::string& out)
{
    if (const auto* b = node.as_boolean())
    {
        out = b->get() ? "true" : "false";
        return true;
    }
    if (const auto* i = node.as_integer())
    {
        out = std::to_string(i->get());
        return true;
    }
    if (const auto* f = node.as_floating_point())
    {
        if (!std::isfinite(f->get()))
        {
            return false;
        }
        out = std::format("{}", f->get());
        return true;
    }
    if (const auto* s = node.as_string())
    {
        out = s->get();
        return true;
    }
    if (const auto* arr = node.as_array())
    {
        out.clear();
        core::toml::AppendArray(out, *arr, core::toml::StringQuoteStyle::PreferLiteral);
        return true;
    }
    return false;
}

bool ApplyPresetLeaf(std::string_view prefix, std::string_view key, std::string_view path,
                     const toml::node& node, Settings& out, std::string* error_out)
{
    if (IsRetiredSettingKey(key) || IsRetiredSettingKey(path))
    {
        return true;
    }
    const SettingSpec* spec = FindPresetSpec(prefix, key, path);
    if (spec == nullptr)
    {
        return SetAssignmentError(error_out, std::format(R"(unknown preset setting "{}")", path));
    }
    std::string value_text;
    if (!FormatTomlLeafAssignment(node, value_text))
    {
        return SetAssignmentError(error_out,
                                  std::format(R"(unsupported value type for "{}")", path));
    }
    return ApplySettingAssignment(out, std::format("{}={}", spec->id, value_text), error_out);
}

bool ApplyPresetSubtable(const toml::table& table, std::string_view prefix, Settings& out,
                         std::string* error_out)
{
    for (const auto& [name, node] : table)
    {
        const std::string_view key = name.str();
        if (IsPresetMetaKey(prefix, key))
        {
            if (!ValidatePresetMetaNode(key, node))
            {
                return SetAssignmentError(
                    error_out, std::format(R"(preset metadata "{}" must be a string)", key));
            }
            continue;
        }
        const std::string path = prefix.empty() ? std::string(key) : DottedPath(prefix, key);
        const bool ok = node.is_table()
                            ? ApplyPresetSubtable(*node.as_table(), path, out, error_out)
                            : ApplyPresetLeaf(prefix, key, path, node, out, error_out);
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

bool IsSafePresetName(std::string_view name) noexcept
{
    return !name.empty() && name.find('/') == std::string_view::npos &&
           name.find('\\') == std::string_view::npos && name.find("..") == std::string_view::npos;
}

constexpr std::size_t kMaxProfileSectionDepth = 2U;

struct ProfileLeaf
{
    std::string section;
    std::string key;
    const toml::node* node = nullptr;
};

bool CollectProfileLeaves(const toml::table& table, std::string_view prefix,
                          std::vector<ProfileLeaf>& leaves, std::size_t depth)
{
    if (table.empty() || depth > kMaxProfileSectionDepth)
    {
        return false;
    }
    bool has_leaf = false;
    for (const auto& [key, node] : table)
    {
        if (const auto* child = node.as_table())
        {
            if (depth >= kMaxProfileSectionDepth)
            {
                return false;
            }
            if (!CollectProfileLeaves(*child, DottedPath(prefix, key.str()), leaves, depth + 1U))
            {
                return false;
            }
            continue;
        }
        has_leaf = true;
        leaves.push_back({std::string(prefix), std::string(key.str()), &node});
    }
    return has_leaf || !leaves.empty();
}

bool CollectProfileSections(const toml::table& profile, std::vector<ProfileLeaf>& leaves)
{
    bool has_section = false;
    for (const auto& [key, node] : profile)
    {
        if (key == "schema_version" || key == "schema")
        {
            continue;
        }
        const auto* section = node.as_table();
        if (section == nullptr || section->empty())
        {
            return false;
        }
        has_section = true;
        const std::size_t before = leaves.size();
        if (!CollectProfileLeaves(*section, key.str(), leaves, 1U) || leaves.size() == before)
        {
            return false;
        }
    }
    return has_section;
}

} // namespace

bool ApplyCliSettingOverrides(const Options& options, Settings& settings, std::string* error_out)
{
    bool ok = true;
    if (options.fullscreen_override.has_value())
    {
        settings.fullscreen = *options.fullscreen_override;
    }
    if (options.mute_audio)
    {
        settings.mute_output = true;
    }
    for (const std::string& assignment : options.set_overrides)
    {
        std::string err;
        if (!ApplySettingAssignment(settings, assignment, &err))
        {
            if (error_out != nullptr)
            {
                *error_out = err;
            }
            ok = false;
        }
    }
    if (options.vanilla)
    {
        // The overlay also applies post effects, even with video features disabled.
        detail::ClearSceneVisualEffects(settings);
    }
    return ok;
}

bool LoadPresetToml(std::string_view toml_text, std::string_view preset_name, Settings& settings,
                    std::string* error_out)
{
    toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        return SetAssignmentError(error_out, std::string(parsed.error().description()));
    }
    const toml::table& root = parsed.table();
    if (!HasCanonicalSchemaVersion(root))
    {
        return SetAssignmentError(
            error_out, std::format("preset requires schema = {}", kSettingsSchemaVersion));
    }
    const toml::table* target = &root;
    if (!preset_name.empty())
    {
        const toml::table* presets = root["presets"].as_table();
        if (presets == nullptr)
        {
            return SetAssignmentError(
                error_out,
                std::format(R"(preset "{}" not found (missing [presets]))", preset_name));
        }
        target = (*presets)[preset_name].as_table();
        if (target == nullptr)
        {
            return SetAssignmentError(error_out,
                                      std::format(R"(preset "{}" not found)", preset_name));
        }
    }
    else if (const toml::table* nested = root["settings"].as_table(); nested != nullptr)
    {
        target = nested;
    }
    Settings candidate = settings;
    if (!ApplyPresetSubtable(*target, {}, candidate, error_out))
    {
        return false;
    }
    settings = std::move(candidate);
    return true;
}

bool ApplyProfileToml(std::string_view toml_text, Settings& settings,
                      ProfileSettingFilter allow_setting, bool allow_glow_colors)
{
    if (toml_text.empty() || toml_text.contains('\0'))
    {
        return false;
    }
    auto parsed = toml::parse(toml_text);
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    if (!HasCanonicalSchemaVersion(root))
    {
        return false;
    }
    std::vector<ProfileLeaf> leaves;
    if (!CollectProfileSections(root, leaves))
    {
        return false;
    }
    std::map<const SettingSpec*, const toml::node*> selected;
    const toml::node* glow = nullptr;
    for (const ProfileLeaf& leaf : leaves)
    {
        if (allow_glow_colors && leaf.section == "display.atmosphere" && leaf.key == "glow_colors")
        {
            if (glow != nullptr)
            {
                return false;
            }
            glow = leaf.node;
            continue;
        }
        const SettingSpec* spec = FindSettingByKey(leaf.section, leaf.key);
        if (spec == nullptr || (allow_setting != nullptr && !allow_setting(*spec)))
        {
            return false;
        }
        if (!selected.try_emplace(spec, leaf.node).second)
        {
            return false;
        }
    }
    if (selected.empty() && glow == nullptr)
    {
        return false;
    }
    Settings candidate = settings;
    for (const SettingSpec& spec : SettingsTable())
    {
        const auto it = selected.find(&spec);
        if (it != selected.end() && !ApplySettingNode(spec, *it->second, candidate))
        {
            return false;
        }
    }
    if (glow != nullptr && !ApplyGlowColorsNode(*glow, candidate))
    {
        return false;
    }
    settings = std::move(candidate);
    return true;
}

bool LoadPresetFile(const std::filesystem::path& file, Settings& settings, std::string* error_out)
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec))
    {
        return SetAssignmentError(error_out,
                                  std::format(R"(preset file "{}" not found)", file.string()));
    }
    std::string error;
    const auto bytes = core::fs::ReadFileBytes(file, &error);
    if (!bytes)
    {
        return SetAssignmentError(
            error_out, std::format(R"(cannot read preset file "{}": {})", file.string(), error));
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return LoadPresetToml(text, {}, settings, error_out);
}

bool LoadPresetFromDirectory(const std::filesystem::path& presets_dir, std::string_view name,
                             Settings& settings, std::string* error_out)
{
    if (!IsSafePresetName(name))
    {
        return SetAssignmentError(error_out, std::format(R"(invalid preset name "{}")", name));
    }
    std::filesystem::path file = presets_dir / std::format("{}.toml", name);
    return LoadPresetFile(file, settings, error_out);
}

std::vector<std::string> ListCustomPresets(const std::filesystem::path& presets_dir)
{
    std::vector<std::string> names;
    std::error_code ec;
    if (presets_dir.empty() || !std::filesystem::is_directory(presets_dir, ec))
    {
        return names;
    }
    for (const auto& entry : std::filesystem::directory_iterator(presets_dir, ec))
    {
        std::error_code file_ec;
        if (ec || !entry.is_regular_file(file_ec) || file_ec)
        {
            continue;
        }
        const std::filesystem::path& path = entry.path();
        if (path.extension() == ".toml")
        {
            names.push_back(path.stem().string());
        }
    }
    std::ranges::sort(names);
    return names;
}

}
