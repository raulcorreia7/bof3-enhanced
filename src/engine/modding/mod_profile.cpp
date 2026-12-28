#include "engine/modding/mod_profile.h"

#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace modding
{
using namespace runtime;

namespace
{
constexpr std::size_t kMaxProfileBytes = 1024UZ * 1024;
constexpr std::size_t kMaxProfileSectionDepth = 2U;

bool ProfileAllowed(const SettingSpec& spec)
{
    if (spec.apply_mode != ApplyMode::Immediate)
    {
        return false;
    }
    const std::string_view canonical = SettingConfigSection(spec);
    return canonical.starts_with("display.") || canonical == "display" ||
           canonical.starts_with("audio.") ||
           (canonical.starts_with("gameplay.") && canonical != "gameplay.recovery") ||
           canonical.starts_with("cheats.") || canonical.starts_with("controls.");
}

bool IsProfileScalar(const SettingSpec& spec)
{
    if (!ProfileAllowed(spec))
    {
        return false;
    }
    if (spec.type == SettingType::Bool)
    {
        return spec.get_bool != nullptr && spec.set_bool != nullptr;
    }
    return (spec.type == SettingType::Choice || spec.type == SettingType::IntRange) &&
           spec.get_int != nullptr && spec.set_int != nullptr;
}

int ReadValue(const SettingSpec& spec, const Settings& settings)
{
    return spec.type == SettingType::Bool ? static_cast<int>(spec.get_bool(settings))
                                          : spec.get_int(settings);
}

void WriteValue(const SettingSpec& spec, Settings& settings, int value)
{
    if (spec.type == SettingType::Bool)
    {
        spec.set_bool(settings, value != 0);
    }
    else
    {
        spec.set_int(settings, value);
    }
}

bool AssignBoolValue(const SettingSpec& spec, const toml::node& node, Settings& settings)
{
    const auto* value = node.as_boolean();
    if (value == nullptr)
    {
        return false;
    }
    spec.set_bool(settings, value->get());
    return true;
}

bool AssignIntRangeValue(const SettingSpec& spec, const toml::node& node, Settings& settings)
{
    const auto* integer = node.as_integer();
    if (integer == nullptr || integer->get() < SettingHardIntMin(spec) ||
        integer->get() > SettingHardIntMax(spec))
    {
        return false;
    }
    spec.set_int(settings, static_cast<int>(integer->get()));
    return true;
}

bool AssignChoiceValue(const SettingSpec& spec, const toml::node& node, Settings& settings)
{
    int value = -1;
    if (spec.config_as_int)
    {
        const auto* integer = node.as_integer();
        if (integer == nullptr)
        {
            return false;
        }
        value = MatchSettingChoiceIntValue(spec, integer->get());
    }
    else
    {
        const auto* text = node.as_string();
        if (text == nullptr)
        {
            return false;
        }
        value = MatchSettingChoiceToken(spec, text->get());
    }
    if (value < 0)
    {
        return false;
    }
    spec.set_int(settings, value);
    return true;
}

bool AssignValue(const SettingSpec& spec, const toml::node& node, Settings& settings)
{
    switch (spec.type)
    {
    case SettingType::Bool:
        return AssignBoolValue(spec, node, settings);
    case SettingType::IntRange:
        return AssignIntRangeValue(spec, node, settings);
    case SettingType::Choice:
        return AssignChoiceValue(spec, node, settings);
    default:
        return false;
    }
}

struct Leaf
{
    std::string section;
    std::string key;
    const toml::node* node = nullptr;
};

std::string LeafKey(std::string_view section, std::string_view key)
{
    std::string out;
    out.reserve(section.size() + key.size() + 1U);
    out.append(section);
    out.push_back('\0');
    out.append(key);
    return out;
}

std::string SectionFromPrefix(const std::vector<std::string>& prefix)
{
    std::string section;
    for (const std::string& part : prefix)
    {
        if (!section.empty())
        {
            section.push_back('.');
        }
        section += part;
    }
    return section;
}

bool CollectLeaves(const toml::table& table, std::vector<std::string>& prefix,
                   std::vector<Leaf>& leaves, std::size_t depth)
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
            prefix.emplace_back(key.str());
            const bool ok = CollectLeaves(*child, prefix, leaves, depth + 1U);
            prefix.pop_back();
            if (!ok)
            {
                return false;
            }
            continue;
        }
        has_leaf = true;
        leaves.push_back({SectionFromPrefix(prefix), std::string(key.str()), &node});
    }
    return has_leaf || !leaves.empty();
}

bool ValidateProfileSchema(const toml::table& profile)
{
    const toml::node* node = profile.get("schema_version");
    const toml::node* schema = profile.get("schema");
    if (node == nullptr && schema == nullptr)
    {
        return false;
    }
    if (node != nullptr)
    {
        const auto* version = node->as_integer();
        if (version == nullptr || version->get() != kSettingsSchemaVersion)
        {
            return false;
        }
    }
    if (schema != nullptr)
    {
        const auto* version = schema->as_integer();
        if (version == nullptr || version->get() != kSettingsSchemaVersion)
        {
            return false;
        }
    }
    return true;
}

