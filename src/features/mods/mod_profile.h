#pragma once

#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace runtime
{
struct LaunchOverrides;
struct Settings;
struct SettingSpec;

// A temporary layer above the user's settings and command-line overrides.
class ModProfile
{
public:
    [[nodiscard]] bool Enable(std::string_view text, Settings& settings,
                              LaunchOverrides& overrides);
    void Disable(Settings& settings, LaunchOverrides& overrides);

    [[nodiscard]] bool Enabled() const noexcept { return m_enabled; }

private:
    struct Change
    {
        const SettingSpec* spec;
        int previous;
        int file;
        int launch;
        int applied;
    };

    struct GlowChange
    {
        std::array<int, 4> previous;
        std::array<int, 4> applied;
    };

    static std::vector<Change> TrackChanges(const Settings& base, const Settings& candidate,
                                            LaunchOverrides& staged);
    void Restore(Settings& settings, LaunchOverrides& overrides) const;

    std::vector<Change> m_changes;
    std::optional<GlowChange> m_glow_change;
    bool m_enabled = false;
};
}
