#include "features/mods/mod_profile.h"

#include "runtime/settings/options.h"
#include "runtime/settings/settings_table.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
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

bool IsProfileScalar(const SettingSpec& spec)
{
    if (spec.apply_mode != ApplyMode::Immediate ||
        (spec.section != "video" && spec.id != "audio.low_pass" && spec.id != "audio.character"))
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
    if (spec.type == SettingType::IntRange)
    {
        return value >= spec.int_min && value <= spec.int_max;
    }
    return std::ranges::any_of(spec.choices, [value](const ChoiceOption& option)
                               { return value == option.value; });
}

// CLI assignments clamp some numbers and accept text in place of booleans.
// Validate TOML types and bounds before using the shared assignment path.
bool AssignValue(const SettingSpec& spec, const toml::node& node, Settings& settings)
{
    if (spec.type == SettingType::Bool)
    {
        return node.is_boolean() &&
               ApplySettingAssignment(settings,
                                      std::format("{}={}", spec.id, node.as_boolean()->get()));
    }
    if (const auto* integer = node.as_integer())
    {
        if (spec.id == "audio.character")
        {
            return false;
        }
        const auto value = integer->get();
        return ValidInteger(spec, value) &&
               ApplySettingAssignment(settings, std::format("{}={}", spec.id, value));
    }
    if (spec.type != SettingType::Choice || !node.is_string())
    {
        return false;
    }
    const auto& name = node.as_string()->get();
    const auto choice = std::ranges::find(spec.choices, name, &ChoiceOption::config_name);
    return choice != spec.choices.end() &&
           ApplySettingAssignment(settings, std::format("{}={}", spec.id, name));
}

void SyncVideoHud(const toml::table& video, Settings& settings)
{
    if (video.contains("metrics_hud_mode"))
    {
        settings.show_fps = settings.metrics_hud_mode > 0;
    }
    else if (video.contains("show_fps"))
    {
        settings.metrics_hud_mode = settings.show_fps ? 1 : 0;
    }
}

bool ApplyScalars(std::string_view name, const toml::table& section, Settings& settings)
{
    // Match the native settings order so explicit controls override a look preset.
    std::size_t matched = 0;
    for (const auto& spec : SettingsTable())
    {
        if (spec.section != name || !IsProfileScalar(spec))
        {
            continue;
        }
        const auto* node = section.get(spec.key);
        if (!node)
        {
            continue;
        }
        if (!AssignValue(spec, *node, settings))
        {
            return false;
        }
        ++matched;
    }
    if (name == "video")
    {
        SyncVideoHud(section, settings);
    }
    return matched == section.size() && matched != 0;
}

#if BOF3_FEATURE_VIDEO_FILTERS
bool ApplyGlow(const toml::table& glow, Settings& settings)
{
    const auto* colors = glow["colors"].as_array();
    auto palette = Settings{}.glow_colors;
    if (glow.size() != 1 || colors == nullptr || colors->size() > palette.size())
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
#endif

bool ApplyProfile(const toml::table& profile, Settings& settings)
{
    for (const auto& [key, node] : profile)
    {
        const auto* section = node.as_table();
        if (section == nullptr)
        {
            return false;
        }
        if ((key == "video" || key == "audio") && ApplyScalars(key.str(), *section, settings))
        {
            continue;
        }
#if BOF3_FEATURE_VIDEO_FILTERS
        if (key == "glow" && ApplyGlow(*section, settings))
        {
            continue;
        }
#endif
        return false;
    }
    return !profile.empty();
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
        // SaveSettings preserves the user's [glow] section as written.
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
