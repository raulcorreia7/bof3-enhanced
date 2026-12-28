#include "platform/net/transport.h"

#include "base/feature_flags.h"
#include "base/fs/fs.h"
#include "base/text/strings.h"
#include "platform/net/http_client.h"
#include "platform/net/http_internal.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace platform::net
{
namespace
{

constexpr std::string_view kTransportHttpsPrefix = "https://";
constexpr std::string_view kHTTPPrefix = "http://";
constexpr std::string_view kSftpPrefix = "sftp://";
constexpr std::string_view kFilePrefix = "file://";

[[nodiscard]] bool TransportHasForbiddenChars(std::string_view text) noexcept
{
    return detail::HasForbiddenURLChars(text);
}

[[nodiscard]] bool TransportHasEncodedTraversal(std::string_view path) noexcept
{
    return detail::HasEncodedPathTraversal(path);
}

[[nodiscard]] bool HasTraversalSegment(std::string_view path) noexcept
{
    return path.contains("..") || TransportHasEncodedTraversal(path);
}

[[nodiscard]] std::string PercentEncodePath(std::string_view path)
{
    constexpr std::string_view kHex = "0123456789ABCDEF";
    constexpr unsigned kNibbleShift = 4U;
    constexpr unsigned kNibbleMask = 0x0FU;
    std::string out;
    out.reserve(path.size());
    for (const char ch : path)
    {
        const auto uch = static_cast<unsigned char>(ch);
        const bool safe = (uch >= 'a' && uch <= 'z') || (uch >= 'A' && uch <= 'Z') ||
                          (uch >= '0' && uch <= '9') || ch == '/' || ch == '-' || ch == '_' ||
                          ch == '.' || ch == '~' || ch == ':';
        if (safe)
        {
            out.push_back(ch);
        }
        else
        {
            out.push_back('%');
            out.push_back(kHex[(uch >> kNibbleShift) & kNibbleMask]);
            out.push_back(kHex[uch & kNibbleMask]);
        }
    }
    return out;
}

[[nodiscard]] bool DecodePercentByte(std::string_view encoded, std::size_t& index, char& out)
{
    if (index + 2U >= encoded.size())
    {
        return false;
    }
    const auto bytes = core::HexDecode(encoded.substr(index + 1U, 2U));
    if (!bytes || bytes->size() != 1U)
    {
        return false;
    }
    const char decoded = static_cast<char>((*bytes)[0]);
    if (decoded == '\0' || decoded == '\\')
    {
        return false;
    }
    out = decoded;
    index += 2U;
    return true;
}

[[nodiscard]] std::optional<std::string> PercentDecodePath(std::string_view encoded)
{
    std::string out;
    out.reserve(encoded.size());
    for (std::size_t i = 0U; i < encoded.size(); ++i)
    {
        if (encoded[i] != '%')
        {
            out.push_back(encoded[i]);
            continue;
        }
        char decoded = '\0';
        if (!DecodePercentByte(encoded, i, decoded))
        {
            return std::nullopt;
        }
        out.push_back(decoded);
    }
    return out;
}

class FileTransport final : public ITransport
{
public:
    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        return scheme == TransportScheme::File;
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        if (policy != TransferPolicy::UserConfigured || !IsAllowedFileUri(uri))
        {
            return {.ok = false, .body = {}, .error = "file:// URI is not allowed by policy"};
        }
        if (max_bytes == 0U)
        {
            return {.ok = false, .body = {}, .error = "Invalid download size limit"};
        }
        const auto resolved = ResolveFileUri(uri);
        if (!resolved)
        {
            return {.ok = false, .body = {}, .error = "Malformed file:// URI"};
        }
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(*resolved, ec);
        if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
        {
            return {.ok = false,
                    .body = {},
                    .error =
                        std::format("Local source is not a regular file: {}", resolved->string())};
        }
        std::string read_error;
        const auto bytes = core::ReadFileBytes(*resolved, &read_error, max_bytes);
        if (!bytes)
        {
            return {.ok = false,
                    .body = {},
                    .error = read_error.empty()
                                 ? std::format("Failed to read local file: {}", resolved->string())
                                 : std::move(read_error)};
        }
        std::vector<std::byte> body(bytes->size());
        if (!body.empty())
        {
            std::memcpy(body.data(), bytes->data(), bytes->size());
        }
        return {.ok = true, .body = std::move(body), .error = {}};
    }
};

class CompositeTransport final : public ITransport
{
public:
    explicit CompositeTransport(std::vector<std::shared_ptr<const ITransport>> backends)
        : m_backends(std::move(backends))
    {
    }

    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        return std::ranges::any_of(m_backends,
                                   [scheme](const auto& b) { return b && b->Supports(scheme); });
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        if (!IsAllowedTransferUri(uri, policy))
        {
            return {.ok = false, .body = {}, .error = "Source URI is not allowed by policy"};
        }
        const TransportScheme scheme = DetectScheme(uri);
        for (const auto& backend : m_backends)
        {
            if (backend && backend->Supports(scheme))
            {
                return backend->Fetch(uri, max_bytes, policy);
            }
        }
        return {.ok = false, .body = {}, .error = "No transport registered for URI scheme"};
    }

private:
    std::vector<std::shared_ptr<const ITransport>> m_backends;
};

} // namespace

