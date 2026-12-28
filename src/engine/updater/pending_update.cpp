#include "engine/core/fs/fs.h"
#include "engine/core/text/strings.h"
#include "engine/core/toml/toml.h"
#include "engine/platform/os/os.h"
#include "engine/updater/update.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{

constexpr std::size_t kPendingSHA256HexLength = 64UZ;

[[nodiscard]] bool PathsOverlap(const std::filesystem::path& lhs,
                                const std::filesystem::path& rhs) noexcept
{
    return lhs == rhs || core::os::PathIsSameOrInside(lhs, rhs) ||
           core::os::PathIsSameOrInside(rhs, lhs);
}

[[nodiscard]] bool AreDisjointDirs(const std::filesystem::path& install_dir,
                                   const std::filesystem::path& staging_dir,
                                   const std::filesystem::path& backup_dir) noexcept
{
    if (install_dir.empty() || staging_dir.empty() || backup_dir.empty())
    {
        return false;
    }
    return !PathsOverlap(install_dir, staging_dir) && !PathsOverlap(install_dir, backup_dir) &&
           !PathsOverlap(staging_dir, backup_dir);
}

[[nodiscard]] std::optional<std::string> ReadStringField(const toml::table& table,
                                                         std::string_view key)
{
    const auto* node = table.get(key);
    if (node == nullptr || node->as_string() == nullptr)
    {
        return std::nullopt;
    }
    return node->as_string()->get();
}

[[nodiscard]] std::optional<bool> ReadBoolField(const toml::table& table, std::string_view key)
{
    const auto* node = table.get(key);
    if (node == nullptr || node->as_boolean() == nullptr)
    {
        return std::nullopt;
    }
    return node->as_boolean()->get();
}

[[nodiscard]] bool ValidateManifestFields(const PendingUpdateManifest& manifest,
                                          std::string& error_out)
{
    if (manifest.version.empty())
    {
        error_out = "pending update manifest is missing version";
        return false;
    }
    if (manifest.staging_dir.empty() || manifest.backup_dir.empty())
    {
        error_out = "pending update manifest is missing staging_dir or backup_dir";
        return false;
    }
    if (!IsValidUpdateChannel(manifest.channel))
    {
        error_out =
            std::format("pending update manifest has invalid channel \"{}\"", manifest.channel);
        return false;
    }
    if (!core::string::IsHexDigest(manifest.archive_sha256, kPendingSHA256HexLength, true))
    {
        error_out = "pending update manifest has invalid archive_sha256 digest";
        return false;
    }
    return true;
}

[[nodiscard]] bool ValidateStagedExecutable(const std::filesystem::path& staging_dir,
                                            std::string& error_out)
{
    if (!core::fs::IsDirectory(staging_dir))
    {
        error_out = "pending update staging directory is missing";
        return false;
    }
    std::error_code ec;
    const std::filesystem::path exe = staging_dir / ReleaseExecutableName();
    const auto status = std::filesystem::symlink_status(exe, ec);
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
    {
        error_out = "pending update executable is missing or invalid";
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(exe, ec);
    if (ec || size == 0U)
    {
        error_out = "pending update executable is empty or unreadable";
        return false;
    }
    return true;
}

void CleanupInvalidPending(const std::filesystem::path& data_dir,
                           const std::filesystem::path& install_dir,
                           const PendingUpdateManifest& manifest)
{
    const bool safe_to_remove_staging =
        !manifest.staging_dir.empty() && !install_dir.empty() &&
        !PathsOverlap(install_dir, manifest.staging_dir) &&
        (manifest.backup_dir.empty() || !PathsOverlap(manifest.backup_dir, manifest.staging_dir)) &&
        (data_dir.empty() || !PathsOverlap(data_dir, manifest.staging_dir));
    if (safe_to_remove_staging)
    {
        core::os::RemoveDirectoryQuietly(manifest.staging_dir);
    }
    const bool install_missing =
        install_dir.empty() || !core::fs::IsRegularFile(install_dir / ReleaseExecutableName());
    if (install_missing && !manifest.backup_dir.empty() &&
        core::fs::IsDirectory(manifest.backup_dir))
    {
        (void)RollbackUpdate(install_dir, manifest.backup_dir);
    }
    (void)ClearPendingUpdate(data_dir);
}

[[nodiscard]] PendingApplyResult ApplyValidatedPending(const std::filesystem::path& data_dir,
                                                       const std::filesystem::path& install_dir,
                                                       const PendingUpdateManifest& manifest,
                                                       const PendingScheduleFn& schedule_fn)
{
    if (schedule_fn)
    {
        std::string schedule_error;
        if (!schedule_fn(manifest, schedule_error))
        {
            CleanupInvalidPending(data_dir, install_dir, manifest);
            return {.status = PendingApplyStatus::Failed,
                    .version = manifest.version,
                    .message = schedule_error.empty() ? "failed to schedule pending update"
                                                      : std::move(schedule_error)};
        }
        (void)ClearPendingUpdate(data_dir);
        return {.status = PendingApplyStatus::Scheduled,
                .version = manifest.version,
                .message = std::format("Scheduled pending update {}", manifest.version)};
    }
    const UpdateApplyResult applied =
        CommitPreparedUpdate(install_dir, manifest.staging_dir, manifest.backup_dir);
    (void)ClearPendingUpdate(data_dir);
    if (!applied.ok)
    {
        return {.status = PendingApplyStatus::Failed,
                .version = manifest.version,
                .message = applied.message};
    }
    return {.status = PendingApplyStatus::Applied,
            .version = manifest.version,
            .message = std::format("Applied pending update {}", manifest.version)};
}

void AppendTomlString(std::string& out, std::string_view value)
{
    core::toml::AppendString(out, value);
}

} // namespace

