#include "api/runtime/gameplay.h"
#include "base/fs.h"
#include "base/log.h"
#include "base/math.h"
#include "base/strings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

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
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{

int MatchScenePresetAlias(std::string_view lower) noexcept
{
    constexpr int kVanilla = 0;
    constexpr int kCrispHd = 1;
    constexpr int kHd2dWarm = 2;
    constexpr int kCinematicGi = 3;
    constexpr int kChristmas = 4;
    constexpr int kNight = 5;
    constexpr std::array<std::pair<std::string_view, int>, 7> kAliases = {{
        {"original", kVanilla},
        {"subtle", kCrispHd},
        {"remastered", kHd2dWarm},
        {"vivid", kCinematicGi},
        {"seasons", kChristmas},
        {"winter", kChristmas},
        {"moonlit", kNight},
    }};
    for (const auto& [name, value] : kAliases)
    {
        if (lower == name)
        {
            return value;
        }
    }
    return -1;
}

int MatchAspectAlias(std::string_view lower) noexcept
{
    if (lower == "native")
    {
        return 0;
    }
    if (lower == "stretch")
    {
        return 2;
    }
    if (lower == "original" || lower == "console")
    {
        return 4;
    }
    return -1;
}

int MatchLookPresetAlias(std::string_view lower) noexcept
{
    if (lower == "faithful")
    {
        return static_cast<int>(LookPreset::Vanilla);
    }
    if (lower == "recommended")
    {
        return static_cast<int>(LookPreset::Enhanced);
    }
    if (lower == "vanilla_plus" || lower == "performance")
    {
        return lower == "vanilla_plus" ? static_cast<int>(LookPreset::Enhanced)
                                       : static_cast<int>(LookPreset::Vanilla);
    }
    if (lower == "crisp" || lower == "hd_light" || lower == "glow_hd")
    {
        return static_cast<int>(LookPreset::ModernHd);
    }
    if (lower == "crt")
    {
        return static_cast<int>(LookPreset::Vanilla);
    }
    return -1;
}

int MatchRngAlias(std::string_view lower) noexcept
{
    if (lower == "permuted" || lower == "xoshiro" || lower == "lively" || lower == "chaotic" ||
        lower == "pcg" || lower == "pcg_mix" || lower == "pcg mix" || lower == "xoshiro_mix" ||
        lower == "xoshiro mix")
    {
        return static_cast<int>(machine::RngMode::Modern);
    }
    return -1;
}

int MatchChoiceAlias(std::string_view id, std::string_view lower)
{
    if (id == "video.look_preset")
    {
        return MatchLookPresetAlias(lower);
    }
    if (id == "cheats.rng_mode")
    {
        return MatchRngAlias(lower);
    }
    if (id == "video.aspect")
    {
        return MatchAspectAlias(lower);
    }
    if (id == "video.scene_preset")
    {
        return MatchScenePresetAlias(lower);
    }
    if (id == "video.motion_interpolation")
    {
        const auto flag = ParseBoolText(lower);
        if (!flag)
        {
            return -1;
        }
        return *flag ? 1 : 0;
    }
    return -1;
}

int MatchChoiceString(std::string_view lower, const SettingSpec& spec)
{
    if (const int alias = MatchChoiceAlias(spec.id, lower); alias >= 0)
    {
        return alias;
    }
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
    if (spec.id == "cheats.rng_mode" && raw == 2)
    {
        return static_cast<int>(machine::RngMode::Modern);
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value == raw)
        {
            return opt.value;
        }
    }
    return -1;
}

int ParseChoiceFromSpec(toml::node_view<const toml::node> node, const SettingSpec& spec)
{
    if (const auto text = node.value<std::string>())
    {
        return MatchChoiceString(core::LowerAscii(core::TrimAscii(*text)), spec);
    }
    if (const auto raw = node.value<std::int64_t>())
    {
        return MatchChoiceInt(*raw, spec);
    }
    if (spec.id == "video.motion_interpolation")
    {
        if (const auto flag = node.value<bool>())
        {
            return *flag ? 1 : 0;
        }
    }
    return -1;
}