bool CollectProfileSections(const toml::table& profile, std::vector<Leaf>& leaves)
{
    bool has_section = false;
    std::vector<std::string> prefix;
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
        prefix.emplace_back(key.str());
        const bool ok = CollectLeaves(*section, prefix, leaves, 1U);
        prefix.pop_back();
        if (!ok || leaves.size() == before)
        {
            return false;
        }
    }
    return has_section;
}

bool CollectProfileLeaves(const toml::table& profile, std::vector<Leaf>& leaves)
{
    return ValidateProfileSchema(profile) && CollectProfileSections(profile, leaves);
}

bool ApplyGlowArray(const toml::node& node, Settings& settings)
{
    const auto* colors = node.as_array();
    if (colors == nullptr || colors->size() > settings.glow_colors.size())
    {
        return false;
    }
    constexpr int kMaxRgb24 = 0xFFFFFF;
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
    settings.glow_colors = palette;
    return true;
}

using CanonicalMap = std::map<std::string, const SettingSpec*, std::less<>>;
using SelectedMap = std::map<const SettingSpec*, const toml::node*>;

void BuildCanonicalMap(CanonicalMap& canonical)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!IsProfileScalar(spec))
        {
            continue;
        }
        canonical.try_emplace(LeafKey(SettingConfigSection(spec), SettingConfigKey(spec)), &spec);
    }
}

bool SelectLeaves(const std::vector<Leaf>& leaves, const CanonicalMap& canonical,
                  SelectedMap& selected, const toml::node*& glow)
{
    for (const Leaf& leaf : leaves)
    {
        if (leaf.section == "display.atmosphere" && leaf.key == "glow_colors")
        {
            if (glow != nullptr)
            {
                return false;
            }
            glow = leaf.node;
            continue;
        }
        const auto it = canonical.find(LeafKey(leaf.section, leaf.key));
        if (it == canonical.end() || !selected.try_emplace(it->second, leaf.node).second)
        {
            return false;
        }
    }
    return !selected.empty() || glow != nullptr;
}

bool ApplySelected(const SelectedMap& selected, Settings& settings)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        const auto it = selected.find(&spec);
        if (it != selected.end() && !AssignValue(spec, *it->second, settings))
        {
            return false;
        }
    }
    return true;
}

bool ApplyProfile(const toml::table& profile, Settings& settings)
{
    std::vector<Leaf> leaves;
    if (!CollectProfileLeaves(profile, leaves))
    {
        return false;
    }
    CanonicalMap canonical;
    BuildCanonicalMap(canonical);
    SelectedMap selected;
    const toml::node* glow = nullptr;
    if (!SelectLeaves(leaves, canonical, selected, glow) || !ApplySelected(selected, settings))
    {
        return false;
    }
    return glow == nullptr || ApplyGlowArray(*glow, settings);
}
}

void ModProfile::Restore(Settings& settings, LaunchOverrides& overrides) const
{
    if (m_glow_change && settings.glow_colors == m_glow_change->applied)
    {
        settings.glow_colors = m_glow_change->previous;
    }
    for (const auto& change : m_changes)
    {
        if (ReadValue(*change.spec, settings) == change.applied)
        {
            WriteValue(*change.spec, settings, change.previous);
        }
        WriteValue(*change.spec, overrides.file, change.file);
        WriteValue(*change.spec, overrides.launch, change.launch);
    }
}

std::vector<ModProfile::Change>
ModProfile::TrackChanges(const Settings& base, const Settings& candidate, LaunchOverrides& staged)
{
    // Track concrete fields, including those changed indirectly by a look preset.
    std::vector<Change> changes;
    for (const auto& spec : SettingsTable())
    {
        if (!IsProfileScalar(spec) || !spec.save_in_bulk)
        {
            continue;
        }
        const int before = ReadValue(spec, base);
        const int after = ReadValue(spec, candidate);
        if (before != after)
        {
            changes.push_back({
                &spec,
                before,
                ReadValue(spec, staged.file),
                ReadValue(spec, staged.launch),
                after,
            });
            // SaveSettings skips a launch override only when it differs from its
            // baseline. The user may already have saved edits since startup.
            if (changes.back().file == after)
            {
                WriteValue(spec, staged.file, before);
            }
            WriteValue(spec, staged.launch, after);
        }
    }
    return changes;
}

bool ModProfile::Enable(std::string_view text, Settings& settings, LaunchOverrides& overrides)
{
    if (text.empty() || text.size() > kMaxProfileBytes || text.contains('\0'))
    {
        return false;
    }
    auto parsed = toml::parse(text);
    if (!parsed)
    {
        return false;
    }
    Settings base = settings;
    LaunchOverrides staged = overrides;
    Restore(base, staged);
    Settings candidate = base;
    if (!ApplyProfile(parsed.table(), candidate))
    {
        return false;
    }
    auto changes = TrackChanges(base, candidate, staged);
    m_glow_change.reset();
    if (candidate.glow_colors != base.glow_colors)
    {
        // SaveSettings preserves the user's profile-owned glow colors as written.
        m_glow_change = GlowChange{base.glow_colors, candidate.glow_colors};
    }
    settings = std::move(candidate);
    overrides = std::move(staged);
    m_changes = std::move(changes);
    m_enabled = true;
    return true;
}

void ModProfile::Disable(Settings& settings, LaunchOverrides& overrides)
{
    Restore(settings, overrides);
    m_changes.clear();
    m_glow_change.reset();
    m_enabled = false;
}
} // namespace modding
