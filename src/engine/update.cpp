#include "engine/update.h"

#include "base/fs.h"
#include "base/os.h"
#include "engine/diagnostics/build_info.h"
#include "platform/net/http_client.h"
#include <picosha2.h>

#include <algorithm>
#include <array>
#include <charconv>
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
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kMaxReleaseMetadataBytes = 256UZ * 1024UZ;
constexpr std::size_t kMaxChecksumBytes = 64UZ * 1024UZ;
constexpr std::size_t kMaxUpdateArchiveBytes = 128UZ * 1024UZ * 1024UZ;
constexpr std::size_t kSha256HexLength = 64UZ;
constexpr std::size_t kVersionParts = 4UZ;
constexpr std::size_t kMaxTagChars = 64UZ;

struct ParsedVersion
{
    std::array<std::uint32_t, kVersionParts> parts{};
    std::string prerelease;
};

[[nodiscard]] std::string_view StripTagPrefix(std::string_view version) noexcept
{
    if (version.starts_with('v') || version.starts_with('V'))
    {
        version.remove_prefix(1U);
    }
    return version;
}

[[nodiscard]] bool ParseUint(std::string_view text, std::uint32_t& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && ptr == text.data() + text.size();
}

[[nodiscard]] std::optional<ParsedVersion> ParseVersion(std::string_view text)
{
    text = StripTagPrefix(text);
    ParsedVersion out{};
    const std::size_t dash = text.find('-');
    std::string_view core = text.substr(0U, dash);
    if (dash != std::string_view::npos)
    {
        out.prerelease = std::string(text.substr(dash + 1U));
    }
    std::size_t index = 0U;
    while (!core.empty() && index < out.parts.size())
    {
        const std::size_t dot = core.find('.');
        const std::string_view part = core.substr(0U, dot);
        if (!ParseUint(part, out.parts[index]))
        {
            return std::nullopt;
        }
        ++index;
        if (dot == std::string_view::npos)
        {
            core = {};
            break;
        }
        core.remove_prefix(dot + 1U);
    }
    if (!core.empty())
    {
        return std::nullopt;
    }
    return out;
}

[[nodiscard]] bool IsLowerHex64(std::string_view text) noexcept
{
    return text.size() == kSha256HexLength &&
           std::ranges::all_of(text,
                               [](char c) noexcept
                               {
                                   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                                          (c >= 'A' && c <= 'F');
                               });
}

[[nodiscard]] std::string Lower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) noexcept
                           { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
    return out;
}

[[nodiscard]] std::string Sha256Hex(std::span<const std::byte> data)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(data.data());
    return picosha2::hash256_hex_string(begin, begin + data.size());
}

[[nodiscard]] bool ValidTag(std::string_view tag) noexcept
{
    if (tag.empty() || tag.size() > kMaxTagChars || !(tag.starts_with('v') || tag.starts_with('V')))
    {
        return false;
    }
    return std::ranges::all_of(tag,
                               [](char c) noexcept
                               {
                                   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                                          (c >= 'A' && c <= 'Z') || c == '.' || c == '-' ||
                                          c == '+';
                               });
}

[[nodiscard]] std::string ReleaseTagUrl(std::string_view tag, std::string_view file)
{
    return std::format("{}{}/{}", kUpdateReleaseDownloadBase, tag, file);
}
}

int CompareVersions(std::string_view lhs, std::string_view rhs) noexcept
{
    const auto left = ParseVersion(lhs);
    const auto right = ParseVersion(rhs);
    if (!left || !right)
    {
        return lhs.compare(rhs);
    }
    if (left->parts != right->parts)
    {
        return left->parts < right->parts ? -1 : 1;
    }
    if (left->prerelease == right->prerelease)
    {
        return 0;
    }
    if (left->prerelease.empty())
    {
        return 1;
    }
    if (right->prerelease.empty())
    {
        return -1;
    }
    return left->prerelease < right->prerelease ? -1 : 1;
}

