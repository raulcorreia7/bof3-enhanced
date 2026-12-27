#include "launcher/config.h"

#include "base/fs/fs.h"
#include "base/os/os.h"
#include "base/text/strings.h"
#include "engine/settings/options.h"
#include "platform/api/host_os.h"
#include "platform/window/update_process.h"
#include "updater/content.h"
#include "updater/update.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{

constexpr int kMaxPromptTimeoutSeconds = 3600;
constexpr int kMaxCheckFrequencyHours = 720;
constexpr std::string_view kSetArgPrefix = "--set=";
constexpr std::string_view kConfigArgPrefix = "--config=";
constexpr std::string_view kOutArgPrefix = "--out=";
constexpr std::string_view kUpdateChannelArgPrefix = "--update-channel=";
constexpr std::string_view kUpdateDirArgPrefix = "--update-dir=";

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

bool ApplyBoolSettingText(LauncherSettings& settings, std::string_view key,
                          const std::string& value)
{
    const std::array<std::pair<std::string_view, bool LauncherSettings::*>, 6> fields = {{
        {"check_automatically", &LauncherSettings::check_automatically},
        {"auto_check", &LauncherSettings::check_automatically},
        {"allow_custom_source", &LauncherSettings::allow_custom_source},
        {"prompt_enabled", &LauncherSettings::prompt_enabled},
        {"auto_apply", &LauncherSettings::auto_apply},
        {"show_changelog", &LauncherSettings::show_changelog},
    }};
    for (const auto& [name, field] : fields)
    {
        if (key == name)
        {
            if (const auto parsed = runtime::ParseBoolText(value); parsed)
            {
                settings.*field = *parsed;
            }
            return true;
        }
    }
    return false;
}

bool ApplyIntSettingText(LauncherSettings& settings, std::string_view key, const std::string& value)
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