int NormalizedIntValue(std::int64_t raw, const SettingSpec& spec)
{
    if (spec.normalize_int != nullptr)
    {
        return spec.normalize_int(raw);
    }
    return static_cast<int>(core::Clamp<std::int64_t>(raw, spec.int_min, spec.int_max));
}

void ReadStringOrPathFromToml(toml::node_view<const toml::node> node, const SettingSpec& spec,
                              Settings& out)
{
    if (spec.set_string != nullptr)
    {
        if (const auto text = node.value<std::string>())
        {
            spec.set_string(out, *text);
        }
    }
}

std::vector<std::string> SplitStringList(std::string_view text)
{
    std::vector<std::string> out;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        while (pos < text.size() &&
               (std::isspace(static_cast<unsigned char>(text[pos])) != 0 || text[pos] == ','))
        {
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])) == 0 &&
               text[pos] != ',')
        {
            ++pos;
        }
        if (pos > start)
        {
            out.emplace_back(text.substr(start, pos - start));
        }
    }
    return out;
}

void ReadStringListFromToml(toml::node_view<const toml::node> node, const SettingSpec& spec,
                            Settings& out)
{
    if (spec.set_string_list == nullptr)
    {
        return;
    }
    if (const auto* array = node.as_array())
    {
        std::vector<std::string> items;
        for (const toml::node& item : *array)
        {
            if (const auto value = item.value<std::string>())
            {
                items.push_back(*value);
            }
        }
        spec.set_string_list(out, std::move(items));
        return;
    }
    if (const auto text = node.value<std::string>())
    {
        // Accept the old comma/space-separated spelling as a migration path.
        spec.set_string_list(out, SplitStringList(*text));
    }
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

toml::node_view<const toml::node> FindSettingNode(const toml::table& table, const SettingSpec& spec)
{
    if (auto node = FindPathNode(table, SettingConfigSection(spec), SettingConfigKey(spec)))
    {
        return node;
    }
    if (auto node = table[spec.section][spec.key])
    {
        return node;
    }
    return spec.alias_section.empty() ? toml::node_view<const toml::node>{}
                                      : table[spec.alias_section][spec.alias_key];
}

float ReadClampedFloatFromToml(const toml::node_view<const toml::node>& node,
                               const SettingSpec& spec)
{
    const double raw_d = node.value_or(static_cast<double>(spec.default_float));
    if (!std::isfinite(raw_d))
    {
        return spec.default_float;
    }
    const auto raw = static_cast<float>(raw_d);
    return std::isfinite(raw) ? core::Clamp(raw, spec.float_min, spec.float_max)
                              : spec.default_float;
}

void ReadSettingFromToml(const toml::table& table, const SettingSpec& spec, Settings& out)
{
    const auto node = FindSettingNode(table, spec);
    if (!node)
    {
        return;
    }
    switch (spec.type)
    {
    case SettingType::Bool:
        if (spec.set_bool != nullptr)
        {
            if (const auto value = node.value<bool>())
            {
                spec.set_bool(out, *value);
            }
            else
            {
                core::Log::Warn("settings", "ignoring invalid value for \"{}\"", spec.id);
            }
        }
        break;
    case SettingType::Choice:
        if (spec.set_int != nullptr)
        {
            const int value = ParseChoiceFromSpec(node, spec);
            if (value >= 0)
            {
                spec.set_int(out, value);
            }
            else
            {
                core::Log::Warn("settings", "ignoring invalid choice for \"{}\"", spec.id);
            }
        }
        break;
    case SettingType::IntRange:
        if (spec.set_int != nullptr)
        {
            if (const auto raw = node.value<std::int64_t>())
            {
                spec.set_int(out, NormalizedIntValue(*raw, spec));
            }
            else
            {
                core::Log::Warn("settings", "ignoring invalid integer for \"{}\"", spec.id);
            }
        }
        break;
    case SettingType::FloatRange:
        if (spec.set_float != nullptr)
        {
            spec.set_float(out, ReadClampedFloatFromToml(node, spec));
        }
        break;
    case SettingType::String:
    case SettingType::Path:
        ReadStringOrPathFromToml(node, spec, out);
        break;
    case SettingType::StringList:
        ReadStringListFromToml(node, spec, out);
        break;
    }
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

void ErasePath(toml::table& table, std::string_view dotted_section, std::string_view key)
{
    std::vector<toml::table*> chain{&table};
    toml::table* current = &table;
    std::size_t pos = 0U;
    while (pos <= dotted_section.size())
    {
        const std::size_t dot = dotted_section.find('.', pos);
        const std::string_view part = dotted_section.substr(
            pos, dot == std::string_view::npos ? std::string_view::npos : dot - pos);
        auto* child = (*current)[part].as_table();
        if (child == nullptr)
        {
            return;
        }
        current = child;
        chain.push_back(current);
        if (dot == std::string_view::npos)
        {
            break;
        }
        pos = dot + 1U;
    }
    current->erase(key);
    for (std::size_t i = chain.size(); i-- > 1U;)
    {
        toml::table* child = chain[i];
        toml::table* parent = chain[i - 1U];
        if (!child->empty())
        {
            break;
        }
        for (auto&& [name, node] : *parent)
        {
            if (node.as_table() == child)
            {
                parent->erase(name);
                break;
            }
        }
    }
}

void WriteChoiceToToml(toml::table& section, const SettingSpec& spec, const Settings& settings)
{
    int value = spec.get_int(settings);
    if (spec.normalize_int != nullptr)
    {
        value = spec.normalize_int(value);
    }
    if (spec.config_as_int)
    {
        section.insert_or_assign(SettingConfigKey(spec), static_cast<std::int64_t>(value));
    }
    else
    {
        section.insert_or_assign(SettingConfigKey(spec), ChoiceConfigName(spec, value));
    }
}

bool PathOverlaps(std::string_view a_section, std::string_view a_key, std::string_view b_section,
                  std::string_view b_key)
{
    std::string a(a_section);
    a.push_back('.');
    a.append(a_key);
    std::string b(b_section);
    b.push_back('.');
    b.append(b_key);
    if (a == b)
    {
        return true;
    }
    return (a.size() < b.size() && b.starts_with(a) && b[a.size()] == '.') ||
           (b.size() < a.size() && a.starts_with(b) && a[b.size()] == '.');
}

void EraseLegacyAlias(toml::table& table, const SettingSpec& spec)
{
    const std::string_view canonical_section = SettingConfigSection(spec);
    const std::string_view canonical_key = SettingConfigKey(spec);
    if (!PathOverlaps(spec.section, spec.key, canonical_section, canonical_key))
    {
        ErasePath(table, spec.section, spec.key);
    }
    if (!spec.alias_section.empty() &&
        !PathOverlaps(spec.alias_section, spec.alias_key, canonical_section, canonical_key))
    {
        ErasePath(table, spec.alias_section, spec.alias_key);
    }
}

void WriteScalarSettingToToml(toml::table& section, const SettingSpec& spec,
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
            WriteChoiceToToml(section, spec, settings);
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
                core::Clamp(spec.get_float(settings), spec.float_min, spec.float_max);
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

void WriteSettingToToml(toml::table& table, const SettingSpec& spec, const Settings& settings)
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
    }
    else
    {
        WriteScalarSettingToToml(section, spec, settings);
    }
    EraseLegacyAlias(table, spec);
}

template <typename Fn> bool UpdateSettingsFile(const std::filesystem::path& file, Fn&& mutate)
{
    if (file.empty())
    {
        return false;
    }
    toml::table table;
    std::error_code ec;
    if (std::filesystem::exists(file, ec))
    {
        toml::parse_result parsed = toml::parse_file(file.string());
        if (!parsed)
        {
            core::Log::Warn(
                "settings",
                "\"{}\" is malformed; leaving it untouched, so this change is not saved",
                file.string());
            return false;
        }
        table = std::move(parsed).table();
    }
    std::forward<Fn>(mutate)(table);
    std::ostringstream out;
    out << table << '\n';
    const std::string text = out.str();
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    std::string error;
    if (!core::WriteFileAtomic(file, bytes, &error))
    {
        core::Log::Warn("settings", "cannot write \"{}\": {}; the setting is not saved",
                        file.string(), error);
        return false;
    }
    return true;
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
    return SetAssignmentError(error_out,
                              std::format(R"(invalid choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignChoiceValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    std::int64_t num = 0;
    const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), num);
    if (ec == std::errc{} && ptr == trimmed.data() + trimmed.size())
    {
        return AssignChoiceIntValue(spec, num, trimmed, settings, error_out);
    }
    const std::string lower = core::LowerAscii(trimmed);
    if (const int alias = MatchChoiceAlias(spec.id, lower); alias >= 0)
    {
        spec.set_int(settings, alias);
        return true;
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (core::LowerAscii(opt.config_name) == lower || core::LowerAscii(opt.label) == lower)
        {
            spec.set_int(settings, opt.value);
            return true;
        }
    }
    return SetAssignmentError(error_out,
                              std::format(R"(unknown choice "{}" for "{}")", trimmed, spec.id));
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
        std::int64_t num = 0;
        const auto [ptr, ec] =
            std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), num);
        if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size())
        {
            return SetAssignmentError(
                error_out,
                std::format(R"(expected integer for "{}" (got "{}"))", spec.id, trimmed));
        }
        spec.set_int(settings, NormalizedIntValue(num, spec));
        return true;
    }
    const std::string copy(trimmed);
    char* end = nullptr;
    errno = 0;
    const float val = std::strtof(copy.c_str(), &end);
    if (copy.empty() || errno != 0 || end != copy.c_str() + copy.size() || !std::isfinite(val) ||
        spec.set_float == nullptr)
    {
        return SetAssignmentError(
            error_out, std::format(R"(expected number for "{}" (got "{}"))", spec.id, trimmed));
    }
    spec.set_float(settings, core::Clamp(val, spec.float_min, spec.float_max));
    return true;
}

