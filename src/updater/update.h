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

/// Compare dotted release versions; a missing leading v is accepted, a prerelease suffix sorts
/// below its corresponding final release.
[[nodiscard]] int CompareVersions(std::string_view lhs, std::string_view rhs) noexcept;

/// Extract the tag_name field from the GitHub "latest release" JSON document.
[[nodiscard]] bool ParseLatestReleaseTag(std::string_view json, std::string& tag_out);

/// Find the lowercase SHA-256 for one file name in a sha256sum-style SHA256SUMS document.
[[nodiscard]] bool ParseChecksumForAsset(std::string_view sums, std::string_view asset,
                                         std::string& hash_out);

/// Compare a SHA-256 hex digest against bytes (case-insensitive hex).
[[nodiscard]] bool VerifySHA256(std::span<const std::byte> data,
                                std::string_view expected_hex) noexcept;

/// Validate a source configuration, derive default official URLs and apply explicit opt-in for
/// custom HTTPS sources. Defaults stay inside the official GitHub release allowlist.
[[nodiscard]] bool ResolveUpdateSource(const UpdateSourceConfig& config, ResolvedUpdateSource& out,
                                       std::string& error);

/// True when url is allowed for the selected source policy (official GitHub allowlist or the
/// explicit user-configured HTTPS source policy).
[[nodiscard]] bool IsAllowedUpdateURL(std::string_view url, bool custom_source) noexcept;

/// The release target triple for the running platform (linux-x64, macos-arm64, windows-x64).
[[nodiscard]] std::string UpdateTargetTriple();

/// Release archive name for a version (without leading v) and target triple.
[[nodiscard]] std::string ReleaseAssetName(std::string_view version, std::string_view target);

/// The executable name shipped at the root of a release archive for this platform.
[[nodiscard]] std::string_view ReleaseExecutableName() noexcept;

/// Build a fetcher bound to the official GitHub allowlist or the explicit custom source policy.
[[nodiscard]] UpdateFetchFn MakeUpdateFetcher(bool custom_source);
/// Build a fetcher backed by an explicit transport instance.
[[nodiscard]] UpdateFetchFn MakeUpdateFetcher(const platform::net::ITransport& transport,
                                              bool custom_source);

/// Fetch the latest release tag and compare it with the running build version.
[[nodiscard]] UpdateCheck CheckForUpdate(std::string_view current_version = {});
[[nodiscard]] UpdateCheck CheckForUpdateWithSource(const UpdateSourceConfig& source,
                                                   std::string_view current_version = {});
[[nodiscard]] UpdateCheck CheckForUpdateWithFetcher(const UpdateFetchFn& fetch,
                                                    std::string_view current_version = {});
[[nodiscard]] UpdateCheck CheckForUpdateWithSourceAndFetcher(const UpdateSourceConfig& source,
                                                             const UpdateFetchFn& fetch,
                                                             std::string_view current_version = {});

/// Download the release archive's SHA256SUMS and archive, verify the digest, and stage the
/// verified archive in `directory`.
[[nodiscard]] UpdateDownload DownloadUpdate(const UpdateCheck& check,
                                            const std::filesystem::path& directory,
                                            bool redownload_if_current = false);
[[nodiscard]] UpdateDownload DownloadUpdateWithFetcher(const UpdateCheck& check,
                                                       const std::filesystem::path& directory,
                                                       bool redownload_if_current,
                                                       const UpdateFetchFn& fetch);

/// Safely extract a verified release archive into a fresh directory, rejecting traversal,
/// links and oversized payloads, and return the root containing the game executable.
[[nodiscard]] UpdateExtractResult ExtractUpdateArchive(const std::filesystem::path& archive_path,
                                                       const std::filesystem::path& dest_dir);

/// Safely extract a registered-content archive and strip a single top-level wrapper directory.
[[nodiscard]] UpdateExtractResult ExtractContentArchive(const std::filesystem::path& archive_path,
                                                        const std::filesystem::path& dest_dir);

