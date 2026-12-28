#pragma once

#include "engine/updater/content.h"
#include "engine/updater/update.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

struct ContentSettings
{
    bool enabled = true;
    bool auto_update = false;
    bool allow_custom_source = false;
    std::string manifest_url;
    std::string manifest_file;
};

struct LauncherSettings
{
    bool check_automatically = true;
    bool allow_custom_source = false;
    bool prompt_enabled = true;
    bool auto_apply = false;
    bool show_changelog = true;
    bool force_update = false;
    int prompt_timeout_seconds = 10;
    int check_frequency_hours = 0;
    std::string channel = std::string(runtime::kDefaultUpdateChannel);
    std::string target = std::string(runtime::kDefaultUpdateTarget);
    std::string repository = std::string(runtime::kDefaultUpdateRepository);
    std::string feed_url;
    std::string download_base;
    std::string skip_version;
    ContentSettings content;
    std::filesystem::path config_file;

    [[nodiscard]] runtime::UpdateSourceConfig SourceConfig() const;
    [[nodiscard]] runtime::ContentSourceConfig ContentConfig() const;
};

struct Invocation
{
    std::filesystem::path install_dir;
    std::filesystem::path game_executable;
    std::filesystem::path launcher_executable;
    std::filesystem::path settings_file;
    std::vector<std::string> game_args;
    bool check_update_cli = false;
    bool download_update_cli = false;
    bool update_on_next_launch_cli = false;
    bool force_update_cli = false;
    std::string channel_override_cli;
    std::string cli_error;
    std::filesystem::path out_dir;
    LauncherSettings settings;
};

[[nodiscard]] std::filesystem::path LauncherInstallDir(std::string_view argv0);
[[nodiscard]] std::filesystem::path ResolveSettingsFile(const std::filesystem::path& install_dir,
                                                        const std::vector<std::string>& args);
[[nodiscard]] LauncherSettings LoadSettings(const std::filesystem::path& file,
                                            const std::vector<std::string>& args);
[[nodiscard]] bool SaveSkippedVersion(const std::filesystem::path& file, std::string_view version,
                                      std::string* error_out = nullptr);
[[nodiscard]] bool ShouldBypassUpdateCheck(const Invocation& invocation) noexcept;
[[nodiscard]] Invocation ParseInvocation(int argc, char** argv);

} // namespace launcher
