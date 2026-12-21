#include "launcher/config.h"

#include "base/os.h"
#include "base/strings.h"
#include "updater/content.h"
#include "updater/update.h"
#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace launcher
{
namespace
{

constexpr int kMaxPromptTimeoutSeconds = 3600;
constexpr int kMaxCheckFrequencyHours = 720;
constexpr std::string_view kSetArgPrefix = "--set=";
constexpr std::string_view kConfigArgPrefix = "--config=";
constexpr std::string_view kOutArgPrefix = "--out=";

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

bool ParseIntText(std::string_view raw, int min_value, int max_value, int& out)
{
    const std::string_view text = core::TrimAscii(raw);
    if (text.empty())
    {
        return false;
    }
    int value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size())
    {
        return false;
    }
    out = std::clamp(value, min_value, max_value);
    return true;
}

bool ApplyBoolSettingText(Settings& settings, std::string_view key, const std::string& value)
{
    const std::array<std::pair<std::string_view, bool Settings::*>, 5> fields = {{
        {"check_automatically", &Settings::check_automatically},
        {"allow_custom_source", &Settings::allow_custom_source},
        {"prompt_enabled", &Settings::prompt_enabled},
        {"auto_apply", &Settings::auto_apply},
        {"show_changelog", &Settings::show_changelog},
    }};
    for (const auto& [name, field] : fields)
    {
        if (key == name)
        {
            if (const auto parsed = ParseBoolText(value); parsed)
            {
                settings.*field = *parsed;
            }
            return true;
        }
    }
    return false;
}

bool ApplyIntSettingText(Settings& settings, std::string_view key, const std::string& value)
{
    if (key == "prompt_timeout_seconds")
    {
        int parsed = settings.prompt_timeout_seconds;
        if (ParseIntText(value, 0, kMaxPromptTimeoutSeconds, parsed))
        {
            settings.prompt_timeout_seconds = parsed;
        }
        return true;
    }
    if (key == "check_frequency_hours")
    {
        int parsed = settings.check_frequency_hours;
        if (ParseIntText(value, 0, kMaxCheckFrequencyHours, parsed))
        {
            settings.check_frequency_hours = parsed;
        }
        return true;
    }
    return false;
}

bool ApplyStringSettingText(Settings& settings, std::string_view key, const std::string& value)
{
    const std::array<std::pair<std::string_view, std::string Settings::*>, 6> fields = {{
        {"channel", &Settings::channel},
        {"target", &Settings::target},
        {"repository", &Settings::repository},
        {"feed_url", &Settings::feed_url},
        {"download_base", &Settings::download_base},
        {"skip_version", &Settings::skip_version},
    }};
    for (const auto& [name, field] : fields)
    {
        if (key == name)
        {
            settings.*field = value;
            return true;
        }
    }
    return false;
}

void ApplySettingText(Settings& settings, std::string_view key, std::string_view raw)
{
    const std::string value(core::TrimAscii(raw));
    if (ApplyBoolSettingText(settings, key, value))
    {
        return;
    }
    if (ApplyIntSettingText(settings, key, value))
    {
        return;
    }
    (void)ApplyStringSettingText(settings, key, value);
}

void ApplyContentSettingText(Settings& settings, std::string_view key, std::string_view raw)
{
    const std::string value(core::TrimAscii(raw));
    if (key == "enabled")
    {
        if (const auto parsed = ParseBoolText(value); parsed)
        {
            settings.content.enabled = *parsed;
        }
    }
    else if (key == "auto_update")
    {
        if (const auto parsed = ParseBoolText(value); parsed)
        {
            settings.content.auto_update = *parsed;
        }
    }
    else if (key == "allow_custom_source")
    {
        if (const auto parsed = ParseBoolText(value); parsed)
        {
            settings.content.allow_custom_source = *parsed;
        }
    }
    else if (key == "manifest_url")
    {
        settings.content.manifest_url = value;
    }
    else if (key == "manifest_file")
    {
        settings.content.manifest_file = value;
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
        else if (arg.starts_with(kSetArgPrefix))
        {
            arg.remove_prefix(kSetArgPrefix.size());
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
        const std::string_view value = arg.substr(eq + 1U);
        constexpr std::string_view kUpdatePrefix = "updates.";
        constexpr std::string_view kContentPrefix = "content.";
        if (key.starts_with(kUpdatePrefix))
        {
            key.remove_prefix(kUpdatePrefix.size());
            ApplySettingText(settings, key, value);
        }
        else if (key.starts_with(kContentPrefix))
        {
            key.remove_prefix(kContentPrefix.size());
            ApplyContentSettingText(settings, key, value);
        }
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
        if (arg.starts_with(kConfigArgPrefix))
        {
            return std::string(arg.substr(kConfigArgPrefix.size()));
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

engine::ContentSourceConfig Settings::ContentConfig() const
{
    return engine::ContentSourceConfig{
        .enabled = content.enabled,
        .allow_custom = content.allow_custom_source,
        .manifest_url = content.manifest_url,
        .manifest_file = content.manifest_file.empty()
                             ? std::filesystem::path{}
                             : std::filesystem::path(content.manifest_file),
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
        return {*config};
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

template <typename Owner, std::size_t N>
void LoadBoolFields(const toml::table& table,
                    const std::array<std::pair<std::string_view, bool Owner::*>, N>& fields,
                    Owner& owner)
{
    for (const auto& [key, field] : fields)
    {
        if (const auto value = BoolValue(table.get(key)); value.has_value())
        {
            owner.*field = *value;
        }
    }
}

template <typename Owner, std::size_t N>
void LoadStringFields(
    const toml::table& table,
    const std::array<std::pair<std::string_view, std::string Owner::*>, N>& fields, Owner& owner)
{
    for (const auto& [key, field] : fields)
    {
        if (const auto value = StringValue(table.get(key)); value.has_value())
        {
            owner.*field = *value;
        }
    }
}

void LoadUpdateSettings(const toml::table& updates, Settings& settings)
{
    const std::array<std::pair<std::string_view, bool Settings::*>, 5> bools = {{
        {"check_automatically", &Settings::check_automatically},
        {"allow_custom_source", &Settings::allow_custom_source},
        {"prompt_enabled", &Settings::prompt_enabled},
        {"auto_apply", &Settings::auto_apply},
        {"show_changelog", &Settings::show_changelog},
    }};
    LoadBoolFields(updates, bools, settings);
    if (const auto* value = updates.get("prompt_timeout_seconds");
        value != nullptr && value->as_integer() != nullptr)
    {
        settings.prompt_timeout_seconds =
            std::clamp(static_cast<int>(value->as_integer()->get()), 0, kMaxPromptTimeoutSeconds);
    }
    if (const auto* value = updates.get("check_frequency_hours");
        value != nullptr && value->as_integer() != nullptr)
    {
        settings.check_frequency_hours =
            std::clamp(static_cast<int>(value->as_integer()->get()), 0, kMaxCheckFrequencyHours);
    }
    const std::array<std::pair<std::string_view, std::string Settings::*>, 6> strings = {{
        {"channel", &Settings::channel},
        {"target", &Settings::target},
        {"repository", &Settings::repository},
        {"feed_url", &Settings::feed_url},
        {"download_base", &Settings::download_base},
        {"skip_version", &Settings::skip_version},
    }};
    LoadStringFields(updates, strings, settings);
}

void LoadContentSettings(const toml::table& content, Settings& settings)
{
    const std::array<std::pair<std::string_view, bool ContentSettings::*>, 3> bools = {{
        {"enabled", &ContentSettings::enabled},
        {"auto_update", &ContentSettings::auto_update},
        {"allow_custom_source", &ContentSettings::allow_custom_source},
    }};
    LoadBoolFields(content, bools, settings.content);
    const std::array<std::pair<std::string_view, std::string ContentSettings::*>, 2> strings = {{
        {"manifest_url", &ContentSettings::manifest_url},
        {"manifest_file", &ContentSettings::manifest_file},
    }};
    LoadStringFields(content, strings, settings.content);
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
            LoadUpdateSettings(*parsed.table()["system"]["updates"].as_table(), settings);
        }
        if (parsed && parsed.table()["system"]["content"].is_table())
        {
            LoadContentSettings(*parsed.table()["system"]["content"].as_table(), settings);
        }
    }
    ApplyArgumentOverrides(settings, args);
    return settings;
}

std::vector<std::string> CollectArguments(int argc, char** argv)
{
    std::vector<std::string> args;
    args.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0U);
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i] != nullptr)
        {
            args.emplace_back(argv[i]);
        }
    }
    return args;
}

std::string_view FirstArg(int argc, char** argv) noexcept
{
    if (argc <= 0 || argv == nullptr || argv[0] == nullptr)
    {
        return {};
    }
    return argv[0];
}

void ParseUpdateFlags(const std::vector<std::string>& args, Invocation& out)
{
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
}

void ParseGameArgs(const std::vector<std::string>& args, Invocation& out)
{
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
        if (out.download_update_cli && arg.starts_with(kOutArgPrefix))
        {
            out.out_dir = std::string(arg.substr(kOutArgPrefix.size()));
            continue;
        }
        out.game_args.emplace_back(arg);
    }
}

Invocation ParseInvocation(int argc, char** argv)
{
    Invocation out;
    const std::vector<std::string> args = CollectArguments(argc, argv);
    ParseUpdateFlags(args, out);
    ParseGameArgs(args, out);
    const std::string_view argv0 = FirstArg(argc, argv);
    out.install_dir = LauncherInstallDir(argv0);
    const std::string game_name(engine::ReleaseExecutableName());
    out.game_executable = out.install_dir / game_name;
    out.launcher_executable = core::MainExecutablePath();
    if (out.launcher_executable.empty() && !argv0.empty())
    {
        out.launcher_executable = std::filesystem::path(argv0);
    }
    out.settings_file = ResolveSettingsFile(out.install_dir, args);
    out.settings = LoadSettings(out.settings_file, args);
    return out;
}

} // namespace launcher
