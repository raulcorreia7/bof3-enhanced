#include "engine/updater/update.h"

#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/json/json.h"
#include "engine/core/math/sha256.h"
#include "engine/core/text/semver.h"
#include "engine/core/text/strings.h"
#include "engine/core/text/utf8.h"
#include "engine/platform/net/http_client.h"
#include "engine/platform/net/transport.h"
#include "engine/platform/os/os.h"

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

namespace runtime
{
namespace
{
constexpr std::size_t kMaxReleaseMetadataBytes = 256UZ * 1024UZ;
constexpr std::size_t kMaxChecksumBytes = 64UZ * 1024UZ;
constexpr std::size_t kMaxUpdateArchiveBytes = 128UZ * 1024UZ * 1024UZ;
constexpr std::size_t kSHA256HexLength = 64UZ;
constexpr std::size_t kMaxTagChars = 64UZ;
constexpr std::size_t kMaxAssetNameChars = 160U;

constexpr core::SemVerParseOptions kUpdaterSemVerParse{
    .allow_v_prefix = true,
    .allow_uppercase_v = true,
    .allow_leading_zeros = true,
    .allow_empty_prerelease = true,
    .min_parts = 1U,
    .max_parts = 4U,
};
constexpr core::SemVerCompareOptions kUpdaterSemVerCompare{
    .case_insensitive_prerelease = true,
};

[[nodiscard]] std::string_view StripTagPrefix(std::string_view version) noexcept
{
    if (version.starts_with('v') || version.starts_with('V'))
    {
        version.remove_prefix(1U);
    }
    return version;
}

[[nodiscard]] bool SafeAssetFileName(std::string_view name) noexcept
{
    return !name.empty() && name.size() <= kMaxAssetNameChars &&
           name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos &&
           name.find(':') == std::string_view::npos && name.find("..") == std::string_view::npos &&
           std::ranges::none_of(name, [](char c) noexcept
                                { return c == '\0' || c == '\n' || c == '\r'; });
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

[[nodiscard]] std::string ReleaseTagURL(std::string_view download_base, std::string_view tag,
                                        std::string_view file)
{
    return std::format("{}{}/{}", download_base, tag, file);
}

[[nodiscard]] std::optional<std::string_view> JSONStringField(const core::json::Value& object,
                                                              std::string_view key) noexcept
{
    const core::json::Value* field = object.Find(key);
    return field != nullptr ? field->AsString() : std::nullopt;
}

[[nodiscard]] bool JSONBoolField(const core::json::Value& object, std::string_view key) noexcept
{
    const core::json::Value* field = object.Find(key);
    return field != nullptr && field->AsBool().value_or(false);
}

void ParseAssetMetadata(const core::json::Value& release, UpdateCheck& out)
{
    const core::json::Value* assets_val = release.Find("assets");
    const auto* assets = assets_val != nullptr ? assets_val->AsArray() : nullptr;
    if (assets == nullptr)
    {
        return;
    }
    for (const core::json::Value& asset : *assets)
    {
        const auto name = JSONStringField(asset, "name");
        if (!name || *name != out.asset_name)
        {
            continue;
        }
        const core::json::Value* size_val = asset.Find("size");
        if (const auto size = size_val != nullptr ? size_val->AsU64() : std::nullopt)
        {
            out.asset_size = static_cast<std::size_t>(*size);
            return;
        }
    }
}

void ParseReleaseMetadata(const core::json::Value& release, UpdateCheck& out)
{
    if (const auto title = JSONStringField(release, "name"))
    {
        out.release_title = std::string(*title);
    }
    if (const auto notes = JSONStringField(release, "body"))
    {
        out.release_notes = std::string(*notes);
    }
    ParseAssetMetadata(release, out);
}

[[nodiscard]] bool SafeRepositoryComponent(std::string_view part) noexcept
{
    if (part.empty() || part == "." || part == ".." || part.front() == '-' || part.back() == '-')
    {
        return false;
    }
    return std::ranges::all_of(part,
                               [](char c) noexcept
                               {
                                   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                          (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                                          c == '.';
                               });
}

[[nodiscard]] bool ValidRepository(std::string_view repository) noexcept
{
    const std::size_t slash = repository.find('/');
    if (slash == std::string_view::npos || slash == 0U || slash + 1U >= repository.size() ||
        repository.find('/', slash + 1U) != std::string_view::npos)
    {
        return false;
    }
    return SafeRepositoryComponent(repository.substr(0U, slash)) &&
           SafeRepositoryComponent(repository.substr(slash + 1U));
}

[[nodiscard]] bool KnownUpdateTarget(std::string_view target) noexcept
{
    constexpr std::array<std::string_view, 5> kTargets = {"linux-x64", "linux-arm64", "macos-x64",
                                                          "macos-arm64", "windows-x64"};
    return std::ranges::find(std::span<const std::string_view>(kTargets), target) !=
           std::span<const std::string_view>(kTargets).end();
}

[[nodiscard]] std::string DefaultFeedURL(std::string_view repository, std::string_view channel)
{
    if (channel == "prerelease" || channel == "beta" || channel == "dev")
    {
        return std::format("https://api.github.com/repos/{}/releases?per_page=10", repository);
    }
    return std::format("https://api.github.com/repos/{}/releases/latest", repository);
}

[[nodiscard]] const core::json::Value* SelectReleaseObject(const core::json::Value& root,
                                                           std::string_view channel) noexcept
{
    if (root.IsObject())
    {
        return JSONBoolField(root, "draft") ? nullptr : &root;
    }
    const auto* arr = root.AsArray();
    if (arr == nullptr)
    {
        return nullptr;
    }
    const core::json::Value* best = nullptr;
    std::string_view best_tag;
    for (const core::json::Value& obj : *arr)
    {
        if (!obj.IsObject() || JSONBoolField(obj, "draft"))
        {
            continue;
        }
        if (channel == "stable" && JSONBoolField(obj, "prerelease"))
        {
            continue;
        }
        const auto tag = JSONStringField(obj, "tag_name");
        if (!tag || !ValidTag(*tag))
        {
            continue;
        }
        if (best == nullptr || CompareVersions(*tag, best_tag) > 0)
        {
            best = &obj;
            best_tag = *tag;
        }
    }
    return best;
}

[[nodiscard]] std::string DefaultAtomFeedURL(std::string_view repository)
{
    return std::format("https://github.com/{}/releases.atom", repository);
}

[[nodiscard]] std::string DefaultDownloadBase(std::string_view repository)
{
    return std::format("https://github.com/{}/releases/download/", repository);
}

[[nodiscard]] std::string UnescapeBasicXml(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        if (text[i] == '&')
        {
            const std::string_view tail = text.substr(i);
            if (tail.starts_with("&amp;"))
            {
                out.push_back('&');
                i += 4U;
                continue;
            }
            if (tail.starts_with("&lt;"))
            {
                out.push_back('<');
                i += 3U;
                continue;
            }
            if (tail.starts_with("&gt;"))
            {
                out.push_back('>');
                i += 3U;
                continue;
            }
            if (tail.starts_with("&quot;"))
            {
                out.push_back('"');
                i += 5U;
                continue;
            }
            if (tail.starts_with("&#39;") || tail.starts_with("&apos;"))
            {
                out.push_back('\'');
                i += tail.starts_with("&#39;") ? 4U : 5U;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

[[nodiscard]] std::optional<std::string_view> ExtractXmlElement(std::string_view block,
                                                                std::string_view open_tag,
                                                                std::string_view close_tag) noexcept
{
    const std::size_t start = block.find(open_tag);
    if (start == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::size_t content = start + open_tag.size();
    const std::size_t end = block.find(close_tag, content);
    if (end == std::string_view::npos)
    {
        return std::nullopt;
    }
    return core::string::TrimAscii(block.substr(content, end - content));
}

[[nodiscard]] std::optional<std::string_view> ExtractAtomEntryTag(std::string_view entry) noexcept
{
    constexpr std::string_view kTagMarker = "/releases/tag/";
    if (const std::size_t marker = entry.find(kTagMarker); marker != std::string_view::npos)
    {
        const std::size_t start = marker + kTagMarker.size();
        const std::size_t end = entry.find_first_of("\"'<>?# \t\r\n", start);
        const std::string_view tag =
            entry.substr(start, end == std::string_view::npos ? entry.size() - start : end - start);
        if (ValidTag(tag))
        {
            return tag;
        }
    }
    if (const auto id = ExtractXmlElement(entry, "<id>", "</id>"))
    {
        const std::size_t slash = id->rfind('/');
        if (slash != std::string_view::npos && slash + 1U < id->size())
        {
            const std::string_view tag = id->substr(slash + 1U);
            if (ValidTag(tag))
            {
                return tag;
            }
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool ParseReleasesAtom(std::string_view xml, std::string_view channel,
                                     std::string& tag_out, std::string& title_out)
{
    constexpr std::size_t kMaxAtomEntries = 64U;
    std::string best_tag;
    std::string best_title;
    std::size_t pos = 0U;
    for (std::size_t count = 0U; count < kMaxAtomEntries; ++count)
    {
        const std::size_t start = xml.find("<entry>", pos);
        if (start == std::string_view::npos)
        {
            break;
        }
        const std::size_t end = xml.find("</entry>", start + 7U);
        if (end == std::string_view::npos)
        {
            break;
        }
        const std::string_view entry = xml.substr(start + 7U, end - (start + 7U));
        pos = end + 8U;

        const auto tag = ExtractAtomEntryTag(entry);
        if (!tag)
        {
            continue;
        }
        const auto parsed_ver = core::ParseSemVer(*tag, kUpdaterSemVerParse);
        if (!parsed_ver)
        {
            continue;
        }
        const bool is_prerelease = !parsed_ver->prerelease.empty();
        if (channel == "stable" && is_prerelease)
        {
            continue;
        }
        if (best_tag.empty() || CompareVersions(*tag, best_tag) > 0)
        {
            const auto raw_title = ExtractXmlElement(entry, "<title>", "</title>");
            best_tag = std::string(*tag);
            best_title = raw_title ? UnescapeBasicXml(*raw_title) : std::string{};
        }
    }
    if (!best_tag.empty())
    {
        tag_out = std::move(best_tag);
        title_out = std::move(best_title);
        return true;
    }
    return false;
}

[[nodiscard]] bool PopulateCheckFromTag(const ResolvedUpdateSource& resolved, std::string_view tag,
                                        UpdateCheck& out)
{
    out.tag = std::string(tag);
    out.latest_version = std::string(StripTagPrefix(out.tag));
    out.custom_source = resolved.custom;
    out.asset_name = ReleaseAssetName(out.latest_version, resolved.target);
    out.asset_url = ReleaseTagURL(resolved.download_base, out.tag, out.asset_name);
    out.checksum_url = ReleaseTagURL(resolved.download_base, out.tag, "SHA256SUMS.txt");
    if (!IsAllowedUpdateURL(out.asset_url, resolved.custom) ||
        !IsAllowedUpdateURL(out.checksum_url, resolved.custom))
    {
        out.error = resolved.custom ? "release asset URL is not a valid HTTPS source"
                                    : "release asset URL is outside the HTTPS allowlist";
        return false;
    }
    out.update_available = CompareVersions(out.latest_version, out.current_version) > 0;
    out.ok = true;
    return true;
}

[[nodiscard]] bool TryCheckReleasesAtomFallback(const ResolvedUpdateSource& resolved,
                                                const UpdateFetchFn& active_fetch, UpdateCheck& out)
{
    if (resolved.feed_url != DefaultFeedURL(resolved.repository, resolved.channel))
    {
        return false;
    }
    const std::string atom_url = DefaultAtomFeedURL(resolved.repository);
    if (!IsAllowedUpdateURL(atom_url, resolved.custom))
    {
        return false;
    }
    const UpdateFetchResult atom_resp = active_fetch(atom_url, kMaxReleaseMetadataBytes);
    if (!atom_resp.ok)
    {
        return false;
    }
    const std::string_view xml(reinterpret_cast<const char*>(atom_resp.body.data()),
                               atom_resp.body.size());
    std::string tag;
    std::string title;
    if (!ParseReleasesAtom(xml, resolved.channel, tag, title))
    {
        return false;
    }
    if (!PopulateCheckFromTag(resolved, tag, out))
    {
        return false;
    }
    out.release_title = std::move(title);
    return true;
}

} // namespace

bool VerifySHA256(std::span<const std::byte> data, std::string_view expected_hex) noexcept
{
    if (!core::string::IsHexDigest(expected_hex, kSHA256HexLength, true))
    {
        return false;
    }
    return core::hash::Sha256::Hex(data) == core::string::LowerAscii(expected_hex);
}

int CompareVersions(std::string_view lhs, std::string_view rhs) noexcept
{
    const auto left = core::ParseSemVer(lhs, kUpdaterSemVerParse);
    const auto right = core::ParseSemVer(rhs, kUpdaterSemVerParse);
    if (!left || !right)
    {
        return lhs.compare(rhs);
    }
    return core::CompareSemVer(*left, *right, kUpdaterSemVerCompare);
}

bool ParseLatestReleaseTag(std::string_view json, std::string& tag_out)
{
    const auto parsed = core::json::Parse(json);
    if (!parsed)
    {
        return false;
    }
    const auto tag = JSONStringField(*parsed, "tag_name");
    if (!tag || !ValidTag(*tag))
    {
        return false;
    }
    tag_out = std::string(*tag);
    return true;
}

namespace
{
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
    if (line.substr(name_start) != asset ||
        !core::string::IsHexDigest(hash, kSHA256HexLength, true))
    {
        return false;
    }
    hash_out = core::string::LowerAscii(hash);
    return true;
}
} // namespace

bool ParseChecksumForAsset(std::string_view sums, std::string_view asset, std::string& hash_out)
{
    std::size_t pos = 0U;
    while (pos < sums.size())
    {
        const std::size_t end = sums.find('\n', pos);
        std::string_view line =
            sums.substr(pos, end == std::string_view::npos ? sums.size() - pos : end - pos);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1U);
        }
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
    return std::string(core::kPlatformTriple);
}

std::string ReleaseAssetName(std::string_view version, std::string_view target)
{
    version = StripTagPrefix(version);
    const std::string_view extension = target.starts_with("windows") ? ".zip" : ".tar.gz";
    return std::format("bof3-enhanced-{}-{}{}", version, target, extension);
}

std::string_view ReleaseExecutableName() noexcept
{
    return core::kPlatformWindows ? "bof3-enhanced.exe" : "bof3-enhanced";
}

UpdateFetchFn MakeUpdateFetcher(bool custom_source)
{
    const char* override_curl = core::os::GetEnv("BOF3_CURL");
    if (override_curl != nullptr && override_curl[0] != '\0')
    {
        const platform::net::URLPolicy policy = custom_source
                                                    ? platform::net::URLPolicy::UserConfigured
                                                    : platform::net::URLPolicy::ReleaseOnly;
        return [policy](std::string_view url, std::size_t max_bytes)
        {
            platform::net::HTTPResult response = platform::net::HTTPGet(url, max_bytes, policy);
            return UpdateFetchResult{.ok = response.ok,
                                     .body = std::move(response.body),
                                     .error = std::move(response.error)};
        };
    }
    return MakeUpdateFetcher(platform::net::DefaultTransport(), custom_source);
}

UpdateFetchFn MakeUpdateFetcher(const platform::net::ITransport& transport, bool custom_source)
{
    const platform::net::TransferPolicy policy = custom_source
                                                     ? platform::net::TransferPolicy::UserConfigured
                                                     : platform::net::TransferPolicy::ReleaseOnly;
    return [&transport, policy](std::string_view url, std::size_t max_bytes)
    {
        platform::net::TransferResult response = transport.Fetch(url, max_bytes, policy);
        return UpdateFetchResult{.ok = response.ok,
                                 .body = std::move(response.body),
                                 .error = std::move(response.error)};
    };
}

bool IsAllowedUpdateURL(std::string_view url, bool custom_source) noexcept
{
    const platform::net::TransferPolicy policy = custom_source
                                                     ? platform::net::TransferPolicy::UserConfigured
                                                     : platform::net::TransferPolicy::ReleaseOnly;
    return platform::net::IsAllowedTransferUri(url, policy);
}

namespace
{
[[nodiscard]] bool ResolveUpdateRepository(const UpdateSourceConfig& config,
                                           std::string& repository, std::string& error)
{
    repository = config.repository.empty()
                     ? std::string(kDefaultUpdateRepository)
                     : std::string(core::string::TrimAscii(config.repository));
    if (!ValidRepository(repository))
    {
        error =
            std::format(R"(update repository "{}" is not a valid owner/name value)", repository);
        return false;
    }
    return true;
}

[[nodiscard]] bool ResolveUpdateChannel(const UpdateSourceConfig& config, std::string& channel,
                                        std::string& error)
{
    channel = config.channel.empty() ? std::string(kDefaultUpdateChannel)
                                     : std::string(core::string::TrimAscii(config.channel));
    channel = core::string::LowerAscii(channel);
    if (!IsValidUpdateChannel(channel))
    {
        error = std::format(
            R"(update channel "{}" must be "stable", "beta", "dev", or "prerelease")", channel);
        return false;
    }
    return true;
}

[[nodiscard]] bool ResolveUpdateTarget(const UpdateSourceConfig& config, std::string& target,
                                       std::string& error)
{
    const std::string configured_target = config.target.empty()
                                              ? std::string(kDefaultUpdateTarget)
                                              : std::string(core::string::TrimAscii(config.target));
    if (core::string::LowerAscii(configured_target) == "auto")
    {
        target = UpdateTargetTriple();
    }
    else
    {
        target = core::string::LowerAscii(configured_target);
        if (!KnownUpdateTarget(target))
        {
            error = std::format(R"(update target "{}" is not a supported release target)",
                                configured_target);
            return false;
        }
        const std::string current = UpdateTargetTriple();
        if (target != current)
        {
            error = std::format(R"(update target "{}" does not match this build target "{}")",
                                configured_target, current);
            return false;
        }
    }
    if (target.empty())
    {
        error = "this platform has no release archive target";
        return false;
    }
    return true;
}

[[nodiscard]] bool ResolveUpdateUrls(const UpdateSourceConfig& config,
                                     const std::string& default_feed,
                                     const std::string& default_base, std::string& feed_url,
                                     std::string& download_base, std::string& error)
{
    feed_url = core::string::TrimAscii(config.feed_url);
    if (feed_url.empty())
    {
        feed_url = default_feed;
    }
    download_base = core::string::TrimAscii(config.download_base);
    if (download_base.empty())
    {
        download_base = default_base;
    }
    if (download_base.find_first_of("?#") != std::string::npos)
    {
        error = "update download base cannot contain a query or fragment";
        return false;
    }
    if (!download_base.ends_with('/'))
    {
        download_base.push_back('/');
    }
    return true;
}

[[nodiscard]] bool ValidateUpdateSourcePolicy(const UpdateSourceConfig& config, bool custom,
                                              std::string_view feed_url,
                                              std::string_view download_base, std::string& error)
{
    if (custom && !config.allow_custom)
    {
        error = "custom update sources require updates.allow_custom_source = true";
        return false;
    }
    if (!IsAllowedUpdateURL(feed_url, custom))
    {
        error = custom ? "update feed URL must be a valid HTTPS source"
                       : "update feed URL is outside the GitHub release allowlist";
        return false;
    }
    if (!IsAllowedUpdateURL(download_base, custom))
    {
        error = custom ? "update download base must be a valid HTTPS source"
                       : "update download base is outside the GitHub release allowlist";
        return false;
    }
    return true;
}
} // namespace

bool ResolveUpdateSource(const UpdateSourceConfig& config, ResolvedUpdateSource& out,
                         std::string& error)
{
    out = {};
    error.clear();
    std::string repository;
    std::string channel;
    std::string target;
    if (!ResolveUpdateRepository(config, repository, error) ||
        !ResolveUpdateChannel(config, channel, error) ||
        !ResolveUpdateTarget(config, target, error))
    {
        return false;
    }
    const std::string default_feed = DefaultFeedURL(repository, channel);
    const std::string default_base = DefaultDownloadBase(repository);
    std::string feed_url;
    std::string download_base;
    if (!ResolveUpdateUrls(config, default_feed, default_base, feed_url, download_base, error))
    {
        return false;
    }
    const bool custom = repository != kDefaultUpdateRepository || feed_url != default_feed ||
                        download_base != default_base;
    if (!ValidateUpdateSourcePolicy(config, custom, feed_url, download_base, error))
    {
        return false;
    }
    out.repository = std::move(repository);
    out.channel = std::move(channel);
    out.target = std::move(target);
    out.feed_url = std::move(feed_url);
    out.download_base = std::move(download_base);
    out.custom = custom;
    return true;
}

UpdateCheck CheckForUpdateWithSourceAndFetcher(const UpdateSourceConfig& source,
                                               const UpdateFetchFn& fetch,
                                               std::string_view current_version)
{
    UpdateCheck out{};
    out.current_version = current_version.empty() ? std::string(core::GetBuildInfo().version)
                                                  : std::string(current_version);
    ResolvedUpdateSource resolved;
    std::string source_error;
    if (!ResolveUpdateSource(source, resolved, source_error))
    {
        out.error = std::move(source_error);
        return out;
    }
    const UpdateFetchFn active_fetch = fetch ? fetch : MakeUpdateFetcher(resolved.custom);
    if (!active_fetch)
    {
        out.error = "update check has no transport";
        return out;
    }
    const UpdateFetchResult response = active_fetch(resolved.feed_url, kMaxReleaseMetadataBytes);
    if (!response.ok)
    {
        if (TryCheckReleasesAtomFallback(resolved, active_fetch, out))
        {
            return out;
        }
        out.error = response.error.empty() ? "release check failed" : response.error;
        return out;
    }
    const std::string_view raw_body(reinterpret_cast<const char*>(response.body.data()),
                                    response.body.size());
    const auto parsed = core::json::Parse(raw_body);
    const core::json::Value* release =
        parsed ? SelectReleaseObject(*parsed, resolved.channel) : nullptr;
    const auto tag = release != nullptr ? JSONStringField(*release, "tag_name") : std::nullopt;
    if (!tag || !ValidTag(*tag))
    {
        out.error = "latest release response has no valid tag_name";
        return out;
    }
    if (!PopulateCheckFromTag(resolved, *tag, out))
    {
        return out;
    }
    ParseReleaseMetadata(*release, out);
    return out;
}

UpdateCheck CheckForUpdateWithFetcher(const UpdateFetchFn& fetch, std::string_view current_version)
{
    return CheckForUpdateWithSourceAndFetcher(UpdateSourceConfig{}, fetch, current_version);
}

bool IsValidUpdateChannel(std::string_view channel) noexcept
{
    constexpr std::array<std::string_view, 4> kChannels = {"stable", "beta", "dev", "prerelease"};
    const auto span = std::span<const std::string_view>(kChannels);
    return std::ranges::find(span, channel) != span.end();
}

namespace
{
UpdateDownload UpdateFailure(std::string message)
{
    return UpdateDownload{
        .ok = false, .path = {}, .archive_sha256 = {}, .message = std::move(message)};
}

std::optional<std::string> FetchExpectedChecksum(const UpdateCheck& check,
                                                 const UpdateFetchFn& fetch, std::string& error)
{
    const UpdateFetchResult sums = fetch(check.checksum_url, kMaxChecksumBytes);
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

std::optional<UpdateFetchResult> FetchArchive(const UpdateCheck& check, const UpdateFetchFn& fetch,
                                              std::string& error)
{
    UpdateFetchResult archive = fetch(check.asset_url, kMaxUpdateArchiveBytes);
    if (!archive.ok)
    {
        error = std::format("archive download failed: {}", archive.error);
        return std::nullopt;
    }
    if (check.asset_size > 0U && archive.body.size() != check.asset_size)
    {
        error = std::format("archive size mismatch (expected {} bytes, got {})", check.asset_size,
                            archive.body.size());
        return std::nullopt;
    }
    return archive;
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
    if (!core::fs::WriteFileAtomic(target, bytes, &error))
    {
        if (error.empty())
        {
            error = "failed to write update archive";
        }
        return std::nullopt;
    }
    return target;
}

std::optional<std::string> DownloadRequestError(const UpdateCheck& check,
                                                const std::filesystem::path& directory,
                                                bool redownload_if_current)
{
    if (!check.ok)
    {
        return check.error.empty() ? std::string("update check failed") : check.error;
    }
    const int comparison = CompareVersions(check.latest_version, check.current_version);
    if (comparison < 0)
    {
        return std::format("this build ({}) is newer than the latest release ({})",
                           check.current_version, check.latest_version);
    }
    if (comparison == 0 && !redownload_if_current)
    {
        return std::format("already up to date ({})", check.current_version);
    }
    if (directory.empty())
    {
        return "no update download directory";
    }
    if (!SafeAssetFileName(check.asset_name) ||
        !IsAllowedUpdateURL(check.asset_url, check.custom_source) ||
        !IsAllowedUpdateURL(check.checksum_url, check.custom_source))
    {
        return "update URL or asset name is outside the HTTPS allowlist";
    }
    return std::nullopt;
}

struct VerifiedArchive
{
    std::vector<std::byte> body;
    std::string sha256;
};

std::optional<VerifiedArchive> FetchVerifiedArchive(const UpdateCheck& check,
                                                    const UpdateFetchFn& fetch,
                                                    const UpdateProgressFn& progress,
                                                    std::string& error)
{
    if (progress)
    {
        progress(UpdatePhase::Downloading);
    }
    const auto expected_sha = FetchExpectedChecksum(check, fetch, error);
    if (!expected_sha)
    {
        return std::nullopt;
    }
    auto archive = FetchArchive(check, fetch, error);
    if (!archive)
    {
        return std::nullopt;
    }
    if (progress)
    {
        progress(UpdatePhase::Verifying);
    }
    if (core::hash::Sha256::Hex(archive->body) != *expected_sha)
    {
        error = "downloaded archive failed SHA-256 verification";
        return std::nullopt;
    }
    return VerifiedArchive{.body = std::move(archive->body), .sha256 = *expected_sha};
}

UpdateDownload DownloadUpdateImpl(const UpdateCheck& check, const std::filesystem::path& directory,
                                  bool redownload_if_current, const UpdateFetchFn& fetch,
                                  const UpdateProgressFn& progress)
{
    if (!fetch)
    {
        return UpdateFailure("update download has no transport");
    }
    if (const auto request_error = DownloadRequestError(check, directory, redownload_if_current))
    {
        return UpdateFailure(*request_error);
    }
    std::string error;
    auto verified = FetchVerifiedArchive(check, fetch, progress, error);
    if (!verified)
    {
        return UpdateFailure(std::move(error));
    }
    auto target = StageArchive(check, verified->body, directory, error);
    if (!target)
    {
        return UpdateFailure(std::move(error));
    }
    return {.ok = true,
            .path = std::move(*target),
            .archive_sha256 = std::move(verified->sha256),
            .message = std::format("Downloaded {}", check.asset_name)};
}
} // namespace

UpdateDownload DownloadUpdateWithFetcher(const UpdateCheck& check,
                                         const std::filesystem::path& directory,
                                         bool redownload_if_current, const UpdateFetchFn& fetch)
{
    return DownloadUpdateImpl(check, directory, redownload_if_current, fetch, {});
}

namespace
{
UpdateStaged StageFailure(const UpdateCheck& check, const UpdateProgressFn& progress,
                          std::string message, const std::filesystem::path& staged_dir = {})
{
    if (!staged_dir.empty())
    {
        core::os::RemoveDirectoryQuietly(staged_dir);
    }
    if (progress)
    {
        progress(UpdatePhase::Failed);
    }
    return UpdateStaged{.ok = false,
                        .version = check.latest_version,
                        .work_dir = {},
                        .archive_path = {},
                        .payload_dir = {},
                        .archive_sha256 = {},
                        .message = std::move(message)};
}

[[nodiscard]] std::optional<std::filesystem::path>
CreateUpdateStagingDirectory(const std::filesystem::path& work_root, std::string& error)
{
    std::filesystem::path staged_dir;
    if (!core::os::CreateUniqueDirectory(work_root, "bof3-update-", staged_dir, &error))
    {
        if (error.empty())
        {
            error = "could not create the update staging folder";
        }
        return std::nullopt;
    }
    return staged_dir;
}

UpdateStaged StagedUpdateSuccess(const UpdateCheck& check, const std::filesystem::path& staged_dir,
                                 const std::filesystem::path& archive_path,
                                 const std::filesystem::path& payload_dir,
                                 std::string archive_sha256)
{
    return UpdateStaged{.ok = true,
                        .version = check.latest_version,
                        .work_dir = staged_dir,
                        .archive_path = archive_path,
                        .payload_dir = payload_dir,
                        .archive_sha256 = std::move(archive_sha256),
                        .message = std::format("Update {} staged", check.latest_version)};
}
} // namespace

UpdateStaged StageUpdate(const UpdateCheck& check, const std::filesystem::path& work_root,
                         const UpdateFetchFn& fetch, const UpdateProgressFn& progress,
                         bool force_update)
{
    const UpdateFetchFn active_fetch = fetch ? fetch : MakeUpdateFetcher(check.custom_source);
    const bool allow_current = force_update && check.ok &&
                               CompareVersions(check.latest_version, check.current_version) == 0;
    if (!check.update_available && !allow_current)
    {
        return StageFailure(check, progress,
                            check.ok ? "already up to date" : "update check did not succeed");
    }
    if (work_root.empty())
    {
        return StageFailure(check, progress, "no update staging directory");
    }
    std::string dir_error;
    const auto staged_dir = CreateUpdateStagingDirectory(work_root, dir_error);
    if (!staged_dir)
    {
        return StageFailure(check, progress, std::move(dir_error));
    }
    const UpdateDownload download =
        DownloadUpdateImpl(check, *staged_dir, true, active_fetch, progress);
    if (!download.ok)
    {
        return StageFailure(check, progress, download.message, *staged_dir);
    }
    if (progress)
    {
        progress(UpdatePhase::Extracting);
    }
    const std::filesystem::path extract_dir = *staged_dir / "extracted";
    const UpdateExtractResult extracted = ExtractUpdateArchive(download.path, extract_dir);
    if (!extracted.ok)
    {
        return StageFailure(check, progress, extracted.message, *staged_dir);
    }
    if (progress)
    {
        progress(UpdatePhase::Ready);
    }
    return StagedUpdateSuccess(check, *staged_dir, download.path, extracted.payload_dir,
                               download.archive_sha256);
}

namespace
{
constexpr std::size_t kMinPrTagLen = 4U;
constexpr std::size_t kMinHexTokenLen = 7U;
constexpr std::size_t kEllipsisLen = 3U;
constexpr std::size_t kPrTagPrefixLen = 2U;
constexpr std::size_t kPrTagAffixLen = 3U;

[[nodiscard]] bool IsHexChar(char ch) noexcept
{
    return core::string::IsAsciiHex(ch);
}

[[nodiscard]] bool IsAsciiDigit(char ch) noexcept
{
    return core::string::IsAsciiDigit(ch);
}

[[nodiscard]] bool LooksLikeHexToken(std::string_view token, std::size_t min_len) noexcept
{
    return token.size() >= min_len && std::ranges::all_of(token, IsHexChar);
}

[[nodiscard]] std::string_view TrimLeadingSpace(std::string_view text) noexcept
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    {
        text.remove_prefix(1U);
    }
    return text;
}

[[nodiscard]] std::string_view TrimTokenAffixes(std::string_view tok) noexcept
{
    while (!tok.empty() && (tok.front() == '`' || tok.front() == '(' || tok.front() == '['))
    {
        tok.remove_prefix(1U);
    }
    while (!tok.empty() && (tok.back() == '`' || tok.back() == ')' || tok.back() == ']' ||
                            tok.back() == ',' || tok.back() == '.'))
    {
        tok.remove_suffix(1U);
    }
    return tok;
}

[[nodiscard]] bool ContainsTechnicalNoise(std::string_view line) noexcept
{
    return line.find("SHA256") != std::string_view::npos ||
           line.find("sha256") != std::string_view::npos ||
           line.find("SHA-256") != std::string_view::npos ||
           line.find("Full Changelog") != std::string_view::npos ||
           line.find("http://") != std::string_view::npos ||
           line.find("https://") != std::string_view::npos ||
           line.find("sbom.spdx") != std::string_view::npos ||
           line.find(".tar.gz") != std::string_view::npos ||
           line.find(".zip") != std::string_view::npos ||
           line.find(".apk") != std::string_view::npos;
}

[[nodiscard]] std::string TruncateUtf8Ellipsis(std::string_view src, std::size_t max_chars)
{
    if (src.size() <= max_chars)
    {
        return std::string(src);
    }
    const std::size_t max_prefix = max_chars > kEllipsisLen ? max_chars - kEllipsisLen : 0U;
    std::size_t pos = 0U;
    std::size_t cut = 0U;
    while (pos < src.size())
    {
        std::size_t probe = pos;
        if (core::string::NextUTF8Codepoint(src, probe) == 0U || probe > max_prefix)
        {
            break;
        }
        cut = probe;
        pos = probe;
    }
    std::string out(src.substr(0U, cut));
    if (max_chars > kEllipsisLen)
    {
        out.append("...");
    }
    return out;
}

[[nodiscard]] bool IsPrTagToken(std::string_view tok) noexcept
{
    // Matches "(#123)" with optional trailing punctuation.
    while (!tok.empty() && (tok.back() == ',' || tok.back() == '.' || tok.back() == ';'))
    {
        tok.remove_suffix(1U);
    }
    if (tok.size() < kMinPrTagLen || !tok.starts_with("(#") || tok.back() != ')')
    {
        return false;
    }
    const std::string_view digits = tok.substr(kPrTagPrefixLen, tok.size() - kPrTagAffixLen);
    return !digits.empty() && std::ranges::all_of(digits, IsAsciiDigit);
}

[[nodiscard]] bool ShouldSkipChangelogToken(std::string_view tok) noexcept
{
    if (tok.empty() || IsPrTagToken(tok))
    {
        return true;
    }
    const std::string_view core_tok = TrimTokenAffixes(tok);
    return LooksLikeHexToken(core_tok, kMinHexTokenLen) &&
           std::ranges::any_of(core_tok, IsAsciiDigit);
}

[[nodiscard]] std::string_view TrimTrailingSpace(std::string_view text) noexcept
{
    while (!text.empty() && text.back() == ' ')
    {
        text.remove_suffix(1U);
    }
    return text;
}

[[nodiscard]] std::string_view NextChangelogToken(std::string_view& rest) noexcept
{
    rest = TrimLeadingSpace(rest);
    if (rest.empty())
    {
        return {};
    }
    const std::size_t end = rest.find(' ');
    const std::string_view tok = rest.substr(0U, end);
    rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
    return tok;
}

[[nodiscard]] bool TryStripDelimitedSpan(std::string_view text, std::size_t& pos,
                                         std::string_view delim, std::string& out)
{
    if (!text.substr(pos).starts_with(delim))
    {
        return false;
    }
    const std::size_t content_start = pos + delim.size();
    const std::size_t close = text.find(delim, content_start);
    if (close == std::string_view::npos || close == content_start)
    {
        return false;
    }
    const std::string_view inner = text.substr(content_start, close - content_start);
    for (const char ch : inner)
    {
        if (ch != '`')
        {
            out.push_back(ch);
        }
    }
    pos = close + delim.size();
    return true;
}

[[nodiscard]] bool TryStripMarkdownLink(std::string_view text, std::size_t& pos, std::string& out)
{
    if (text[pos] != '[')
    {
        return false;
    }
    const std::size_t close_bracket = text.find(']', pos + 1U);
    if (close_bracket == std::string_view::npos || close_bracket + 1U >= text.size() ||
        text[close_bracket + 1U] != '(')
    {
        return false;
    }
    const std::size_t close_paren = text.find(')', close_bracket + 2U);
    if (close_paren == std::string_view::npos)
    {
        return false;
    }
    out.append(text.substr(pos + 1U, close_bracket - (pos + 1U)));
    pos = close_paren + 1U;
    return true;
}

[[nodiscard]] std::string StripInlineMarkdown(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        if (TryStripDelimitedSpan(text, pos, "**", out) ||
            TryStripDelimitedSpan(text, pos, "__", out) ||
            TryStripDelimitedSpan(text, pos, "`", out) || TryStripMarkdownLink(text, pos, out))
        {
            continue;
        }
        out.push_back(text[pos++]);
    }
    return out;
}

[[nodiscard]] std::string StripMarkdownLinks(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        if (TryStripMarkdownLink(text, pos, out))
        {
            continue;
        }
        out.push_back(text[pos++]);
    }
    return out;
}

[[nodiscard]] bool StripNumberedListPrefix(std::string_view& line) noexcept
{
    std::size_t idx = 0U;
    while (idx < line.size() && IsAsciiDigit(line[idx]))
    {
        ++idx;
    }
    if (idx > 0U && idx + 1U < line.size() && line[idx] == '.' && line[idx + 1U] == ' ')
    {
        line.remove_prefix(idx + 2U);
        return true;
    }
    return false;
}

[[nodiscard]] std::string CleanChangelogLine(std::string_view line, bool& had_bullet)
{
    had_bullet = false;
    line = TrimTrailingSpace(TrimLeadingSpace(line));
    if (line.starts_with("- ") || line.starts_with("* ") || line.starts_with("+ "))
    {
        had_bullet = true;
        line.remove_prefix(2U);
    }
    else if (StripNumberedListPrefix(line))
    {
        had_bullet = true;
    }
    const std::string unstyled = StripInlineMarkdown(line);
    std::string_view rest(unstyled);
    std::string cleaned;
    cleaned.reserve(rest.size());
    for (std::string_view tok = NextChangelogToken(rest); !tok.empty();
         tok = NextChangelogToken(rest))
    {
        if (ShouldSkipChangelogToken(tok))
        {
            continue;
        }
        if (!cleaned.empty())
        {
            cleaned.push_back(' ');
        }
        cleaned.append(tok);
    }
    return cleaned;
}

[[nodiscard]] std::string TruncateUtf8WordEllipsis(std::string_view src, std::size_t max_chars,
                                                   bool& was_truncated)
{
    if (src.size() <= max_chars)
    {
        was_truncated = false;
        return std::string(src);
    }
    was_truncated = true;
    const std::size_t max_prefix = max_chars > kEllipsisLen ? max_chars - kEllipsisLen : 0U;
    std::size_t pos = 0U;
    std::size_t cut = 0U;
    std::size_t last_space = 0U;
    while (pos < src.size())
    {
        std::size_t probe = pos;
        const char32_t cp = core::string::NextUTF8Codepoint(src, probe);
        if (cp == 0U || probe > max_prefix)
        {
            break;
        }
        if (cp == U' ')
        {
            last_space = pos;
        }
        cut = probe;
        pos = probe;
    }
    if (last_space > 0U && last_space >= (max_prefix / 2U))
    {
        cut = last_space;
    }
    std::string out(src.substr(0U, cut));
    while (!out.empty() && out.back() == ' ')
    {
        out.pop_back();
    }
    if (max_chars > kEllipsisLen)
    {
        out.append("...");
    }
    return out;
}

[[nodiscard]] bool ShouldSkipHtmlCommentLine(std::string_view line, bool& in_comment) noexcept
{
    if (in_comment)
    {
        if (line.find("-->") != std::string_view::npos)
        {
            in_comment = false;
        }
        return true;
    }
    if (line.starts_with("<!--"))
    {
        if (line.find("-->") == std::string_view::npos)
        {
            in_comment = true;
        }
        return true;
    }
    return false;
}

[[nodiscard]] std::string FormatChangelogLine(std::string_view line)
{
    bool had_bullet = false;
    if (line.starts_with('#'))
    {
        while (!line.empty() && (line.front() == '#' || line.front() == ' '))
        {
            line.remove_prefix(1U);
        }
        return CleanChangelogLine(line, had_bullet);
    }
    const std::string item = CleanChangelogLine(line, had_bullet);
    if (item.empty())
    {
        return {};
    }
    return had_bullet ? ("- " + item) : item;
}

[[nodiscard]] bool AppendChangelogLine(std::string& out, std::string_view formatted,
                                       std::size_t max_chars)
{
    const std::size_t add_len = (out.empty() ? 0U : 1U) + formatted.size();
    if (max_chars > 0U && out.size() + add_len > max_chars)
    {
        if (out.empty())
        {
            out = TruncateUtf8Ellipsis(formatted, max_chars);
        }
        return false;
    }
    if (!out.empty())
    {
        out.push_back('\n');
    }
    out.append(formatted);
    return true;
}

[[nodiscard]] std::string_view TakeNextChangelogLine(std::string_view text,
                                                     std::size_t& pos) noexcept
{
    std::size_t end = text.find('\n', pos);
    if (end == std::string_view::npos)
    {
        end = text.size();
    }
    std::string_view line = text.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1U);
    }
    pos = end < text.size() ? end + 1U : text.size();
    return TrimLeadingSpace(line);
}
} // namespace

std::string StripVersionBuildMetadata(std::string_view version)
{
    version = TrimLeadingSpace(version);
    if (const std::size_t plus = version.find('+'); plus != std::string_view::npos)
    {
        version = version.substr(0U, plus);
    }
    if (const std::size_t gpos = version.find("-g"); gpos != std::string_view::npos)
    {
        const std::string_view tail = version.substr(gpos + 2U);
        if (LooksLikeHexToken(tail, kMinHexTokenLen))
        {
            version = version.substr(0U, gpos);
        }
    }
    return std::string(version);
}

std::string FormatPlayerChangelog(std::string_view raw_notes, std::size_t max_chars)
{
    std::string out;
    std::size_t pos = 0U;
    bool in_fence = false;
    bool in_comment = false;
    while (pos < raw_notes.size())
    {
        const std::string_view line = TakeNextChangelogLine(raw_notes, pos);
        if (ShouldSkipHtmlCommentLine(line, in_comment))
        {
            continue;
        }
        if (line.starts_with("```"))
        {
            in_fence = !in_fence;
            continue;
        }
        if (in_fence || line.empty() || line == "---" ||
            ContainsTechnicalNoise(StripMarkdownLinks(line)))
        {
            continue;
        }
        const std::string formatted = FormatChangelogLine(line);
        if (!formatted.empty() && !AppendChangelogLine(out, formatted, max_chars))
        {
            break;
        }
    }
    return out;
}

ReleaseHighlightSummary ExtractReleaseHighlights(std::string_view raw_notes,
                                                 std::size_t max_bullets,
                                                 std::size_t max_bullet_chars)
{
    ReleaseHighlightSummary summary;
    summary.full_notes = FormatPlayerChangelog(raw_notes);
    std::size_t pos = 0U;
    bool in_fence = false;
    bool in_comment = false;
    while (pos < raw_notes.size())
    {
        const std::string_view line = TakeNextChangelogLine(raw_notes, pos);
        if (ShouldSkipHtmlCommentLine(line, in_comment))
        {
            continue;
        }
        if (line.starts_with("```"))
        {
            in_fence = !in_fence;
            continue;
        }
        if (in_fence || line.empty() || line == "---" || line.starts_with('#') ||
            ContainsTechnicalNoise(StripMarkdownLinks(line)))
        {
            continue;
        }
        bool had_bullet = false;
        const std::string cleaned = CleanChangelogLine(line, had_bullet);
        if (cleaned.empty())
        {
            continue;
        }
        if (summary.highlights.size() >= max_bullets)
        {
            summary.has_more = true;
            break;
        }
        if (std::ranges::find(summary.highlights, cleaned) != summary.highlights.end())
        {
            continue;
        }
        bool truncated = false;
        summary.highlights.push_back(
            TruncateUtf8WordEllipsis(cleaned, max_bullet_chars, truncated));
        if (truncated)
        {
            summary.has_more = true;
        }
    }
    if (!summary.has_more && !summary.full_notes.empty() && summary.highlights.empty())
    {
        summary.has_more = true;
    }
    return summary;
}

std::string FormatUpdateSize(std::size_t bytes)
{
    if (bytes == 0U)
    {
        return {};
    }
    constexpr std::size_t kKiB = 1024UZ;
    constexpr std::size_t kMiB = 1024UZ * 1024UZ;
    constexpr std::size_t kGiB = 1024UZ * 1024UZ * 1024UZ;
    if (bytes >= kGiB)
    {
        return std::format("{:.2f} GB", static_cast<double>(bytes) / static_cast<double>(kGiB));
    }
    if (bytes >= kMiB)
    {
        return std::format("{:.1f} MB", static_cast<double>(bytes) / static_cast<double>(kMiB));
    }
    if (bytes >= kKiB)
    {
        return std::format("{} KB", (bytes + (kKiB / 2U)) / kKiB);
    }
    return std::format("{} B", bytes);
}

std::string FormatUpdateProgressText(std::size_t downloaded_bytes, std::size_t total_bytes,
                                     float fraction)
{
    const float clamped = std::clamp(fraction, 0.0F, 1.0F);
    const int pct = static_cast<int>((clamped * 100.0F) + 0.5F);
    if (total_bytes > 0U)
    {
        const std::size_t shown_dl = std::min(downloaded_bytes, total_bytes);
        return std::format("{} / {} ({}%)", FormatUpdateSize(shown_dl),
                           FormatUpdateSize(total_bytes), pct);
    }
    if (downloaded_bytes > 0U)
    {
        return FormatUpdateSize(downloaded_bytes);
    }
    if (clamped > 0.0F)
    {
        return std::format("{}%", pct);
    }
    return {};
}

namespace
{
constexpr std::string_view kGameModuleTagPrefix = "game-";

[[nodiscard]] bool ReleaseHasAssetNamed(const core::json::Value& release,
                                        std::string_view asset_name) noexcept
{
    const core::json::Value* assets_val = release.Find("assets");
    const auto* assets = assets_val != nullptr ? assets_val->AsArray() : nullptr;
    if (assets == nullptr || assets->empty())
    {
        return true;
    }
    return std::ranges::any_of(*assets,
                               [asset_name](const core::json::Value& asset) noexcept
                               {
                                   const auto name = JSONStringField(asset, "name");
                                   return name.has_value() && *name == asset_name;
                               });
}

[[nodiscard]] const core::json::Value*
SelectGameModuleReleaseObject(const core::json::Value& root, std::string_view channel,
                              std::uint32_t engine_abi_version, std::string_view target)
{
    auto matches = [&](const core::json::Value& obj) -> std::optional<std::string_view>
    {
        if (!obj.IsObject() || JSONBoolField(obj, "draft"))
        {
            return std::nullopt;
        }
        if (channel == "stable" && JSONBoolField(obj, "prerelease"))
        {
            return std::nullopt;
        }
        const auto tag = JSONStringField(obj, "tag_name");
        if (!tag || !IsGameModuleTag(*tag))
        {
            return std::nullopt;
        }
        const std::string_view ver = StripGameModuleTagPrefix(*tag);
        if (!ReleaseHasAssetNamed(obj, GameModuleAssetName(ver, engine_abi_version, target)))
        {
            return std::nullopt;
        }
        return tag;
    };

    if (root.IsObject())
    {
        return matches(root).has_value() ? &root : nullptr;
    }
    const auto* arr = root.AsArray();
    if (arr == nullptr)
    {
        return nullptr;
    }
    const core::json::Value* best = nullptr;
    std::string_view best_ver;
    for (const core::json::Value& obj : *arr)
    {
        const auto tag = matches(obj);
        if (!tag)
        {
            continue;
        }
        const std::string_view ver = StripGameModuleTagPrefix(*tag);
        if (best == nullptr || CompareVersions(ver, best_ver) > 0)
        {
            best = &obj;
            best_ver = ver;
        }
    }
    return best;
}

[[nodiscard]] std::optional<std::string_view>
ExtractAtomGameModuleTag(std::string_view entry) noexcept
{
    constexpr std::string_view kTagMarker = "/releases/tag/";
    if (const std::size_t marker = entry.find(kTagMarker); marker != std::string_view::npos)
    {
        const std::size_t start = marker + kTagMarker.size();
        const std::size_t end = entry.find_first_of("\"'<>?# \t\r\n", start);
        const std::string_view tag =
            entry.substr(start, end == std::string_view::npos ? entry.size() - start : end - start);
        if (IsGameModuleTag(tag))
        {
            return tag;
        }
    }
    if (const auto id = ExtractXmlElement(entry, "<id>", "</id>"))
    {
        const std::size_t slash = id->rfind('/');
        if (slash != std::string_view::npos && slash + 1U < id->size())
        {
            const std::string_view tag = id->substr(slash + 1U);
            if (IsGameModuleTag(tag))
            {
                return tag;
            }
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool ParseGameModuleReleasesAtom(std::string_view xml, std::string_view channel,
                                               std::string& tag_out, std::string& title_out)
{
    constexpr std::size_t kMaxAtomEntries = 64U;
    std::string best_tag;
    std::string best_ver;
    std::string best_title;
    std::size_t pos = 0U;
    for (std::size_t count = 0U; count < kMaxAtomEntries; ++count)
    {
        const std::size_t start = xml.find("<entry>", pos);
        if (start == std::string_view::npos)
        {
            break;
        }
        const std::size_t end = xml.find("</entry>", start + 7U);
        if (end == std::string_view::npos)
        {
            break;
        }
        const std::string_view entry = xml.substr(start + 7U, end - (start + 7U));
        pos = end + 8U;

        const auto tag = ExtractAtomGameModuleTag(entry);
        if (!tag)
        {
            continue;
        }
        const std::string_view ver = StripGameModuleTagPrefix(*tag);
        const auto parsed_ver = core::ParseSemVer(ver, kUpdaterSemVerParse);
        if (!parsed_ver)
        {
            continue;
        }
        if (channel == "stable" && !parsed_ver->prerelease.empty())
        {
            continue;
        }
        if (best_tag.empty() || CompareVersions(ver, best_ver) > 0)
        {
            const auto raw_title = ExtractXmlElement(entry, "<title>", "</title>");
            best_tag = std::string(*tag);
            best_ver = std::string(ver);
            best_title = raw_title ? UnescapeBasicXml(*raw_title) : std::string{};
        }
    }
    if (best_tag.empty())
    {
        return false;
    }
    tag_out = std::move(best_tag);
    title_out = std::move(best_title);
    return true;
}

[[nodiscard]] bool PopulateGameModuleCheckFromTag(const ResolvedUpdateSource& resolved,
                                                  std::string_view tag,
                                                  std::uint32_t engine_abi_version,
                                                  UpdateCheck& out)
{
    out.tag = std::string(tag);
    out.latest_version = std::string(StripGameModuleTagPrefix(out.tag));
    out.custom_source = resolved.custom;
    out.asset_name = GameModuleAssetName(out.latest_version, engine_abi_version, resolved.target);
    out.asset_url = ReleaseTagURL(resolved.download_base, out.tag, out.asset_name);
    out.checksum_url = ReleaseTagURL(resolved.download_base, out.tag, "SHA256SUMS.txt");
    if (!IsAllowedUpdateURL(out.asset_url, resolved.custom) ||
        !IsAllowedUpdateURL(out.checksum_url, resolved.custom))
    {
        out.error = resolved.custom ? "game module asset URL is not a valid HTTPS source"
                                    : "game module asset URL is outside the HTTPS allowlist";
        return false;
    }
    out.update_available = CompareVersions(out.latest_version, out.current_version) > 0;
    out.ok = true;
    return true;
}
} // namespace

bool IsGameModuleTag(std::string_view tag) noexcept
{
    if (tag.size() <= kGameModuleTagPrefix.size() + 1U || tag.size() > kMaxTagChars)
    {
        return false;
    }
    if (!tag.starts_with(kGameModuleTagPrefix))
    {
        return false;
    }
    return ValidTag(tag.substr(kGameModuleTagPrefix.size()));
}

std::string_view StripGameModuleTagPrefix(std::string_view tag) noexcept
{
    if (tag.starts_with(kGameModuleTagPrefix))
    {
        tag.remove_prefix(kGameModuleTagPrefix.size());
    }
    return StripTagPrefix(tag);
}

std::string DefaultGameModuleFileName()
{
    return core::os::SharedLibraryFilename("game");
}

std::string GameModuleAssetName(std::string_view version, std::uint32_t abi_version,
                                std::string_view target)
{
    version = StripGameModuleTagPrefix(version);
    const std::string_view extension = target.starts_with("windows") ? ".zip" : ".tar.gz";
    return std::format("bof3-game-{}-abi{}-{}{}", version, abi_version, target, extension);
}

UpdateCheck CheckForGameModuleUpdateWithSourceAndFetcher(const UpdateSourceConfig& source,
                                                         const UpdateFetchFn& fetch,
                                                         std::uint32_t engine_abi_version,
                                                         std::string_view current_module_version)
{
    UpdateCheck out{};
    out.current_version = current_module_version.empty() ? core::GetActiveGameModuleInfo().version
                                                         : std::string(current_module_version);
    if (engine_abi_version == 0U)
    {
        out.error = "engine ABI version must be non-zero";
        return out;
    }
    ResolvedUpdateSource resolved;
    std::string source_error;
    if (!ResolveUpdateSource(source, resolved, source_error))
    {
        out.error = std::move(source_error);
        return out;
    }
    std::string feed_url = resolved.feed_url;
    if (source.feed_url.empty())
    {
        feed_url = std::format("https://api.github.com/repos/{}/releases?per_page=20",
                               resolved.repository);
    }
    const UpdateFetchFn active_fetch = fetch ? fetch : MakeUpdateFetcher(resolved.custom);
    if (!active_fetch)
    {
        out.error = "game module update check has no transport";
        return out;
    }
    const UpdateFetchResult response = active_fetch(feed_url, kMaxReleaseMetadataBytes);
    if (!response.ok)
    {
        if (source.feed_url.empty())
        {
            const std::string atom_url = DefaultAtomFeedURL(resolved.repository);
            const UpdateFetchResult atom_resp =
                IsAllowedUpdateURL(atom_url, resolved.custom)
                    ? active_fetch(atom_url, kMaxReleaseMetadataBytes)
                    : UpdateFetchResult{};
            if (atom_resp.ok)
            {
                const std::string_view xml(reinterpret_cast<const char*>(atom_resp.body.data()),
                                           atom_resp.body.size());
                std::string tag;
                std::string title;
                if (ParseGameModuleReleasesAtom(xml, resolved.channel, tag, title) &&
                    PopulateGameModuleCheckFromTag(resolved, tag, engine_abi_version, out))
                {
                    out.release_title = std::move(title);
                    return out;
                }
            }
        }
        out.error = response.error.empty() ? "game module release check failed" : response.error;
        return out;
    }
    const std::string_view raw_body(reinterpret_cast<const char*>(response.body.data()),
                                    response.body.size());
    const auto parsed = core::json::Parse(raw_body);
    const core::json::Value* release =
        parsed ? SelectGameModuleReleaseObject(*parsed, resolved.channel, engine_abi_version,
                                               resolved.target)
               : nullptr;
    const auto tag = release != nullptr ? JSONStringField(*release, "tag_name") : std::nullopt;
    if (!tag || !IsGameModuleTag(*tag))
    {
        out.error = "no compatible game module hotfix release found";
        return out;
    }
    if (!PopulateGameModuleCheckFromTag(resolved, *tag, engine_abi_version, out))
    {
        return out;
    }
    ParseReleaseMetadata(*release, out);
    return out;
}

UpdateCheck CheckForGameModuleUpdateWithFetcher(const UpdateFetchFn& fetch,
                                                std::uint32_t engine_abi_version,
                                                std::string_view current_module_version)
{
    return CheckForGameModuleUpdateWithSourceAndFetcher(UpdateSourceConfig{}, fetch,
                                                        engine_abi_version, current_module_version);
}

UpdateStaged StageGameModuleUpdate(const UpdateCheck& check, const std::filesystem::path& work_root,
                                   const UpdateFetchFn& fetch, const UpdateProgressFn& progress,
                                   bool force_update, std::string_view module_filename)
{
    const UpdateFetchFn active_fetch = fetch ? fetch : MakeUpdateFetcher(check.custom_source);
    const bool allow_current = force_update && check.ok &&
                               CompareVersions(check.latest_version, check.current_version) == 0;
    if (!check.update_available && !allow_current)
    {
        return StageFailure(check, progress,
                            check.ok ? "game module already up to date"
                                     : "game module update check did not succeed");
    }
    if (work_root.empty())
    {
        return StageFailure(check, progress, "no update staging directory");
    }
    std::string dir_error;
    const auto staged_dir = CreateUpdateStagingDirectory(work_root, dir_error);
    if (!staged_dir)
    {
        return StageFailure(check, progress, std::move(dir_error));
    }
    const UpdateDownload download =
        DownloadUpdateImpl(check, *staged_dir, true, active_fetch, progress);
    if (!download.ok)
    {
        return StageFailure(check, progress, download.message, *staged_dir);
    }
    if (progress)
    {
        progress(UpdatePhase::Extracting);
    }
    const std::filesystem::path extract_dir = *staged_dir / "extracted";
    const UpdateExtractResult extracted =
        ExtractGameModuleArchive(download.path, extract_dir, module_filename);
    if (!extracted.ok)
    {
        return StageFailure(check, progress, extracted.message, *staged_dir);
    }
    if (progress)
    {
        progress(UpdatePhase::Ready);
    }
    return StagedUpdateSuccess(check, *staged_dir, download.path, extracted.payload_dir,
                               download.archive_sha256);
}

} // namespace runtime
