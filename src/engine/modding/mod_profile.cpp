#include "engine/modding/mod_profile.h"

#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

#include <string_view>
#include <utility>
#include <vector>

namespace modding
{
using namespace runtime;

namespace
{

bool ProfileAllowed(const SettingSpec& spec) noexcept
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

bool IsProfileScalar(const SettingSpec& spec) noexcept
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

} // namespace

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
    Settings base = settings;
    LaunchOverrides staged = overrides;
    Restore(base, staged);
    Settings candidate = base;
    if (!ApplyProfileToml(text, candidate, &IsProfileScalar, true))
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