bool SameSettingValue(const SettingSpec& spec, const Settings& lhs, const Settings& rhs)
{
    toml::table lhs_table;
    toml::table rhs_table;
    WriteSettingToToml(lhs_table, spec, lhs);
    WriteSettingToToml(rhs_table, spec, rhs);
    return lhs_table == rhs_table;
}

bool KeepsLaunchOverride(const SettingSpec& spec, const Settings& settings,
                         const LaunchOverrides* overrides)
{
    return overrides != nullptr && !SameSettingValue(spec, overrides->file, overrides->launch) &&
           SameSettingValue(spec, settings, overrides->launch);
}

void MigrateLegacyPostFilter(const toml::table& table, Settings& out)
{
    if (FindPathNode(table, "display.filters", "post_aa") ||
        FindPathNode(table, "display.filters", "display_effect") || table["video"]["post_aa"] ||
        table["video"]["display_effect"] || !table["video"]["post_filter"])
    {
        return;
    }
    const auto video = table["video"];

    struct LegacyPost
    {
        std::string_view name;
        int aa;
        int effect;
    };

    constexpr std::array<LegacyPost, 10> kLegacy = {{
        {"none", 0, 0},
        {"fxaa", 1, 0},
        {"crt", 0, 1},
        {"fxaa_crt", 1, 1},
        {"smaa", 2, 0},
        {"crt_heavy", 0, 2},
        {"ntsc", 0, 3},
        {"lcd", 0, 4},
        {"smaa_crt", 2, 1},
        {"smaa_crt_heavy", 2, 2},
    }};
    if (const auto s = video["post_filter"].value<std::string_view>(); s.has_value())
    {
        const std::string lower = core::LowerAscii(*s);
        for (const LegacyPost& entry : kLegacy)
        {
            if (entry.name == lower)
            {
                out.post_aa_mode = entry.aa;
                out.display_effect = entry.effect;
                return;
            }
        }
        return;
    }
    if (const auto v = video["post_filter"].value<std::int64_t>();
        v.has_value() && *v >= 0 && static_cast<std::size_t>(*v) < kLegacy.size())
    {
        const LegacyPost& entry = kLegacy[static_cast<std::size_t>(*v)];
        out.post_aa_mode = entry.aa;
        out.display_effect = entry.effect;
    }
}

