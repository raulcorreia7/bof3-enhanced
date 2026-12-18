#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace engine
{

inline constexpr std::string_view kUpdateReleaseApiUrl =
    "https://api.github.com/repos/raulcorreia7/bof3-enhanced/releases/latest";
inline constexpr std::string_view kUpdateReleaseDownloadBase =
    "https://github.com/raulcorreia7/bof3-enhanced/releases/download/";

struct UpdateCheck
{
    bool ok = false;
    bool update_available = false;
    std::string current_version;
    std::string latest_version;
    std::string tag;
    std::string asset_name;
    std::string asset_url;
    std::string checksum_url;
    std::string error;
};

struct UpdateDownload
{
    bool ok = false;
    std::filesystem::path path;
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

/// The release target triple for the running platform (linux-x64, macos-arm64, windows-x64).
[[nodiscard]] std::string UpdateTargetTriple();

/// Release archive name for a version (without leading v) and target triple.
[[nodiscard]] std::string ReleaseAssetName(std::string_view version, std::string_view target);

/// Fetch the latest release tag and compare it with the running build version.
[[nodiscard]] UpdateCheck CheckForUpdate(std::string_view current_version = {});

/// Download the release archive's SHA256SUMS and archive, verify the digest, and stage the
/// verified archive in `directory`.
[[nodiscard]] UpdateDownload DownloadUpdate(const UpdateCheck& check,
                                            const std::filesystem::path& directory,
                                            bool redownload_if_current = false);

} // namespace engine