std::size_t SkipWhitespace(std::string_view text, std::size_t pos) noexcept
{
    while (pos < text.size() &&
           (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r'))
    {
        ++pos;
    }
    return pos;
}

bool ParseLatestReleaseTag(std::string_view json, std::string& tag_out)
{
    constexpr std::string_view kKey = "\"tag_name\"";
    const std::size_t key = json.find(kKey);
    if (key == std::string_view::npos)
    {
        return false;
    }
    const std::size_t colon = SkipWhitespace(json, key + kKey.size());
    if (colon >= json.size() || json[colon] != ':')
    {
        return false;
    }
    const std::size_t quote = SkipWhitespace(json, colon + 1U);
    if (quote >= json.size() || json[quote] != '"')
    {
        return false;
    }
    const std::size_t start = quote + 1U;
    const std::size_t end = json.find('"', start);
    if (end == std::string_view::npos)
    {
        return false;
    }
    const std::string_view tag = json.substr(start, end - start);
    if (!ValidTag(tag))
    {
        return false;
    }
    tag_out = std::string(tag);
    return true;
}

bool ParseChecksumLine(std::string_view line, std::string_view asset, std::string& hash_out)
{
    const std::size_t first = line.find_first_not_of(" \t\r");
    if (first == std::string_view::npos || line[first] == '#')
    {
        return false;
    }
    const std::size_t hash_end = line.find_first_of(" \t", first);
    if (hash_end == std::string_view::npos)
    {
        return false;
    }
    const std::string_view hash = line.substr(first, hash_end - first);
    std::size_t name_start = line.find_first_not_of(" \t", hash_end);
    if (name_start == std::string_view::npos)
    {
        return false;
    }
    if (line[name_start] == '*')
    {
        ++name_start;
    }
    if (line.substr(name_start) != asset || !IsLowerHex64(hash))
    {
        return false;
    }
    hash_out = Lower(hash);
    return true;
}

bool ParseChecksumForAsset(std::string_view sums, std::string_view asset, std::string& hash_out)
{
    std::size_t pos = 0U;
    while (pos < sums.size())
    {
        const std::size_t end = sums.find('\n', pos);
        const std::string_view line =
            sums.substr(pos, end == std::string_view::npos ? sums.size() - pos : end - pos);
        pos = end == std::string_view::npos ? sums.size() : end + 1U;
        if (ParseChecksumLine(line, asset, hash_out))
        {
            return true;
        }
    }
    return false;
}

std::string UpdateTargetTriple()
{
#if CORE_PLATFORM_WINDOWS && CORE_ARCH_X64
    return "windows-x64";
#elif CORE_PLATFORM_MACOS && CORE_ARCH_ARM64
    return "macos-arm64";
#elif CORE_PLATFORM_MACOS && CORE_ARCH_X64
    return "macos-x64";
#elif CORE_PLATFORM_LINUX && CORE_ARCH_ARM64
    return "linux-arm64";
#elif CORE_PLATFORM_LINUX && CORE_ARCH_X64
    return "linux-x64";
#else
    return {};
#endif
}

std::string ReleaseAssetName(std::string_view version, std::string_view target)
{
    version = StripTagPrefix(version);
    const std::string_view extension = target.starts_with("windows") ? ".zip" : ".tar.gz";
    return std::format("bof3-enhanced-{}-{}{}", version, target, extension);
}

UpdateCheck CheckForUpdate(std::string_view current_version)
{
    UpdateCheck out{};
    out.current_version = current_version.empty() ? std::string(GetBuildInfo().version)
                                                  : std::string(current_version);
    const platform::net::HttpResult response =
        platform::net::HttpGet(kUpdateReleaseApiUrl, kMaxReleaseMetadataBytes);
    if (!response.ok)
    {
        out.error = response.error.empty() ? "release check failed" : response.error;
        return out;
    }
    const std::string_view body(reinterpret_cast<const char*>(response.body.data()),
                                response.body.size());
    if (!ParseLatestReleaseTag(body, out.tag))
    {
        out.error = "latest release response has no valid tag_name";
        return out;
    }
    out.latest_version = std::string(StripTagPrefix(out.tag));
    const std::string target = UpdateTargetTriple();
    if (target.empty())
    {
        out.error = "this platform has no release archive";
        return out;
    }
    out.asset_name = ReleaseAssetName(out.latest_version, target);
    out.asset_url = ReleaseTagUrl(out.tag, out.asset_name);
    out.checksum_url = ReleaseTagUrl(out.tag, "SHA256SUMS.txt");
    out.update_available = CompareVersions(out.latest_version, out.current_version) > 0;
    out.ok = true;
    return out;
}

namespace
{
UpdateDownload UpdateFailure(std::string message)
{
    return UpdateDownload{.ok = false, .path = {}, .message = std::move(message)};
}
}

namespace
{
std::optional<std::string> FetchExpectedChecksum(const UpdateCheck& check, std::string& error)
{
    const platform::net::HttpResult sums =
        platform::net::HttpGet(check.checksum_url, kMaxChecksumBytes);
    if (!sums.ok)
    {
        error = std::format("checksum download failed: {}", sums.error);
        return std::nullopt;
    }
    const std::string_view sums_text(reinterpret_cast<const char*>(sums.body.data()),
                                     sums.body.size());
    std::string expected_sha;
    if (!ParseChecksumForAsset(sums_text, check.asset_name, expected_sha))
    {
        error = std::format("SHA256SUMS has no digest for {}", check.asset_name);
        return std::nullopt;
    }
    return expected_sha;
}

std::optional<std::filesystem::path> StageArchive(const UpdateCheck& check,
                                                  std::span<const std::byte> body,
                                                  const std::filesystem::path& directory,
                                                  std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
    {
        error = "failed to create update directory";
        return std::nullopt;
    }
    std::filesystem::path target = directory / check.asset_name;
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(body.data()), body.size());
    if (!core::WriteFileAtomic(target, bytes, &error))
    {
        if (error.empty())
        {
            error = "failed to write update archive";
        }
        return std::nullopt;
    }
    return target;
}
}

UpdateDownload DownloadUpdate(const UpdateCheck& check, const std::filesystem::path& directory,
                              bool redownload_if_current)
{
    if (!check.ok)
    {
        return UpdateFailure(check.error.empty() ? "update check failed" : check.error);
    }
    const int comparison = CompareVersions(check.latest_version, check.current_version);
    if (comparison < 0)
    {
        return UpdateFailure(std::format("this build ({}) is newer than the latest release ({})",
                                         check.current_version, check.latest_version));
    }
    if (comparison == 0 && !redownload_if_current)
    {
        return UpdateFailure(std::format("already up to date ({})", check.current_version));
    }
    if (directory.empty())
    {
        return UpdateFailure("no update download directory");
    }
    std::string error;
    const auto expected_sha = FetchExpectedChecksum(check, error);
    if (!expected_sha)
    {
        return UpdateFailure(std::move(error));
    }
    const platform::net::HttpResult archive =
        platform::net::HttpGet(check.asset_url, kMaxUpdateArchiveBytes);
    if (!archive.ok)
    {
        return UpdateFailure(std::format("archive download failed: {}", archive.error));
    }
    if (Lower(Sha256Hex(archive.body)) != *expected_sha)
    {
        return UpdateFailure("downloaded archive failed SHA-256 verification");
    }
    auto target = StageArchive(check, archive.body, directory, error);
    if (!target)
    {
        return UpdateFailure(std::move(error));
    }
    return {.ok = true,
            .path = std::move(*target),
            .message = std::format("Downloaded {}", check.asset_name)};
}
} // namespace engine