void ReadGlowColors(const toml::table& table, Settings& out)
{
    auto colors = FindPathNode(table, "display.atmosphere", "glow_colors").as_array();
    if (colors == nullptr)
    {
        colors = table["glow"]["colors"].as_array();
    }
    if (colors == nullptr || colors->size() > out.glow_colors.size())
    {
        return;
    }
    constexpr int kMaxRgb24 = 0xFFFFFF;
    auto palette = out.glow_colors;
    for (std::size_t i = 0; i < colors->size(); ++i)
    {
        const auto* color = (*colors)[i].as_integer();
        if (color == nullptr || color->get() < 0 || color->get() > kMaxRgb24)
        {
            return;
        }
        palette[i] = static_cast<int>(color->get());
    }
    out.glow_colors = palette;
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
    ErasePath(table, "glow", "colors");
}

void ReadSortOrders(const toml::table& table, Settings& out)
{
    auto orders = FindPathNode(table, "gameplay.qol", "sort_orders").as_array();
    if (orders == nullptr)
    {
        orders = table["qol"]["sort_orders"].as_array();
    }
    if (orders == nullptr)
    {
        return;
    }
    const std::size_t limit = std::min(orders->size(), out.sort_orders.size());
    for (std::size_t i = 0U; i < limit; ++i)
    {
        const auto* entry = (*orders)[i].as_integer();
        if (entry == nullptr)
        {
            continue;
        }
        const std::int64_t raw = entry->get();
        if (raw >= machine::kSortOrderNone && raw <= machine::kMaxSortOrder)
        {
            out.sort_orders[i] = static_cast<int>(raw);
        }
    }
}

