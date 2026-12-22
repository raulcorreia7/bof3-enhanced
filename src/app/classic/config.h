#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace runtime
{

struct Config
{
    std::filesystem::path disc;
    std::filesystem::path card1;
    std::filesystem::path card2;
    std::string renderer; // "", "auto", "software", or "vulkan"
    bool fullscreen = false;
    int fast_forward_audio = 0;
};

struct ClassicOptions
{
    std::filesystem::path disc;
    std::string renderer; // "", "auto", "software", or "vulkan"
    bool fullscreen = false;
    bool version = false;
    bool build_info = false;
    bool help = false;
    bool invalid = false;
};

[[nodiscard]] bool IsValidRenderer(std::string_view value) noexcept;
[[nodiscard]] std::string_view ResolveRenderer(std::string_view cli_renderer,
                                               std::string_view env_renderer,
                                               std::string_view cfg_renderer) noexcept;
[[nodiscard]] ClassicOptions ParseOptions(int argc, char** argv);
[[nodiscard]] std::string HelpText(std::string_view exe_name);
void ParsePlainConfig(std::string_view text, Config& out);
[[nodiscard]] std::string_view FindConfigName(const std::filesystem::path& dir);
[[nodiscard]] Config LoadConfig(const std::filesystem::path& exe_dir,
                                const std::filesystem::path& cfg_dir);
void ApplyFaithfulDefaults(bool fullscreen, std::string_view title);

} // namespace runtime
