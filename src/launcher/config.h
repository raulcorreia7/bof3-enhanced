#pragma once

#include "updater/content.h"
#include "updater/update.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace launcher
{

struct ContentSettings
{
    bool enabled = true;
    bool auto_update = false;
    bool allow_custom_source = false;
    std::string manifest_url;
    std::string manifest_file;
};

struct Settings
{
    bool check_automatically = true;
    bool allow_custom_source = false;
    bool prompt_enabled = true;
    bool auto_apply = false;
    bool show_changelog = true;
    int prompt_timeout_seconds = 10;
    int check_frequency_hours = 0;
    std::string channel = std::string(engine::kDefaultUpdateChannel);
    std::string target = std::string(engine::kDefaultUpdateTarget);
    std::string repository = std::string(engine::kDefaultUpdateRepository);
    std::string feed_url;
    std::string download_base;
    std::string skip_version;
    ContentSettings content;
    std::filesystem::path config_file;

    [[nodiscard]] engine::UpdateSourceConfig SourceConfig() const;
    [[nodiscard]] engine::ContentSourceConfig ContentConfig() const;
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
    std::filesystem::path out_dir;
    Settings settings;
};

[[nodiscard]] std::filesystem::path LauncherInstallDir(std::string_view argv0);
[[nodiscard]] std::filesystem::path ResolveSettingsFile(const std::filesystem::path& install_dir,
                                                        const std::vector<std::string>& args);
[[nodiscard]] Settings LoadSettings(const std::filesystem::path& file,
                                    const std::vector<std::string>& args);
[[nodiscard]] Invocation ParseInvocation(int argc, char** argv);

} // namespace launcher
