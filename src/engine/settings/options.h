#pragma once

#include "engine/settings/audio_settings.h" // IWYU pragma: export
#include "engine/settings/cli_options.h" // IWYU pragma: export
#include "engine/settings/debug_settings.h" // IWYU pragma: export
#include "engine/settings/gameplay_settings.h" // IWYU pragma: export
#include "engine/settings/mod_settings.h" // IWYU pragma: export
#include "engine/settings/paths.h" // IWYU pragma: export
#include "engine/settings/ui_settings.h" // IWYU pragma: export
#include "engine/settings/video_settings.h" // IWYU pragma: export
#include "features/cheats/cheat_settings.h" // IWYU pragma: export

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
struct SettingSpec;

inline constexpr int kSettingsSchemaVersion = 1;

// Aggregates all domain settings slices while preserving flat field access and TOML keys.
struct Settings : VideoSettings,
                  AudioSettings,
                  GameplaySettings,
                  UiSettings,
                  ModSettings,
                  DebugSettings
{
    std::filesystem::path disc;
    CheatSettings cheats{};
};

Settings ReadSettings(const std::filesystem::path& file);
Settings ReadLaunchSettings(const Options& options, const std::filesystem::path& file);

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);
bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);
bool SaveSortOrders(const std::filesystem::path& file, std::span<const int> orders);

struct LaunchOverrides
{
    Settings file;
    Settings launch;
};

bool SaveSettings(const std::filesystem::path& file, const Settings& settings,
                  const LaunchOverrides* overrides = nullptr);

bool UpdateConfigSection(const std::filesystem::path& file, std::string_view section,
                         std::string_view section_toml);

int MatchSettingChoiceToken(const SettingSpec& spec, std::string_view text);
int MatchSettingChoiceIntValue(const SettingSpec& spec, std::int64_t raw);

bool ApplySettingAssignment(Settings& settings, std::string_view assignment,
                            std::string* error_out = nullptr);

bool ApplyCliSettingOverrides(const Options& options, Settings& settings,
                              std::string* error_out = nullptr);

[[nodiscard]] std::filesystem::path ResolveConfigPath(const Options& options,
                                                      const std::filesystem::path& settings_dir,
                                                      std::string_view config_name);

unsigned EffectiveInternalRes(const Options& options, const Settings& settings);
[[nodiscard]] bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept;

std::vector<std::filesystem::path> DiscCandidates(const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

} // namespace runtime