/// Download, verify and extract an update into one fresh unique folder under `work_root`.
/// When `force_update` is true, re-downloads and SHA-256 verifies even when latest == current.
[[nodiscard]] UpdateStaged StageUpdate(const UpdateCheck& check,
                                       const std::filesystem::path& work_root,
                                       const UpdateFetchFn& fetch = {},
                                       const UpdateProgressFn& progress = {},
                                       bool force_update = false);

/// Returns true for supported release channels (stable, beta, dev, and legacy prerelease).
[[nodiscard]] bool IsValidUpdateChannel(std::string_view channel) noexcept;

/// Path to pending_update.toml inside `data_dir`.
[[nodiscard]] std::filesystem::path PendingUpdatePath(const std::filesystem::path& data_dir);

/// Atomically persist a validated pending next-launch update manifest to `data_dir`.
[[nodiscard]] bool WritePendingUpdate(const std::filesystem::path& data_dir,
                                      const PendingUpdateManifest& manifest,
                                      std::string& error_out);

/// Load pending_update.toml from `data_dir`. Returns false when missing or malformed.
[[nodiscard]] bool ReadPendingUpdate(const std::filesystem::path& data_dir,
                                     PendingUpdateManifest& out, std::string& error_out);

/// Remove pending_update.toml from `data_dir` if present.
[[nodiscard]] bool ClearPendingUpdate(const std::filesystem::path& data_dir,
                                      std::string* error_out = nullptr) noexcept;

/// Validate pending update manifest fields, staging/backup isolation, and executable integrity.
[[nodiscard]] bool ValidatePendingUpdate(const PendingUpdateManifest& manifest,
                                         const std::filesystem::path& install_dir,
                                         std::string& error_out);

/// Check for pending_update.toml at startup, validate staging integrity, and apply or schedule
/// the atomic swap. On validation failure, cleans up invalid staging, restores backup if needed,
/// and clears the marker file.
[[nodiscard]] PendingApplyResult
ApplyPendingUpdateIfPresent(const std::filesystem::path& data_dir,
                            const std::filesystem::path& install_dir,
                            const PendingScheduleFn& schedule_fn = {});

/// Normalized install and sibling staging/backup paths. The sibling paths stay outside the
/// install folder even when install_dir carries a trailing separator.
struct UpdateDirectories
{
    std::filesystem::path install_dir;
    std::filesystem::path staging_dir;
    std::filesystem::path backup_dir;
};

[[nodiscard]] UpdateDirectories ResolveUpdateDirectories(const std::filesystem::path& install_dir);

/// Prepare a merged install tree in `new_dir` (preserving user data) without touching
/// `install_dir`. The out-of-process helper commits it after the game exits.
[[nodiscard]] UpdateApplyResult PrepareStagedUpdate(const std::filesystem::path& install_dir,
                                                    const std::filesystem::path& payload_dir,
                                                    const std::filesystem::path& new_dir,
                                                    const std::filesystem::path& backup_dir);

[[nodiscard]] UpdateApplyResult CommitPreparedUpdate(const std::filesystem::path& install_dir,
                                                     const std::filesystem::path& new_dir,
                                                     const std::filesystem::path& backup_dir);

[[nodiscard]] UpdateApplyResult RollbackUpdate(const std::filesystem::path& install_dir,
                                               const std::filesystem::path& backup_dir);

/// Strip `+build` / `-g<hex>` suffixes so player-facing version labels never leak commit SHAs.
[[nodiscard]] std::string StripVersionBuildMetadata(std::string_view version);

/// Convert raw release notes into concise, player-facing highlights (Valve / Embark style),
/// removing checksums, commit hashes, PR tags, URLs, and internal build metadata.
[[nodiscard]] std::string FormatPlayerChangelog(std::string_view raw_notes,
                                                std::size_t max_chars = 0U);

/// Sets executable permission bits on Unix hosts; no-op on Windows.
void MarkExecutable(const std::filesystem::path& path);

} // namespace runtime