std::filesystem::path PendingUpdatePath(const std::filesystem::path& data_dir)
{
    if (data_dir.empty())
    {
        return {};
    }
    return data_dir / kPendingUpdateFileName;
}

bool WritePendingUpdate(const std::filesystem::path& data_dir,
                        const PendingUpdateManifest& manifest, std::string& error_out)
{
    error_out.clear();
    if (data_dir.empty())
    {
        error_out = "pending update data directory is empty";
        return false;
    }
    if (!ValidateManifestFields(manifest, error_out))
    {
        return false;
    }
    std::string text;
    text.reserve(256UZ);
    text.append("apply_on_next_launch = ");
    text.append(manifest.apply_on_next_launch ? "true\n" : "false\n");
    text.append("archive_sha256 = ");
    AppendTomlString(text, core::string::LowerAscii(manifest.archive_sha256));
    text.append("\nbackup_dir = ");
    AppendTomlString(text, manifest.backup_dir.generic_string());
    text.append("\nchannel = ");
    AppendTomlString(text, core::string::LowerAscii(manifest.channel));
    text.append("\nforced = ");
    text.append(manifest.forced ? "true\n" : "false\n");
    text.append("staging_dir = ");
    AppendTomlString(text, manifest.staging_dir.generic_string());
    text.append("\ntag = ");
    AppendTomlString(text, manifest.tag);
    text.append("\nversion = ");
    AppendTomlString(text, manifest.version);
    text.push_back('\n');
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    return core::fs::WriteFileAtomic(PendingUpdatePath(data_dir), bytes, &error_out);
}

bool ReadPendingUpdate(const std::filesystem::path& data_dir, PendingUpdateManifest& out,
                       std::string& error_out)
{
    out = {};
    error_out.clear();
    const std::filesystem::path path = PendingUpdatePath(data_dir);
    if (path.empty() || !core::fs::IsRegularFile(path))
    {
        return false;
    }
    const toml::parse_result parsed = toml::parse_file(path.string());
    if (!parsed)
    {
        error_out =
            std::format("failed to parse {}: {}", path.string(), parsed.error().description());
        return false;
    }
    const toml::table& table = parsed.table();
    const auto version = ReadStringField(table, "version");
    const auto staging = ReadStringField(table, "staging_dir");
    const auto backup = ReadStringField(table, "backup_dir");
    const auto sha = ReadStringField(table, "archive_sha256");
    if (!version || !staging || !backup || !sha)
    {
        error_out = "pending update manifest is missing required fields";
        return false;
    }
    out.version = *version;
    out.tag = ReadStringField(table, "tag").value_or("");
    out.staging_dir = std::filesystem::path(*staging);
    out.backup_dir = std::filesystem::path(*backup);
    out.archive_sha256 = core::string::LowerAscii(*sha);
    out.apply_on_next_launch = ReadBoolField(table, "apply_on_next_launch").value_or(false);
    out.forced = ReadBoolField(table, "forced").value_or(false);
    out.channel = core::string::LowerAscii(
        ReadStringField(table, "channel").value_or(std::string(kDefaultUpdateChannel)));
    return true;
}

bool ClearPendingUpdate(const std::filesystem::path& data_dir, std::string* error_out) noexcept
{
    const std::filesystem::path path = PendingUpdatePath(data_dir);
    if (path.empty())
    {
        return true;
    }
    if (!core::fs::Exists(path))
    {
        return true;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (ec)
    {
        if (error_out != nullptr)
        {
            *error_out = ec.message();
        }
        return false;
    }
    return true;
}

bool ValidatePendingUpdate(const PendingUpdateManifest& manifest,
                           const std::filesystem::path& install_dir, std::string& error_out)
{
    error_out.clear();
    if (!manifest.apply_on_next_launch)
    {
        error_out = "pending update is not marked for next-launch application";
        return false;
    }
    if (!ValidateManifestFields(manifest, error_out))
    {
        return false;
    }
    const std::filesystem::path clean_install = core::os::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path clean_staging =
        core::os::NormalizeDirectoryPath(manifest.staging_dir);
    const std::filesystem::path clean_backup =
        core::os::NormalizeDirectoryPath(manifest.backup_dir);
    if (!AreDisjointDirs(clean_install, clean_staging, clean_backup))
    {
        error_out = "pending update paths overlap or are invalid";
        return false;
    }
    return ValidateStagedExecutable(clean_staging, error_out);
}

PendingApplyResult ApplyPendingUpdateIfPresent(const std::filesystem::path& data_dir,
                                               const std::filesystem::path& install_dir,
                                               const PendingScheduleFn& schedule_fn)
{
    const std::filesystem::path marker = PendingUpdatePath(data_dir);
    if (marker.empty() || !core::fs::Exists(marker))
    {
        return {.status = PendingApplyStatus::None, .version = {}, .message = {}};
    }
    PendingUpdateManifest manifest;
    std::string error;
    if (!ReadPendingUpdate(data_dir, manifest, error))
    {
        (void)ClearPendingUpdate(data_dir);
        return {.status = PendingApplyStatus::InvalidCleaned,
                .version = {},
                .message = error.empty() ? "removed unreadable pending update marker" : error};
    }
    if (!ValidatePendingUpdate(manifest, install_dir, error))
    {
        CleanupInvalidPending(data_dir, install_dir, manifest);
        return {.status = PendingApplyStatus::InvalidCleaned,
                .version = manifest.version,
                .message = std::format("discarded invalid pending update: {}", error)};
    }
    return ApplyValidatedPending(data_dir, install_dir, manifest, schedule_fn);
}

} // namespace runtime