bool ApplyStringSettingText(LauncherSettings& settings, std::string_view key,
                            const std::string& value)
{
    const std::array<std::pair<std::string_view, std::string LauncherSettings::*>, 7> fields = {{
        {"channel", &LauncherSettings::channel},
        {"target", &LauncherSettings::target},
        {"repository", &LauncherSettings::repository},
        {"feed_url", &LauncherSettings::feed_url},
        {"download_base", &LauncherSettings::download_base},
        {"skip_version", &LauncherSettings::skip_version},
        {"skipped_version", &LauncherSettings::skip_version},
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

void ApplySettingText(LauncherSettings& settings, std::string_view key, std::string_view raw)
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

void ApplyContentSettingText(LauncherSettings& settings, std::string_view key, std::string_view raw)
{
    const std::string value(core::TrimAscii(raw));
    if (key == "enabled")
    {
        if (const auto parsed = runtime::ParseBoolText(value); parsed)
        {
            settings.content.enabled = *parsed;
        }
    }
    else if (key == "auto_update")
    {
        if (const auto parsed = runtime::ParseBoolText(value); parsed)
        {
            settings.content.auto_update = *parsed;
        }
    }
    else if (key == "allow_custom_source")
    {
        if (const auto parsed = runtime::ParseBoolText(value); parsed)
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

void ApplyArgumentOverrides(LauncherSettings& settings, const std::vector<std::string>& args)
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

runtime::UpdateSourceConfig LauncherSettings::SourceConfig() const
{
    return runtime::UpdateSourceConfig{
        .repository = repository,
        .channel = channel,
        .target = target,
        .feed_url = feed_url,
        .download_base = download_base,
        .allow_custom = allow_custom_source,
    };
}

runtime::ContentSourceConfig LauncherSettings::ContentConfig() const
{
    return runtime::ContentSourceConfig{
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
    const std::string pref = platform::HostOs().PrefPath("", "bof3-port");
    if (pref.empty())
    {
        return {};
    }
    return std::filesystem::path(pref) / "bof3.toml";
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

void LoadUpdateSettings(const toml::table& updates, LauncherSettings& settings)
{
    const std::array<std::pair<std::string_view, bool LauncherSettings::*>, 6> bools = {{
        {"check_automatically", &LauncherSettings::check_automatically},
        {"auto_check", &LauncherSettings::check_automatically},
        {"allow_custom_source", &LauncherSettings::allow_custom_source},
        {"prompt_enabled", &LauncherSettings::prompt_enabled},
        {"auto_apply", &LauncherSettings::auto_apply},
        {"show_changelog", &LauncherSettings::show_changelog},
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
    const std::array<std::pair<std::string_view, std::string LauncherSettings::*>, 7> strings = {{
        {"channel", &LauncherSettings::channel},
        {"target", &LauncherSettings::target},
        {"repository", &LauncherSettings::repository},
        {"feed_url", &LauncherSettings::feed_url},
        {"download_base", &LauncherSettings::download_base},
        {"skip_version", &LauncherSettings::skip_version},
        {"skipped_version", &LauncherSettings::skip_version},
    }};
    LoadStringFields(updates, strings, settings);
}

void LoadContentSettings(const toml::table& content, LauncherSettings& settings)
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

LauncherSettings LoadSettings(const std::filesystem::path& file,
                              const std::vector<std::string>& args)
{
    LauncherSettings settings;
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

bool SaveSkippedVersion(const std::filesystem::path& file, std::string_view version,
                        std::string* error_out)
{
    if (file.empty())
    {
        if (error_out != nullptr)
        {
            *error_out = "settings file path is empty";
        }
        return false;
    }
    toml::table root;
    std::error_code ec;
    if (std::filesystem::exists(file, ec))
    {
        const toml::parse_result parsed = toml::parse_file(file.string());
        if (!parsed)
        {
            if (error_out != nullptr)
            {
                *error_out = "existing settings file could not be parsed";
            }
            return false;
        }
        root = parsed.table();
    }
    if (!root["system"].is_table())
    {
        root.insert_or_assign("system", toml::table{});
    }
    toml::table& system = *root["system"].as_table();
    if (!system["updates"].is_table())
    {
        system.insert_or_assign("updates", toml::table{});
    }
    system["updates"].as_table()->insert_or_assign("skip_version", std::string(version));
    std::ostringstream stream;
    stream << root << '\n';
    const std::string text = stream.str();
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    return core::WriteFileAtomic(file, bytes, error_out);
}

void ApplyChannelOverride(std::string_view raw, Invocation& out)
{
    const std::string lowered = core::LowerAscii(core::TrimAscii(raw));
    if (lowered != "stable" && lowered != "beta" && lowered != "dev")
    {
        out.cli_error = "--update-channel must be one of: stable, beta, dev";
        return;
    }
    out.channel_override_cli = lowered;
}

void ParseUpdateFlags(const std::vector<std::string>& args, Invocation& out)
{
    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--check-update")
        {
            out.check_update_cli = true;
        }
        else if (arg == "--download-update")
        {
            out.download_update_cli = true;
        }
        else if (arg == "--update-on-next-launch")
        {
            out.update_on_next_launch_cli = true;
        }
        else if (arg == "--force-update")
        {
            out.force_update_cli = true;
        }
        else if (arg.starts_with(kUpdateChannelArgPrefix))
        {
            ApplyChannelOverride(arg.substr(kUpdateChannelArgPrefix.size()), out);
        }
        else if (arg == "--update-channel" && i + 1U < args.size())
        {
            ApplyChannelOverride(args[++i], out);
        }
        else if (arg.starts_with(kUpdateDirArgPrefix))
        {
            const std::string_view dir = core::TrimAscii(arg.substr(kUpdateDirArgPrefix.size()));
            if (dir.empty())
            {
                out.cli_error = "--update-dir requires a directory path";
            }
            else
            {
                platform::SetUpdateDirOverride(std::filesystem::path(dir));
            }
        }
        else if (arg == "--update-dir")
        {
            if (i + 1U < args.size() && !core::TrimAscii(args[i + 1U]).empty())
            {
                platform::SetUpdateDirOverride(std::filesystem::path(core::TrimAscii(args[++i])));
            }
            else
            {
                out.cli_error = "--update-dir requires a directory path";
            }
        }
    }
}

bool IsUpdateOnlyFlag(std::string_view arg) noexcept
{
    return arg == "--check-update" || arg == "--download-update" ||
           arg == "--update-on-next-launch" || arg == "--force-update" ||
           arg.starts_with(kUpdateChannelArgPrefix);
}

bool IsUpdateBypassGameFlag(std::string_view arg) noexcept
{
    return arg == "--version" || arg == "-V" || arg == "--help" || arg == "-h" ||
           arg == "--help-all" || arg == "--build-info" || arg == "--doctor" ||
           arg == "--headless" || arg == "--offscreen" || arg == "--load-only";
}

void ParseGameArgs(const std::vector<std::string>& args, Invocation& out)
{
    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (IsUpdateOnlyFlag(arg))
        {
            continue;
        }
        if (arg == "--update-channel" && i + 1U < args.size())
        {
            ++i;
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

bool ShouldBypassUpdateCheck(const Invocation& invocation) noexcept
{
    if (invocation.check_update_cli || invocation.download_update_cli ||
        invocation.update_on_next_launch_cli || invocation.force_update_cli ||
        invocation.settings.force_update)
    {
        return false;
    }
    for (const std::string& arg : invocation.game_args)
    {
        if (arg == "--")
        {
            break;
        }
        if (IsUpdateBypassGameFlag(arg))
        {
            return true;
        }
    }
    return false;
}

Invocation ParseInvocation(int argc, char** argv)
{
    Invocation out;
    const std::vector<std::string> args = CollectArguments(argc, argv);
    ParseUpdateFlags(args, out);
    ParseGameArgs(args, out);
    const std::string_view argv0 = FirstArg(argc, argv);
    out.install_dir = LauncherInstallDir(argv0);
    const std::string game_name(runtime::ReleaseExecutableName());
    out.game_executable = out.install_dir / game_name;
    out.launcher_executable = core::MainExecutablePath();
    if (out.launcher_executable.empty() && !argv0.empty())
    {
        out.launcher_executable = std::filesystem::path(argv0);
    }
    out.settings_file = ResolveSettingsFile(out.install_dir, args);
    out.settings = LoadSettings(out.settings_file, args);
    if (out.force_update_cli)
    {
        out.settings.force_update = true;
    }
    if (!out.channel_override_cli.empty())
    {
        out.settings.channel = out.channel_override_cli;
    }
    return out;
}

} // namespace launcher