void WriteSortOrdersToTable(toml::table& table, std::span<const int> orders)
{
    std::size_t active_len = 0U;
    const std::size_t limit = std::min(orders.size(), machine::kMaxSortLists);
    for (std::size_t i = 0U; i < limit; ++i)
    {
        if (orders[i] >= 0 && orders[i] <= machine::kMaxSortOrder)
        {
            active_len = i + 1U;
        }
    }
    toml::table& qol = SubTablePath(table, "gameplay.qol");
    ErasePath(table, "qol", "sort_orders");
    if (active_len == 0U)
    {
        qol.erase("sort_orders");
        return;
    }
    toml::array encoded;
    for (std::size_t i = 0U; i < active_len; ++i)
    {
        const int value =
            (orders[i] >= machine::kSortOrderNone && orders[i] <= machine::kMaxSortOrder)
                ? orders[i]
                : machine::kSortOrderNone;
        encoded.push_back(static_cast<std::int64_t>(value));
    }
    qol.insert_or_assign("sort_orders", std::move(encoded));
}

void MigrateLegacyCheats(const toml::table& table, Settings& out) noexcept
{
    constexpr int kFullHealRecovery = 3;
    constexpr int kDefaultMigratedBenchExp = 50;
    if (table["cheats"]["second_wind"].value_or(false))
    {
        out.cheats.post_battle_recovery =
            std::max(out.cheats.post_battle_recovery, kFullHealRecovery);
    }
    if (table["cheats"]["shared_training"].value_or(false) && out.cheats.bench_exp_percent == 0)
    {
        out.cheats.bench_exp_percent = kDefaultMigratedBenchExp;
    }
    out.cheats.second_wind = false;
    out.cheats.shared_training = false;
}

