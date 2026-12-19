#include "features/mods/mod_profile.h"

#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr std::size_t kMaxProfileBytes = 1024UZ * 1024;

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

bool ValidInteger(const SettingSpec& spec, std::int64_t value)
{
    return value >= spec.int_min && value <= spec.int_max;
}

bool AssignValue(const SettingSpec& spec, const toml::node& node, Settings& settings)
{
    if (spec.type == SettingType::Bool)
    {
        const auto* value = node.as_boolean();
        if (value == nullptr)
        {
            return false;
        }
        spec.set_bool(settings, value->get());
        return true;
    }
    if (spec.type == SettingType::IntRange)
    {
        const auto* integer = node.as_integer();
        if (integer == nullptr || !ValidInteger(spec, integer->get()))
        {
            return false;
        }
        spec.set_int(settings, static_cast<int>(integer->get()));
        return true;
    }
    if (spec.type != SettingType::Choice)
    {
        return false;
    }
    if (const auto* text = node.as_string())
    {
        const int value = MatchSettingChoiceToken(spec, text->get());
        if (value < 0)
        {
            return false;
        }
        spec.set_int(settings, value);
        return true;
    }
    const auto* integer = node.as_integer();
    if (integer == nullptr || spec.id == "audio.character")
    {
        return false;
    }
    const int value = MatchSettingChoiceIntValue(spec, integer->get());
    if (value < 0)
    {
        return false;
    }
    spec.set_int(settings, value);
    return true;
}

struct Leaf
{
    std::string section;
    std::string key;
    const toml::node* node = nullptr;
};

bool CollectLeaves(const toml::table& table, std::vector<std::string>& prefix,
                   std::vector<Leaf>& leaves, std::size_t depth)
{
    if (table.empty() || depth > 2U)
    {
        return false;
    }
    bool hasLeaf = false;
    for (const auto& [key, node] : table)
    {
        if (const auto* child = node.as_table())
        {
            if (depth >= 2U)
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
        hasLeaf = true;
        std::string section;
        for (const auto& part : prefix)
        {
            if (!section.empty())
            {
                section.push_back('.');
            }
            section += part;
        }
        leaves.push_back({section, std::string(key.str()), &node});
    }
    return hasLeaf || !leaves.empty();
}

bool ApplyGlowArray(const toml::node& node, Settings& settings)
{
    const auto* colors = node.as_array();
    auto palette = Settings{}.glow_colors;
    if (colors == nullptr || colors->size() > palette.size())
    {
        return false;
    }

    constexpr int kMaxRgb24 = 0xFFFFFF;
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

std::string LeafKey(std::string_view section, std::string_view key)
{
    std::string out;
    out.reserve(section.size() + key.size() + 1U);
    out.append(section);
    out.push_back('\0');
    out.append(key);
    return out;
}

bool ApplyProfile(const toml::table& profile, Settings& settings)
{
    std::vector<Leaf> leaves;
    std::vector<std::string> prefix;
    bool hasSection = false;
    for (const auto& [key, node] : profile)
    {
        if (!prefix.empty())
        {
            return false;
        }
        if (key == "schema_version")
        {
            const auto* version = node.as_integer();
            if (version == nullptr || (version->get() != kLegacySettingsSchemaVersion &&
                                       version->get() != kSettingsSchemaVersion))
            {
                return false;
            }
            continue;
        }
        const auto* section = node.as_table();
        if (section == nullptr || section->empty())
        {
            return false;
        }
        hasSection = true;
        const std::size_t before = leaves.size();
        prefix.emplace_back(key.str());
        const bool ok = CollectLeaves(*section, prefix, leaves, 1U);
        prefix.pop_back();
        if (!ok || leaves.size() == before)
        {
            return false;
        }
    }
    if (!hasSection)
    {
        return false;
    }

    std::map<std::string, const SettingSpec*, std::less<>> canonical;
    std::map<std::string, const SettingSpec*, std::less<>> legacy;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!IsProfileScalar(spec))
        {
            continue;
        }
        canonical.try_emplace(LeafKey(SettingConfigSection(spec), SettingConfigKey(spec)), &spec);
        if (spec.section == "video" || spec.section == "audio" || spec.section == "gameplay" ||
            spec.section == "cheats" || spec.section == "controls")
        {
            legacy.try_emplace(LeafKey(spec.section, spec.key), &spec);
        }
        if (!spec.alias_section.empty() && !spec.alias_key.empty())
        {
            legacy.try_emplace(LeafKey(spec.alias_section, spec.alias_key), &spec);
        }
    }

    std::map<const SettingSpec*, const toml::node*> selected;
    const toml::node* glow = nullptr;
    for (const Leaf& leaf : leaves)
    {
        const std::string key = LeafKey(leaf.section, leaf.key);
        const bool legacyRemoved = leaf.section == "video" &&
                                   (leaf.key == "texture_scale_algo" || leaf.key == "filter") &&
                                   leaf.node->is_string();
        if (legacyRemoved)
        {
            continue;
        }
        const bool glowLeaf = (leaf.section == "glow" && leaf.key == "colors") ||
                              (leaf.section == "display.atmosphere" && leaf.key == "glow_colors");
        if (glowLeaf)
        {
            if (glow != nullptr)
            {
                return false;
            }
            glow = leaf.node;
            continue;
        }
        const SettingSpec* spec = nullptr;
        if (const auto canonical_it = canonical.find(key); canonical_it != canonical.end())
        {
            spec = canonical_it->second;
        }
        else if (const auto legacy_it = legacy.find(key); legacy_it != legacy.end())
        {
            spec = legacy_it->second;
        }
        if (spec == nullptr || !selected.try_emplace(spec, leaf.node).second)
        {
            return false;
        }
    }
    if (selected.empty() && glow == nullptr)
    {
        return false;
    }

    bool touchedHudMode = false;
    bool touchedShowFps = false;
    for (const SettingSpec& spec : SettingsTable())
    {
        const auto it = selected.find(&spec);
        if (it == selected.end())
        {
            continue;
        }
        if (!AssignValue(spec, *it->second, settings))
        {
            return false;
        }
        touchedHudMode = touchedHudMode || spec.id == "video.metrics_hud_mode";
        touchedShowFps = touchedShowFps || spec.id == "video.show_fps";
    }
    if (touchedHudMode && !touchedShowFps)
    {
        settings.show_fps = settings.metrics_hud_mode > 0;
    }
    else if (touchedShowFps && !touchedHudMode)
    {
        settings.metrics_hud_mode = settings.show_fps ? 1 : 0;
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
    bool hud_changed = false;
    for (const auto& change : m_changes)
    {
        if (ReadValue(*change.spec, settings) == change.applied)
        {
            WriteValue(*change.spec, settings, change.previous);
        }
        hud_changed = hud_changed || change.spec->key == "metrics_hud_mode";
        WriteValue(*change.spec, overrides.file, change.file);
        WriteValue(*change.spec, overrides.launch, change.launch);
    }
    if (hud_changed)
    {
        settings.show_fps = settings.metrics_hud_mode > 0;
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
            changes.push_back({&spec, before, ReadValue(spec, staged.file),
                               ReadValue(spec, staged.launch), after});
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
}
