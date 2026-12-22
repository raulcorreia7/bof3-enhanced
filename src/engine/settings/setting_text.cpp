#include "engine/settings/setting_text.h"

#include "base/strings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{
namespace
{

[[nodiscard]] std::string EscapeTomlBasicString(std::string_view value)
{
    std::string out;
    out.reserve(value.size());
    for (const char ch : value)
    {
        if (ch == '\\' || ch == '"')
        {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
}

[[nodiscard]] std::string FormatStringList(const std::vector<std::string>& items)
{
    std::string out = "[";
    for (std::size_t i = 0U; i < items.size(); ++i)
    {
        if (i > 0U)
        {
            out += ", ";
        }
        out.push_back('"');
        out += EscapeTomlBasicString(items[i]);
        out.push_back('"');
    }
    out.push_back(']');
    return out;
}

[[nodiscard]] bool ContainsLowerNeedle(std::string_view haystack, std::string_view lower_needle)
{
    if (haystack.empty())
    {
        return false;
    }
    return core::LowerAscii(haystack).find(lower_needle) != std::string::npos;
}

[[nodiscard]] bool MatchesSearchQuery(const SettingSpec& spec, std::string_view lower_query)
{
    return ContainsLowerNeedle(spec.id, lower_query) ||
           ContainsLowerNeedle(spec.label, lower_query) ||
           ContainsLowerNeedle(spec.help, lower_query) ||
           ContainsLowerNeedle(spec.menu_help, lower_query) ||
           ContainsLowerNeedle(spec.search_synonyms, lower_query);
}

} // namespace

[[nodiscard]] std::string FormatNumericSetting(const SettingSpec& spec, const Settings& settings)
{
    if (spec.type == SettingType::IntRange && spec.get_int != nullptr)
    {
        return std::to_string(spec.get_int(settings));
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        return std::format("{:.2f}", spec.get_float(settings));
    }
    return {};
}

std::string FormatSettingValue(const Settings& settings, std::string_view id)
{
    const SettingSpec* spec = FindSetting(id);
    if (spec == nullptr)
    {
        return {};
    }
    if (spec->type == SettingType::Bool && spec->get_bool != nullptr)
    {
        return spec->get_bool(settings) ? "true" : "false";
    }
    if (spec->type == SettingType::Choice && spec->get_int != nullptr)
    {
        return std::string(ChoiceConfigName(*spec, spec->get_int(settings)));
    }
    if (spec->type == SettingType::IntRange || spec->type == SettingType::FloatRange)
    {
        return FormatNumericSetting(*spec, settings);
    }
    if (spec->type == SettingType::StringList && spec->get_string_list != nullptr)
    {
        return FormatStringList(spec->get_string_list(settings));
    }
    return spec->get_string != nullptr ? spec->get_string(settings) : std::string{};
}

bool ApplySettingText(Settings& settings, std::string_view id, std::string_view value,
                      std::string& error_out)
{
    error_out.clear();
    if (id.empty())
    {
        error_out = "setting id is empty";
        return false;
    }
    if (FindSetting(id) == nullptr)
    {
        error_out = std::format(R"(unknown setting "{}")", id);
        return false;
    }
    const std::string assignment = std::format("{}={}", id, value);
    return ApplySettingAssignment(settings, assignment, &error_out);
}

std::vector<std::string_view> MatchingSettingIds(std::string_view prefix)
{
    const std::string_view trimmed = core::TrimAscii(prefix);
    std::vector<std::string_view> out;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (trimmed.empty() || core::StartsWithIgnoreCaseAscii(spec.id, trimmed))
        {
            out.push_back(spec.id);
        }
    }
    std::ranges::sort(out);
    return out;
}

std::vector<std::string_view> SearchSettingIds(std::string_view query)
{
    const std::string_view trimmed = core::TrimAscii(query);
    if (trimmed.empty())
    {
        return MatchingSettingIds({});
    }
    const std::string lower_query = core::LowerAscii(trimmed);
    std::vector<std::string_view> out;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (MatchesSearchQuery(spec, lower_query))
        {
            out.push_back(spec.id);
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace engine