TransportScheme DetectScheme(std::string_view uri) noexcept
{
    if (core::StartsWithIgnoreCaseAscii(uri, kTransportHttpsPrefix))
    {
        return TransportScheme::Https;
    }
    if (core::StartsWithIgnoreCaseAscii(uri, kHTTPPrefix))
    {
        return TransportScheme::HTTP;
    }
    if (core::StartsWithIgnoreCaseAscii(uri, kSftpPrefix))
    {
        return TransportScheme::Sftp;
    }
    if (core::StartsWithIgnoreCaseAscii(uri, kFilePrefix))
    {
        return TransportScheme::File;
    }
    return TransportScheme::Unknown;
}

bool IsLoopbackHTTPURL(std::string_view uri) noexcept
{
    if (!uri.starts_with(kHTTPPrefix) || TransportHasForbiddenChars(uri))
    {
        return false;
    }
    const std::string_view rest = uri.substr(kHTTPPrefix.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0U)
    {
        return false;
    }
    const std::string_view authority = rest.substr(0U, slash);
    const std::string_view raw_path = rest.substr(slash);
    const std::size_t query = raw_path.find('?');
    const std::string_view path_only = raw_path.substr(0U, query);
    std::string_view host;
    if (authority.contains('@') || !detail::SplitHostAndPort(authority, host) ||
        raw_path.contains('#') || HasTraversalSegment(path_only))
    {
        return false;
    }
    return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

[[nodiscard]] bool StripOptionalSftpUser(std::string_view authority,
                                         std::string_view& hostport_out) noexcept
{
    const std::size_t at = authority.find('@');
    if (at == std::string_view::npos)
    {
        hostport_out = authority;
        return true;
    }
    if (at == 0U || authority.find('@', at + 1U) != std::string_view::npos)
    {
        return false;
    }
    const std::string_view userinfo = authority.substr(0U, at);
    if (userinfo.contains(':'))
    {
        return false;
    }
    hostport_out = authority.substr(at + 1U);
    return true;
}

bool IsAllowedSftpURL(std::string_view uri) noexcept
{
    if (!uri.starts_with(kSftpPrefix) || TransportHasForbiddenChars(uri))
    {
        return false;
    }
    const std::string_view rest = uri.substr(kSftpPrefix.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0U)
    {
        return false;
    }
    const std::string_view authority = rest.substr(0U, slash);
    const std::string_view path = rest.substr(slash);
    if (path.contains('#') || path.contains('?') || HasTraversalSegment(path))
    {
        return false;
    }
    std::string_view hostport;
    std::string_view host;
    return StripOptionalSftpUser(authority, hostport) && detail::SplitHostAndPort(hostport, host) &&
           !host.empty();
}

bool IsAllowedFileUri(std::string_view uri) noexcept
{
    if (!uri.starts_with(kFilePrefix) || TransportHasForbiddenChars(uri))
    {
        return false;
    }
    const std::string_view rest = uri.substr(kFilePrefix.size());
    if (!rest.starts_with('/') || rest.contains('#') || rest.contains('?') ||
        HasTraversalSegment(rest))
    {
        return false;
    }
    return rest.size() > 1U && ResolveFileUri(uri).has_value();
}

bool IsAllowedTransferUri(std::string_view uri, TransferPolicy policy) noexcept
{
    if (policy == TransferPolicy::ReleaseOnly)
    {
        return IsAllowedReleaseURL(uri);
    }
    return IsAllowedUserSourceURL(uri) || IsLoopbackHTTPURL(uri) || IsAllowedSftpURL(uri) ||
           IsAllowedFileUri(uri);
}

std::string NormalizeSourceUri(std::string_view raw)
{
    if (raw.empty() || DetectScheme(raw) != TransportScheme::Unknown)
    {
        return std::string(raw);
    }
    const std::filesystem::path candidate(raw);
    if (candidate.is_absolute())
    {
        const std::string generic = candidate.lexically_normal().generic_string();
        if (generic.starts_with('/'))
        {
            return "file://" + PercentEncodePath(generic);
        }
        return "file:///" + PercentEncodePath(generic);
    }
    std::error_code ec;
    if (std::filesystem::exists(candidate, ec))
    {
        const std::filesystem::path abs = std::filesystem::absolute(candidate, ec);
        if (!ec)
        {
            const std::string generic = abs.lexically_normal().generic_string();
            if (generic.starts_with('/'))
            {
                return "file://" + PercentEncodePath(generic);
            }
            return "file:///" + PercentEncodePath(generic);
        }
    }
    return std::string(raw);
}

std::optional<std::filesystem::path> ResolveFileUri(std::string_view uri)
{
    if (!uri.starts_with(kFilePrefix))
    {
        return std::nullopt;
    }
    const std::string_view rest = uri.substr(kFilePrefix.size());
    if (!rest.starts_with('/'))
    {
        return std::nullopt;
    }
    const auto decoded = PercentDecodePath(rest);
    if (!decoded || decoded->empty() || decoded->contains(".."))
    {
        return std::nullopt;
    }
    if constexpr (core::kPlatformWindows)
    {
        if (decoded->size() >= 3U && (*decoded)[0] == '/' && (*decoded)[2] == ':')
        {
            return std::filesystem::path(decoded->substr(1U));
        }
    }
    return std::filesystem::path(*decoded);
}

std::string ResolveRelativeUri(std::string_view base_uri, std::string_view target_uri)
{
    if (target_uri.empty() || base_uri.empty() ||
        DetectScheme(target_uri) != TransportScheme::Unknown || target_uri.contains("://"))
    {
        return std::string(target_uri);
    }
    const std::size_t query = base_uri.find('?');
    std::string_view clean_base = base_uri.substr(0U, query);
    if (const std::size_t hash = clean_base.find('#'); hash != std::string_view::npos)
    {
        clean_base = clean_base.substr(0U, hash);
    }
    const std::size_t slash = clean_base.rfind('/');
    if (slash == std::string_view::npos)
    {
        return std::string(target_uri);
    }
    std::string_view rel = target_uri;
    while (rel.starts_with("./"))
    {
        rel.remove_prefix(2U);
    }
    if (rel.starts_with('/'))
    {
        rel.remove_prefix(1U);
    }
    return std::format("{}{}", clean_base.substr(0U, slash + 1U), rel);
}

std::shared_ptr<const ITransport> MakeFileTransport()
{
    return std::make_shared<FileTransport>();
}

std::shared_ptr<const ITransport> MakeDefaultTransport()
{
    std::vector<std::shared_ptr<const ITransport>> backends;
    backends.push_back(std::make_shared<FileTransport>());
    if (auto curl = detail::TryMakeCurlLibraryTransport())
    {
        backends.push_back(std::move(curl));
    }
    if (auto fallback = detail::MakePlatformFallbackTransport())
    {
        backends.push_back(std::move(fallback));
    }
    return std::make_shared<CompositeTransport>(std::move(backends));
}

const ITransport& DefaultTransport()
{
    static const std::shared_ptr<const ITransport> s_default = MakeDefaultTransport();
    return *s_default;
}

} // namespace platform::net
