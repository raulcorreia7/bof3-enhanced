#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace classic
{

struct Config
{
    std::filesystem::path disc;
    std::filesystem::path card1;
    std::filesystem::path card2;
    bool fullscreen = false;
};

struct Options
{
    std::filesystem::path disc;
    bool fullscreen = false;
    bool version = false;
    bool help = false;
    bool invalid = false;
};

[[nodiscard]] Options ParseOptions(int argc, char** argv);
[[nodiscard]] std::string HelpText(std::string_view exe_name);
[[nodiscard]] std::string VersionText();
void ParsePlainConfig(std::string_view text, Config& out);
[[nodiscard]] std::string_view FindConfigName(const std::filesystem::path& dir);
[[nodiscard]] Config LoadConfig(const std::filesystem::path& exe_dir,
                                const std::filesystem::path& cfg_dir);
void ApplyFaithfulDefaults(bool fullscreen, std::string_view title);

} // namespace classic