Settings DecodeSettings(toml::parse_result parsed, const std::filesystem::path& file)
{
    if (!parsed)
    {
        const std::string reason(parsed.error().description());
        core::Log::Warn("settings", "cannot read \"{}\": {}; using the defaults", file.string(),
                        reason);
        return {};
    }
    const toml::table& table = parsed.table();
    Settings out;
    for (const SettingSpec& spec : SettingsTable())
    {
        ReadSettingFromToml(table, spec, out);
    }
    MigrateLegacyPostFilter(table, out);
    MigrateLegacyCheats(table, out);
    ReadGlowColors(table, out);
    ReadSortOrders(table, out);
    if (!FindPathNode(table, "display.hud", "metrics_hud") && !table["video"]["metrics_hud_mode"] &&
        out.show_fps)
    {
        out.metrics_hud_mode = 1;
    }
    out.show_fps = (out.metrics_hud_mode > 0);
    return out;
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
    if (parsed)
    {
        // A profile may change presentation and gameplay, never host file locations.
        parsed.table().erase("disc");
        parsed.table().erase("saves");
    }
    return DecodeSettings(std::move(parsed), options.config);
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
                   ErasePath(table, "window", "width");
                   ErasePath(table, "window", "height");
               });
}

bool SaveSortOrders(const std::filesystem::path& file, std::span<const int> orders)
{
    return !file.empty() && UpdateSettingsFile(file, [&](toml::table& table)
                                               { WriteSortOrdersToTable(table, orders); });
}

int MatchSettingChoiceToken(const SettingSpec& spec, std::string_view text)
{
    return MatchChoiceString(core::LowerAscii(core::TrimAscii(text)), spec);
}

int MatchSettingChoiceIntValue(const SettingSpec& spec, std::int64_t raw)
{
    return MatchChoiceInt(raw, spec);
}

bool SaveSettings(const std::filesystem::path& file, const Settings& settings,
                  const LaunchOverrides* overrides)
{
    Settings normalized = settings;
    constexpr int kMaxHudMode = 2;
    const int hud_mode = (normalized.metrics_hud_mode == 0 && normalized.show_fps)
                             ? 1
                             : core::Clamp(normalized.metrics_hud_mode, 0, kMaxHudMode);
    normalized.metrics_hud_mode = hud_mode;
    normalized.show_fps = (hud_mode > 0);
    return UpdateSettingsFile(
        file,
        [&](toml::table& table)
        {
            table.insert_or_assign("schema_version",
                                   static_cast<std::int64_t>(kSettingsSchemaVersion));
            ErasePath(table, "gameplay", "fast_story");
            ErasePath(table, "qol", "fast_story");
            ErasePath(table, "video", "filter");
            ErasePath(table, "video", "texture_scale_algo");
            ErasePath(table, "video", "post_filter");
            ErasePath(table, "cheats", "second_wind");
            ErasePath(table, "cheats", "shared_training");
            for (const SettingSpec& spec : SettingsTable())
            {
                if (spec.id == "video.look_preset")
                {
                    ErasePath(table, SettingConfigSection(spec), SettingConfigKey(spec));
                    EraseLegacyAlias(table, spec);
                    if (DetectLookPreset(normalized) != static_cast<int>(LookPreset::Custom))
                    {
                        WriteSettingToToml(table, spec, normalized);
                    }
                    continue;
                }
                if (spec.save_in_bulk && !KeepsLaunchOverride(spec, normalized, overrides))
                {
                    WriteSettingToToml(table, spec, normalized);
                }
            }
            // Mod-profile glow palettes are owned by the pack profile; keep
            // the user's saved palette on disk while overrides are active.
            if (overrides == nullptr)
            {
                const Settings default_glow{};
                if (normalized.glow_colors == default_glow.glow_colors)
                {
                    ErasePath(table, "display.atmosphere", "glow_colors");
                    ErasePath(table, "glow", "colors");
                }
                else
                {
                    WriteGlowColorsToTable(table, normalized.glow_colors);
                }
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
    const std::string_view key = core::TrimAscii(assignment.substr(0U, eq));
    const std::string_view raw_val = assignment.substr(eq + 1U);
    const std::string_view trimmed = core::TrimAscii(raw_val);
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
        spec->set_string(settings, std::string(raw_val));
        return true;
    }
    if (spec->type == SettingType::StringList && spec->set_string_list != nullptr)
    {
        spec->set_string_list(settings, SplitStringList(raw_val));
        return true;
    }
    return AssignScalarValue(*spec, trimmed, settings, error_out);
}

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
    settings.show_fps = (settings.metrics_hud_mode > 0);
    return ok;
}

}
