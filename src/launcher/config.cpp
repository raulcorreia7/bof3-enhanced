#include "launcher/config.h"

#include "base/os.h"
#include "base/strings.h"
#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <optional>
#include <string_view>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace launcher
{
namespace
{

std::optional<std::string> StringValue(const toml::node* node)
{
    if (node == nullptr)
    {
        return std::nullopt;
    }
    const auto* value = node->as_string();
    return value != nullptr ? std::optional<std::string>(value->get()) : std::nullopt;
}

std::optional<bool> BoolValue(const toml::node* node)
{
    if (node == nullptr)
    {
        return std::nullopt;
    }
    const auto* value = node->as_boolean();
    return value != nullptr ? std::optional<bool>(value->get()) : std::nullopt;
}

std::optional<bool> ParseBoolText(std::string_view raw)
{
    const std::string text = core::LowerAscii(core::TrimAscii(raw));
    if (text == "true" || text == "1" || text == "on" || text == "yes")
    {
        return true;
    }
    if (text == "false" || text == "0" || text == "off" || text == "no")
    {
        return false;
    }
    return std::nullopt;
}

void ApplySettingText(Settings& settings, std::string_view key, std::string_view raw)
{
    const std::string value(core::TrimAscii(raw));
    if (key == "check_automatically")
    {
        if (const auto parsed = ParseBoolText(value); parsed)
        {
            settings.check_automatically = *parsed;
        }
        return;
    }
    if (key == "allow_custom_source")
    {
        if (const auto parsed = ParseBoolText(value); parsed)
        {
            settings.allow_custom_source = *parsed;
        }
        return;
    }
    if (key == "channel")
    {
        settings.channel = value;
    }
    else if (key == "target")
    {
        settings.target = value;
    }
    else if (key == "repository")
    {
        settings.repository = value;
    }
    else if (key == "feed_url")
    {
        settings.feed_url = value;
    }
    else if (key == "download_base")
    {
        settings.download_base = value;
    }
    else if (key == "skip_version")
    {
        settings.skip_version = value;
    }
}

void ApplyArgumentOverrides(Settings& settings, const std::vector<std::string>& args)
{
    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        std::string_view arg = args[i];
        if (arg == "--set" && i + 1U < args.size())
        {
            arg = args[++i];
        }
        else if (arg.starts_with("--set="))
        {
            arg.remove_prefix(6U);
        }
        else
        {
            continue;
        }
        const std::size_t eq = arg.find('=');
        if (eq == std::string_view::npos)
        {
            continue;
        }
        std::string_view key = core::TrimAscii(arg.substr(0U, eq));
        constexpr std::string_view kPrefix = "updates.";
        if (!key.starts_with(kPrefix))
        {
            continue;
        }
        key.remove_prefix(kPrefix.size());
        ApplySettingText(settings, key, arg.substr(eq + 1U));
    }
}

std::optional<std::string> ConfigArg(const std::vector<std::string>& args)
{
    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--config" && i + 1U < args.size())
        {
            return args[i + 1U];
        }
        if (arg.starts_with("--config="))
        {
            return std::string(arg.substr(9U));
        }
    }
    return std::nullopt;
}

} // namespace

engine::UpdateSourceConfig Settings::SourceConfig() const
{
    return engine::UpdateSourceConfig{
        .repository = repository,
        .channel = channel,
        .target = target,
        .feed_url = feed_url,
        .download_base = download_base,
        .allow_custom = allow_custom_source,
    };
}

std::filesystem::path LauncherInstallDir(std::string_view argv0)
{
    std::filesystem::path executable = core::MainExecutablePath();
    if (executable.empty() && !argv0.empty())
    {
        executable = std::filesystem::path(argv0);
    }
    std::error_code ec;
    executable = std::filesystem::weakly_canonical(executable, ec);
    return executable.parent_path();
}

std::filesystem::path ResolveSettingsFile(const std::filesystem::path& install_dir,
                                          const std::vector<std::string>& args)
{
    if (const auto config = ConfigArg(args); config && !config->empty())
    {
        return std::filesystem::path(*config);
    }
    std::error_code ec;
    if (!install_dir.empty() && (std::filesystem::exists(install_dir / "portable.txt", ec) ||
                                 std::filesystem::exists(install_dir / "bof3.toml", ec)))
    {
        return install_dir / "bof3.toml";
    }
    char* pref = SDL_GetPrefPath("", "bof3-port");
    if (pref == nullptr)
    {
        return {};
    }
    const std::filesystem::path settings_dir(pref);
    SDL_free(pref);
    return settings_dir / "bof3.toml";
}

Settings LoadSettings(const std::filesystem::path& file, const std::vector<std::string>& args)
{
    Settings settings;
    settings.config_file = file;
    std::error_code ec;
    if (!file.empty() && std::filesystem::exists(file, ec))
    {
        const toml::parse_result parsed = toml::parse_file(file.string());
        if (parsed && parsed.table()["system"]["updates"].is_table())
        {
            const toml::table& updates = *parsed.table()["system"]["updates"].as_table();
            if (const auto value = BoolValue(updates.get("check_automatically")); value.has_value())
            {
                settings.check_automatically = *value;
            }
            if (const auto value = BoolValue(updates.get("allow_custom_source")); value)
            {
                settings.allow_custom_source = *value;
            }
            const std::array<std::pair<std::string_view, std::string*>, 6> strings = {{
                {"channel", &settings.channel},
                {"target", &settings.target},
                {"repository", &settings.repository},
                {"feed_url", &settings.feed_url},
                {"download_base", &settings.download_base},
                {"skip_version", &settings.skip_version},
            }};
            for (const auto& [key, field] : strings)
            {
                if (const auto value = StringValue(updates.get(key)); value.has_value())
                {
                    *field = *value;
                }
            }
        }
    }
    ApplyArgumentOverrides(settings, args);
    return settings;
}

Invocation ParseInvocation(int argc, char** argv)
{
    Invocation out;
    std::vector<std::string> args;
    args.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0U);
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i] != nullptr)
        {
            args.emplace_back(argv[i]);
        }
    }
    for (const std::string& arg : args)
    {
        if (arg == "--check-update")
        {
            out.check_update_cli = true;
        }
        else if (arg == "--download-update")
        {
            out.download_update_cli = true;
        }
    }
    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--check-update" || arg == "--download-update")
        {
            continue;
        }
        if (out.download_update_cli && arg == "--out" && i + 1U < args.size())
        {
            out.out_dir = args[++i];
            continue;
        }
        if (out.download_update_cli && arg.starts_with("--out="))
        {
            out.out_dir = std::string(arg.substr(6U));
            continue;
        }
        out.game_args.emplace_back(arg);
    }
    out.install_dir =
        LauncherInstallDir(argc > 0 && argv != nullptr && argv[0] != nullptr ? argv[0] : "");
    const std::string game_name = std::string(engine::ReleaseExecutableName());
    out.game_executable = out.install_dir / game_name;
    out.launcher_executable = core::MainExecutablePath();
    if (out.launcher_executable.empty() && argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        out.launcher_executable = std::filesystem::path(argv[0]);
    }
    out.settings_file = ResolveSettingsFile(out.install_dir, args);
    out.settings = LoadSettings(out.settings_file, args);
    return out;
}

} // namespace launcher
