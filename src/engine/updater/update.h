#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net
{
class ITransport;
}

namespace runtime
{

inline constexpr std::string_view kDefaultUpdateRepository = "raulcorreia7/bof3-enhanced";
inline constexpr std::string_view kDefaultUpdateChannel = "stable";
inline constexpr std::string_view kDefaultUpdateTarget = "auto";
inline constexpr std::string_view kPendingUpdateFileName = "pending_update.toml";
inline constexpr std::string_view kUpdateReleaseAPIUrl =
    "https://api.github.com/repos/raulcorreia7/bof3-enhanced/releases/latest";
inline constexpr std::string_view kUpdateReleaseDownloadBase =
    "https://github.com/raulcorreia7/bof3-enhanced/releases/download/";

struct UpdateSourceConfig
{
    std::string repository = std::string(kDefaultUpdateRepository);
    std::string channel = std::string(kDefaultUpdateChannel);
    std::string target = std::string(kDefaultUpdateTarget);
    std::string feed_url;
    std::string download_base;
    bool allow_custom = false;
};

struct ResolvedUpdateSource
{
    std::string repository;
    std::string channel;
    std::string target;
    std::string feed_url;
    std::string download_base;
    bool custom = false;
};

struct UpdateFetchResult
{
    bool ok = false;
    std::vector<std::byte> body;
    std::string error;
};

using UpdateFetchFn = std::function<UpdateFetchResult(std::string_view url, std::size_t max_bytes)>;

enum class UpdatePhase : std::uint8_t
{
    Idle = 0,
    Checking,
    Downloading,
    Verifying,
    Extracting,
    Applying,
    Ready,
    Failed,
};

using UpdateProgressFn = std::function<void(UpdatePhase)>;

struct UpdateCheck
{
    bool ok = false;
    bool update_available = false;
    bool custom_source = false;
    std::string current_version;
    std::string latest_version;
    std::string tag;
    std::string asset_name;
    std::string asset_url;
    std::string checksum_url;
    std::string release_title;
    std::string release_notes;
    std::size_t asset_size = 0U;
    std::string error;
};

struct UpdateDownload
{
    bool ok = false;
    std::filesystem::path path;
    std::string archive_sha256;
    std::string message;
};

struct UpdateStaged
{
    bool ok = false;
    std::string version;
    std::filesystem::path work_dir;
    std::filesystem::path archive_path;
    std::filesystem::path payload_dir;
    std::string archive_sha256;
    std::string message;
};

struct PendingUpdateManifest
{
    std::string version;
    std::string tag;
    std::filesystem::path staging_dir;
    std::filesystem::path backup_dir;
    std::string archive_sha256;
    bool apply_on_next_launch = false;
    bool forced = false;
    std::string channel = std::string(kDefaultUpdateChannel);
};

enum class PendingApplyStatus : std::uint8_t
{
    None = 0,
    Applied,
    Scheduled,
    InvalidCleaned,
    Failed,
};

struct PendingApplyResult
{
    PendingApplyStatus status = PendingApplyStatus::None;
    std::string version;
    std::string message;
};

using PendingScheduleFn =
    std::function<bool(const PendingUpdateManifest& manifest, std::string& error_out)>;

struct UpdateExtractResult
{
    bool ok = false;
    std::filesystem::path payload_dir;
    std::string message;
};

struct UpdateApplyResult
{
    bool ok = false;
    bool prepared = false;
    bool applied = false;
    bool needs_restart = false;
    std::filesystem::path new_dir;
    std::filesystem::path backup_dir;
    std::string message;
};

[[nodiscard]] int CompareVersions(std::string_view lhs, std::string_view rhs) noexcept;

[[nodiscard]] bool ParseLatestReleaseTag(std::string_view json, std::string& tag_out);

[[nodiscard]] bool ParseChecksumForAsset(std::string_view sums, std::string_view asset,
                                         std::string& hash_out);

[[nodiscard]] bool VerifySHA256(std::span<const std::byte> data,
                                std::string_view expected_hex) noexcept;

[[nodiscard]] bool ResolveUpdateSource(const UpdateSourceConfig& config, ResolvedUpdateSource& out,
                                       std::string& error);

[[nodiscard]] bool IsAllowedUpdateURL(std::string_view url, bool custom_source) noexcept;

[[nodiscard]] std::string UpdateTargetTriple();

[[nodiscard]] std::string ReleaseAssetName(std::string_view version, std::string_view target);

[[nodiscard]] bool IsGameModuleTag(std::string_view tag) noexcept;

[[nodiscard]] std::string_view StripGameModuleTagPrefix(std::string_view tag) noexcept;

[[nodiscard]] std::string DefaultGameModuleFileName();

[[nodiscard]] std::string GameModuleAssetName(std::string_view version, std::uint32_t abi_version,
                                              std::string_view target);

[[nodiscard]] std::string_view ReleaseExecutableName() noexcept;

[[nodiscard]] UpdateFetchFn MakeUpdateFetcher(bool custom_source);
[[nodiscard]] UpdateFetchFn MakeUpdateFetcher(const platform::net::ITransport& transport,
                                              bool custom_source);

[[nodiscard]] UpdateCheck CheckForUpdateWithFetcher(const UpdateFetchFn& fetch,
                                                    std::string_view current_version = {});
[[nodiscard]] UpdateCheck CheckForUpdateWithSourceAndFetcher(const UpdateSourceConfig& source,
                                                             const UpdateFetchFn& fetch,
                                                             std::string_view current_version = {});

[[nodiscard]] UpdateCheck
CheckForGameModuleUpdateWithFetcher(const UpdateFetchFn& fetch, std::uint32_t engine_abi_version,
                                    std::string_view current_module_version = {});

[[nodiscard]] UpdateCheck CheckForGameModuleUpdateWithSourceAndFetcher(
    const UpdateSourceConfig& source, const UpdateFetchFn& fetch, std::uint32_t engine_abi_version,
    std::string_view current_module_version = {});

[[nodiscard]] UpdateDownload DownloadUpdateWithFetcher(const UpdateCheck& check,
                                                       const std::filesystem::path& directory,
                                                       bool redownload_if_current,
                                                       const UpdateFetchFn& fetch);

[[nodiscard]] UpdateExtractResult ExtractUpdateArchive(const std::filesystem::path& archive_path,
                                                       const std::filesystem::path& dest_dir);

[[nodiscard]] UpdateExtractResult
ExtractGameModuleArchive(const std::filesystem::path& archive_path,
                         const std::filesystem::path& dest_dir,
                         std::string_view module_filename = {});

[[nodiscard]] UpdateExtractResult ExtractContentArchive(const std::filesystem::path& archive_path,
                                                        const std::filesystem::path& dest_dir);

[[nodiscard]] UpdateStaged StageUpdate(const UpdateCheck& check,
                                       const std::filesystem::path& work_root,
                                       const UpdateFetchFn& fetch = {},
                                       const UpdateProgressFn& progress = {},
                                       bool force_update = false);

[[nodiscard]] UpdateStaged
StageGameModuleUpdate(const UpdateCheck& check, const std::filesystem::path& work_root,
                      const UpdateFetchFn& fetch = {}, const UpdateProgressFn& progress = {},
                      bool force_update = false, std::string_view module_filename = {});

/// Validates a staged candidate game module binary before atomic installation beside the engine.
using GameModuleValidateFn =
    std::function<bool(const std::filesystem::path& candidate_module_path, std::string& error_out)>;

struct GameModuleHotfixResult
{
    bool ok = false;
    bool installed = false;
    std::string version;
    std::string archive_sha256;
    std::filesystem::path installed_module_path;
    std::filesystem::path backup_module_path;
    std::string message;
};

[[nodiscard]] bool InstallGameModuleFileAtomic(const std::filesystem::path& candidate_module_path,
                                               const std::filesystem::path& install_dir,
                                               std::string_view module_filename,
                                               const std::filesystem::path& notice_source_path,
                                               std::filesystem::path& backup_path_out,
                                               std::string& error_out);

[[nodiscard]] GameModuleHotfixResult InstallGameModuleArchive(
    const std::filesystem::path& archive_path, std::string_view expected_sha256,
    const std::filesystem::path& install_dir, const std::filesystem::path& work_root,
    const GameModuleValidateFn& validate_fn, std::string_view module_filename = {});

[[nodiscard]] GameModuleHotfixResult
InstallGameModuleHotfix(const UpdateCheck& check, const std::filesystem::path& install_dir,
                        const std::filesystem::path& work_root,
                        const GameModuleValidateFn& validate_fn, const UpdateFetchFn& fetch = {},
                        const UpdateProgressFn& progress = {}, bool force_update = false,
                        std::string_view module_filename = {});

[[nodiscard]] bool IsValidUpdateChannel(std::string_view channel) noexcept;

[[nodiscard]] std::filesystem::path PendingUpdatePath(const std::filesystem::path& data_dir);

[[nodiscard]] bool WritePendingUpdate(const std::filesystem::path& data_dir,
                                      const PendingUpdateManifest& manifest,
                                      std::string& error_out);

[[nodiscard]] bool ReadPendingUpdate(const std::filesystem::path& data_dir,
                                     PendingUpdateManifest& out, std::string& error_out);

[[nodiscard]] bool ClearPendingUpdate(const std::filesystem::path& data_dir,
                                      std::string* error_out = nullptr) noexcept;

[[nodiscard]] bool ValidatePendingUpdate(const PendingUpdateManifest& manifest,
                                         const std::filesystem::path& install_dir,
                                         std::string& error_out);

[[nodiscard]] PendingApplyResult
ApplyPendingUpdateIfPresent(const std::filesystem::path& data_dir,
                            const std::filesystem::path& install_dir,
                            const PendingScheduleFn& schedule_fn = {});

struct UpdateDirectories
{
    std::filesystem::path install_dir;
    std::filesystem::path staging_dir;
    std::filesystem::path backup_dir;
};

[[nodiscard]] UpdateDirectories ResolveUpdateDirectories(const std::filesystem::path& install_dir);

[[nodiscard]] UpdateApplyResult PrepareStagedUpdate(const std::filesystem::path& install_dir,
                                                    const std::filesystem::path& payload_dir,
                                                    const std::filesystem::path& new_dir,
                                                    const std::filesystem::path& backup_dir);

[[nodiscard]] UpdateApplyResult CommitPreparedUpdate(const std::filesystem::path& install_dir,
                                                     const std::filesystem::path& new_dir,
                                                     const std::filesystem::path& backup_dir);

[[nodiscard]] UpdateApplyResult RollbackUpdate(const std::filesystem::path& install_dir,
                                               const std::filesystem::path& backup_dir);

struct ReleaseHighlightSummary
{
    std::vector<std::string> highlights;
    std::string full_notes;
    bool has_more = false;
};

[[nodiscard]] std::string StripVersionBuildMetadata(std::string_view version);

[[nodiscard]] std::string FormatPlayerChangelog(std::string_view raw_notes,
                                                std::size_t max_chars = 0U);

[[nodiscard]] ReleaseHighlightSummary ExtractReleaseHighlights(std::string_view raw_notes,
                                                               std::size_t max_bullets = 3U,
                                                               std::size_t max_bullet_chars = 96U);

[[nodiscard]] std::string FormatUpdateSize(std::size_t bytes);

[[nodiscard]] std::string FormatUpdateProgressText(std::size_t downloaded_bytes,
                                                   std::size_t total_bytes, float fraction);

void MarkExecutable(const std::filesystem::path& path);

} // namespace runtime
