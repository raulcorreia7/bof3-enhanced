#include "updater/update.h"

#include "base/build_info.h"
#include "base/fs.h"
#include "base/os.h"
#include "base/strings.h"
#include "base/utf8.h"
#include "platform/net/http_client.h"
#include "platform/net/transport.h"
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

namespace runtime
{
namespace
{
constexpr std::size_t kMaxReleaseMetadataBytes = 256UZ * 1024UZ;
constexpr std::size_t kMaxChecksumBytes = 64UZ * 1024UZ;
constexpr std::size_t kMaxUpdateArchiveBytes = 128UZ * 1024UZ * 1024UZ;
constexpr std::size_t kSHA256HexLength = 64UZ;
constexpr std::size_t kVersionParts = 4UZ;
constexpr std::size_t kMaxTagChars = 64UZ;
constexpr std::size_t kHexEscapeDigits = 4U;
constexpr std::size_t kMaxAssetNameChars = 160U;
constexpr std::uint32_t kAsciiCodePointMax = 0x80U;
constexpr unsigned kHexBase = 16U;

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

[[nodiscard]] std::string SHA256Hex(std::span<const std::byte> data)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(data.data());
    return picosha2::hash256_hex_string(begin, begin + data.size());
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

void SkipJSONWhitespace(std::string_view json, std::size_t& pos) noexcept
{
    while (pos < json.size() &&
           (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r'))
    {
        ++pos;
    }
}

[[nodiscard]] bool AppendSimpleJSONEscape(char esc, std::string& out) noexcept
{
    constexpr std::array<std::pair<char, char>, 7> kEscapes = {{
        {'"', '"'},
        {'\\', '\\'},
        {'/', '/'},
        {'b', '\b'},
        {'f', '\f'},
        {'n', '\n'},
        {'r', '\r'},
    }};
    if (esc == 't')
    {
        out.push_back('\t');
        return true;
    }
    for (const auto& [key, value] : kEscapes)
    {
        if (esc == key)
        {
            out.push_back(value);
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool AppendJSONEscape(std::string_view json, std::size_t& pos, std::string& out)
{
    if (pos >= json.size())
    {
        return false;
    }
    const char esc = json[pos++];
    if (esc != 'u')
    {
        return AppendSimpleJSONEscape(esc, out);
    }
    if (pos + kHexEscapeDigits > json.size())
    {
        return false;
    }
    std::uint32_t code = 0U;
    const auto [ptr, ec] =
        std::from_chars(json.data() + pos, json.data() + pos + kHexEscapeDigits, code, kHexBase);
    if (ec != std::errc{} || ptr != json.data() + pos + kHexEscapeDigits)
    {
        return false;
    }
    pos += kHexEscapeDigits;
    out.push_back(code < kAsciiCodePointMax ? static_cast<char>(code) : '?');
    return true;
}

[[nodiscard]] std::optional<std::string> ParseJSONStringAt(std::string_view json, std::size_t pos)
{
    if (pos >= json.size() || json[pos] != '"')
    {
        return std::nullopt;
    }
    ++pos;
    std::string out;
    while (pos < json.size())
    {
        const char ch = json[pos++];
        if (ch == '"')
        {
            return out;
        }
        if (ch == '\\')
        {
            if (!AppendJSONEscape(json, pos, out))
            {
                return std::nullopt;
            }
            continue;
        }
        out.push_back(ch);
    }
    return std::nullopt;
}

[[nodiscard]] std::size_t FindJSONValuePos(std::string_view json, std::string_view key,
                                           std::size_t start = 0U) noexcept
{
    const std::string needle = std::format("\"{}\"", key);
    std::size_t pos = json.find(needle, start);
    while (pos != std::string_view::npos)
    {
        std::size_t cursor = pos + needle.size();
        SkipJSONWhitespace(json, cursor);
        if (cursor < json.size() && json[cursor] == ':')
        {
            ++cursor;
            SkipJSONWhitespace(json, cursor);
            return cursor;
        }
        pos = json.find(needle, pos + needle.size());
    }
    return std::string_view::npos;
}

[[nodiscard]] std::optional<std::string> JSONStringField(std::string_view json,
                                                         std::string_view key)
{
    const std::size_t pos = FindJSONValuePos(json, key);
    if (pos == std::string_view::npos)
    {
        return std::nullopt;
    }
    return ParseJSONStringAt(json, pos);
}

[[nodiscard]] bool SkipJSONString(std::string_view json, std::size_t& pos) noexcept
{
    if (pos >= json.size() || json[pos] != '"')
    {
        return false;
    }
    ++pos;
    while (pos < json.size())
    {
        if (json[pos] == '\\')
        {
            pos += 2U;
            continue;
        }
        if (json[pos] == '"')
        {
            ++pos;
            return true;
        }
        ++pos;
    }
    return false;
}

[[nodiscard]] std::size_t FindJSONObjectEnd(std::string_view json, std::size_t open_pos) noexcept
{
    if (open_pos >= json.size() || json[open_pos] != '{')
    {
        return std::string_view::npos;
    }
    std::size_t depth = 0U;
    std::size_t i = open_pos;
    while (i < json.size())
    {
        if (json[i] == '"')
        {
            if (!SkipJSONString(json, i))
            {
                return std::string_view::npos;
            }
            continue;
        }
        if (json[i] == '{')
        {
            ++depth;
        }
        else if (json[i] == '}' && --depth == 0U)
        {
            return i;
        }
        ++i;
    }
    return std::string_view::npos;
}

[[nodiscard]] std::optional<std::size_t> ParseAssetSize(std::string_view object,
                                                        std::string_view asset)
{
    const auto name = JSONStringField(object, "name");
    if (!name || *name != asset)
    {
        return std::nullopt;
    }
    const std::size_t size_pos = FindJSONValuePos(object, "size");
    if (size_pos == std::string_view::npos)
    {
        return std::nullopt;
    }
    std::uint64_t value = 0U;
    const auto [ptr, ec] =
        std::from_chars(object.data() + size_pos, object.data() + object.size(), value);
    if (ec != std::errc{} || ptr == object.data() + size_pos)
    {
        return std::nullopt;
    }
    return static_cast<std::size_t>(value);
}

void ParseAssetMetadata(std::string_view json, UpdateCheck& out)
{
    const std::size_t assets_pos = FindJSONValuePos(json, "assets");
    if (assets_pos == std::string_view::npos || assets_pos >= json.size() ||
        json[assets_pos] != '[')
    {
        return;
    }
    std::size_t pos = assets_pos + 1U;
    while (pos < json.size())
    {
        SkipJSONWhitespace(json, pos);
        if (pos >= json.size() || json[pos] == ']')
        {
            return;
        }
        if (json[pos] == ',')
        {
            ++pos;
            continue;
        }
        const std::size_t object_end = FindJSONObjectEnd(json, pos);
        if (object_end == std::string_view::npos)
        {
            return;
        }
        if (const auto size =
                ParseAssetSize(json.substr(pos, object_end - pos + 1U), out.asset_name))
        {
            out.asset_size = *size;
            return;
        }
        pos = object_end + 1U;
    }
}

void ParseReleaseMetadata(std::string_view json, UpdateCheck& out)
{
    if (const auto title = JSONStringField(json, "name"))
    {
        out.release_title = *title;
    }
    if (const auto notes = JSONStringField(json, "body"))
    {
        out.release_notes = *notes;
    }
    ParseAssetMetadata(json, out);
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
    if (channel == "prerelease")
    {
        return std::format("https://api.github.com/repos/{}/releases?per_page=1", repository);
    }
    if (channel == "beta" || channel == "dev")
    {
        return std::format("https://api.github.com/repos/{}/releases?per_page=10", repository);
    }
    return std::format("https://api.github.com/repos/{}/releases/latest", repository);
}

[[nodiscard]] bool JSONObjectIsDraft(std::string_view object) noexcept
{
    const std::size_t pos = FindJSONValuePos(object, "draft");
    return pos != std::string_view::npos && object.substr(pos).starts_with("true");
}

[[nodiscard]] bool JSONObjectIsPrerelease(std::string_view object) noexcept
{
    const std::size_t pos = FindJSONValuePos(object, "prerelease");
    return pos != std::string_view::npos && object.substr(pos).starts_with("true");
}

[[nodiscard]] std::string_view NextReleaseObject(std::string_view json, std::size_t& pos) noexcept
{
    SkipJSONWhitespace(json, pos);
    if (pos < json.size() && json[pos] == ',')
    {
        ++pos;
        SkipJSONWhitespace(json, pos);
    }
    if (pos >= json.size() || json[pos] == ']')
    {
        return {};
    }
    const std::size_t end = FindJSONObjectEnd(json, pos);
    if (end == std::string_view::npos)
    {
        return {};
    }
    const std::string_view obj = json.substr(pos, end - pos + 1U);
    pos = end + 1U;
    return obj;
}

[[nodiscard]] std::string_view SelectReleaseObject(std::string_view json, std::string_view channel)
{
    std::size_t pos = 0U;
    SkipJSONWhitespace(json, pos);
    if (pos >= json.size() || json[pos] != '[')
    {
        return json;
    }
    ++pos;
    std::string_view first_non_draft;
    for (std::string_view obj = NextReleaseObject(json, pos); !obj.empty();
         obj = NextReleaseObject(json, pos))
    {
        if (JSONObjectIsDraft(obj))
        {
            continue;
        }
        if (first_non_draft.empty())
        {
            first_non_draft = obj;
        }
        if (channel == "dev" || (channel == "beta" && JSONObjectIsPrerelease(obj)))
        {
            return obj;
        }
    }
    return first_non_draft.empty() ? json : first_non_draft;
}

[[nodiscard]] std::string DefaultDownloadBase(std::string_view repository)
{
    return std::format("https://github.com/{}/releases/download/", repository);
}

} // namespace

bool VerifySHA256(std::span<const std::byte> data, std::string_view expected_hex) noexcept
{
    if (!core::IsHexDigest(expected_hex, kSHA256HexLength, true))
    {
        return false;
    }
    return SHA256Hex(data) == core::LowerAscii(expected_hex);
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

bool ParseLatestReleaseTag(std::string_view json, std::string& tag_out)
{
    const auto tag = JSONStringField(json, "tag_name");
    if (!tag || !ValidTag(*tag))
    {
        return false;
    }
    tag_out = *tag;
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
    if (line.substr(name_start) != asset || !core::IsHexDigest(hash, kSHA256HexLength, true))
    {
        return false;
    }
    hash_out = core::LowerAscii(hash);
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

std::string_view ReleaseExecutableName() noexcept
{
#if CORE_PLATFORM_WINDOWS
    return "bof3-enhanced.exe";
#else
    return "bof3-enhanced";
#endif
}

UpdateFetchFn MakeUpdateFetcher(bool custom_source)
{
    const char* override_curl = core::GetEnv("BOF3_CURL");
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
    repository = config.repository.empty() ? std::string(kDefaultUpdateRepository)
                                           : std::string(core::TrimAscii(config.repository));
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
                                     : std::string(core::TrimAscii(config.channel));
    channel = core::LowerAscii(channel);
    if (!IsValidUpdateChannel(channel))
    {
        error = std::format(R"(update channel "{}" must be "stable", "beta", or "dev")", channel);
        return false;
    }
    return true;
}

[[nodiscard]] bool ResolveUpdateTarget(const UpdateSourceConfig& config, std::string& target,
                                       std::string& error)
{
    const std::string configured_target = config.target.empty()
                                              ? std::string(kDefaultUpdateTarget)
                                              : std::string(core::TrimAscii(config.target));
    if (core::LowerAscii(configured_target) == "auto")
    {
        target = UpdateTargetTriple();
    }
    else
    {
        target = core::LowerAscii(configured_target);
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
    feed_url = core::TrimAscii(config.feed_url);
    if (feed_url.empty())
    {
        feed_url = default_feed;
    }
    download_base = core::TrimAscii(config.download_base);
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
        out.error = response.error.empty() ? "release check failed" : response.error;
        return out;
    }
    const std::string_view raw_body(reinterpret_cast<const char*>(response.body.data()),
                                    response.body.size());
    const std::string_view body = SelectReleaseObject(raw_body, resolved.channel);
    if (!ParseLatestReleaseTag(body, out.tag))
    {
        out.error = "latest release response has no valid tag_name";
        return out;
    }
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
        return out;
    }
    ParseReleaseMetadata(body, out);
    out.update_available = CompareVersions(out.latest_version, out.current_version) > 0;
    out.ok = true;
    return out;
}

UpdateCheck CheckForUpdateWithSource(const UpdateSourceConfig& source,
                                     std::string_view current_version)
{
    return CheckForUpdateWithSourceAndFetcher(source, {}, current_version);
}

UpdateCheck CheckForUpdateWithFetcher(const UpdateFetchFn& fetch, std::string_view current_version)
{
    return CheckForUpdateWithSourceAndFetcher(UpdateSourceConfig{}, fetch, current_version);
}

UpdateCheck CheckForUpdate(std::string_view current_version)
{
    return CheckForUpdateWithSource(UpdateSourceConfig{}, current_version);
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
    if (!IsAllowedUpdateURL(check.checksum_url, check.custom_source))
    {
        error = "checksum URL is outside the HTTPS allowlist";
        return std::nullopt;
    }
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
                                              std::string& error, const UpdateProgressFn& progress)
{
    if (!IsAllowedUpdateURL(check.asset_url, check.custom_source))
    {
        error = "archive URL is outside the HTTPS allowlist";
        return std::nullopt;
    }
    if (progress)
    {
        progress(UpdatePhase::Downloading);
    }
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

std::optional<std::vector<std::byte>> FetchVerifiedArchive(const UpdateCheck& check,
                                                           const UpdateFetchFn& fetch,
                                                           const UpdateProgressFn& progress,
                                                           std::string& error)
{
    if (progress)
    {
        progress(UpdatePhase::Verifying);
    }
    const auto expected_sha = FetchExpectedChecksum(check, fetch, error);
    if (!expected_sha)
    {
        return std::nullopt;
    }
    auto archive = FetchArchive(check, fetch, error, progress);
    if (!archive)
    {
        return std::nullopt;
    }
    if (progress)
    {
        progress(UpdatePhase::Verifying);
    }
    if (core::LowerAscii(SHA256Hex(archive->body)) != *expected_sha)
    {
        error = "downloaded archive failed SHA-256 verification";
        return std::nullopt;
    }
    return std::move(archive->body);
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
    auto body = FetchVerifiedArchive(check, fetch, progress, error);
    if (!body)
    {
        return UpdateFailure(std::move(error));
    }
    const std::string digest = core::LowerAscii(SHA256Hex(*body));
    auto target = StageArchive(check, *body, directory, error);
    if (!target)
    {
        return UpdateFailure(std::move(error));
    }
    return {.ok = true,
            .path = std::move(*target),
            .archive_sha256 = digest,
            .message = std::format("Downloaded {}", check.asset_name)};
}
} // namespace

UpdateDownload DownloadUpdateWithFetcher(const UpdateCheck& check,
                                         const std::filesystem::path& directory,
                                         bool redownload_if_current, const UpdateFetchFn& fetch)
{
    return DownloadUpdateImpl(check, directory, redownload_if_current, fetch, {});
}

UpdateDownload DownloadUpdate(const UpdateCheck& check, const std::filesystem::path& directory,
                              bool redownload_if_current)
{
    return DownloadUpdateWithFetcher(check, directory, redownload_if_current,
                                     MakeUpdateFetcher(check.custom_source));
}

namespace
{
UpdateStaged StageFailure(const UpdateCheck& check, const UpdateProgressFn& progress,
                          std::string message, const std::filesystem::path& staged_dir = {})
{
    if (!staged_dir.empty())
    {
        core::RemoveDirectoryQuietly(staged_dir);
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

void ReportUpdatePhase(const UpdateProgressFn& progress, UpdatePhase phase)
{
    if (progress)
    {
        progress(phase);
    }
}

[[nodiscard]] std::optional<std::filesystem::path>
CreateUpdateStagingDirectory(const std::filesystem::path& work_root, std::string& error)
{
    std::filesystem::path staged_dir;
    if (!core::CreateUniqueDirectory(work_root, "bof3-update-", staged_dir, &error))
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
    ReportUpdatePhase(progress, UpdatePhase::Extracting);
    const std::filesystem::path extract_dir = *staged_dir / "extracted";
    const UpdateExtractResult extracted = ExtractUpdateArchive(download.path, extract_dir);
    if (!extracted.ok)
    {
        return StageFailure(check, progress, extracted.message, *staged_dir);
    }
    ReportUpdatePhase(progress, UpdatePhase::Ready);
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
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

[[nodiscard]] bool IsAsciiDigit(char ch) noexcept
{
    return ch >= '0' && ch <= '9';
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
        if (core::NextUTF8Codepoint(src, probe) == 0U || probe > max_prefix)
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

[[nodiscard]] std::string CleanChangelogLine(std::string_view line, bool& had_bullet)
{
    had_bullet = false;
    line = TrimTrailingSpace(TrimLeadingSpace(line));
    if (line.starts_with("- ") || line.starts_with("* "))
    {
        had_bullet = true;
        line.remove_prefix(2U);
    }
    std::string cleaned;
    cleaned.reserve(line.size());
    for (std::string_view tok = NextChangelogToken(line); !tok.empty();
         tok = NextChangelogToken(line))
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
    while (pos < raw_notes.size())
    {
        const std::string_view line = TakeNextChangelogLine(raw_notes, pos);
        if (line.starts_with("```"))
        {
            in_fence = !in_fence;
            continue;
        }
        if (in_fence || line.empty() || line == "---" || ContainsTechnicalNoise(line))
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

} // namespace runtime
