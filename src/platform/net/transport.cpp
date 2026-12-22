#include "platform/net/transport.h"

#include "platform/net/http_client.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
  #include <SDL3/SDL_error.h>
  #include <SDL3/SDL_iostream.h>
  #include <SDL3/SDL_process.h>
  #include <SDL3/SDL_properties.h>
#endif

namespace platform::net
{
#ifdef BOF3_HAVE_LIBCURL
[[nodiscard]] std::shared_ptr<const ITransport> MakeCurlLibraryTransport();
#endif

namespace
{
constexpr std::string_view kHttpsPrefix = "https://";
constexpr std::string_view kHttpPrefix = "http://";
constexpr std::string_view kSftpPrefix = "sftp://";
constexpr std::string_view kFilePrefix = "file://";
constexpr unsigned kMaxPort = 65535U;

[[nodiscard]] bool HasForbiddenChars(std::string_view text) noexcept
{
    constexpr unsigned char kMinPrintable = 0x21U;
    constexpr unsigned char kMaxPrintable = 0x7EU;
    return std::ranges::any_of(text,
                               [](char ch) noexcept
                               {
                                   const auto uch = static_cast<unsigned char>(ch);
                                   return uch < kMinPrintable || uch > kMaxPrintable || ch == '\\';
                               });
}

[[nodiscard]] bool IsBlockedPercentPair(char h1, char h2) noexcept
{
    const auto lower = [](char c) noexcept -> char
    { return (c >= 'A' && c <= 'F') ? static_cast<char>(c - 'A' + 'a') : c; };
    const char a = lower(h1);
    const char b = lower(h2);
    return (a == '2' && (b == 'e' || b == 'f')) || (a == '5' && b == 'c') || (a == '0' && b == '0');
}

[[nodiscard]] bool HasEncodedTraversal(std::string_view path) noexcept
{
    for (std::size_t i = 0U; i + 2U < path.size(); ++i)
    {
        if (path[i] == '%' && IsBlockedPercentPair(path[i + 1U], path[i + 2U]))
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool ValidPort(std::string_view port_text) noexcept
{
    if (port_text.empty())
    {
        return false;
    }
    unsigned port = 0U;
    const auto [ptr, ec] =
        std::from_chars(port_text.data(), port_text.data() + port_text.size(), port);
    return ec == std::errc{} && ptr == port_text.data() + port_text.size() && port >= 1U &&
           port <= kMaxPort;
}

[[nodiscard]] bool SplitHostAndPort(std::string_view hostport, std::string_view& host_out) noexcept
{
    if (hostport.empty())
    {
        return false;
    }
    if (hostport.front() == '[')
    {
        const std::size_t close = hostport.find(']');
        if (close == std::string_view::npos || close == 1U)
        {
            return false;
        }
        host_out = hostport.substr(0U, close + 1U);
        const std::string_view rest = hostport.substr(close + 1U);
        if (rest.empty())
        {
            return true;
        }
        return rest.front() == ':' && ValidPort(rest.substr(1U));
    }
    const std::size_t colon = hostport.find(':');
    if (colon == std::string_view::npos)
    {
        host_out = hostport;
        return true;
    }
    if (colon == 0U || hostport.find(':', colon + 1U) != std::string_view::npos)
    {
        return false;
    }
    host_out = hostport.substr(0U, colon);
    return ValidPort(hostport.substr(colon + 1U));
}

[[nodiscard]] bool HasTraversalSegment(std::string_view path) noexcept
{
    return path.contains("..") || HasEncodedTraversal(path);
}

[[nodiscard]] bool IsAllowedUserHttpsUrl(std::string_view url) noexcept
{
    if (!url.starts_with(kHttpsPrefix) || HasForbiddenChars(url))
    {
        return false;
    }
    const std::string_view rest = url.substr(kHttpsPrefix.size());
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
    if (authority.contains('@') || !SplitHostAndPort(authority, host) || host.empty() ||
        raw_path.contains('#') || HasTraversalSegment(path_only))
    {
        return false;
    }
    return path_only.starts_with('/');
}

[[nodiscard]] bool StartsWithSchemeIgnoreCase(std::string_view uri,
                                              std::string_view prefix) noexcept
{
    if (uri.size() < prefix.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < prefix.size(); ++i)
    {
        char ch = uri[i];
        if (ch >= 'A' && ch <= 'Z')
        {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
        if (ch != prefix[i])
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] int HexValue(char ch) noexcept
{
    constexpr int kHexAlphaBase = 10;
    if (ch >= '0' && ch <= '9')
    {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f')
    {
        return ch - 'a' + kHexAlphaBase;
    }
    if (ch >= 'A' && ch <= 'F')
    {
        return ch - 'A' + kHexAlphaBase;
    }
    return -1;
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

[[nodiscard]] bool DecodePercentByte(std::string_view encoded, std::size_t& index,
                                     char& out) noexcept
{
    if (index + 2U >= encoded.size())
    {
        return false;
    }
    const int hi = HexValue(encoded[index + 1U]);
    const int lo = HexValue(encoded[index + 2U]);
    if (hi < 0 || lo < 0)
    {
        return false;
    }
    const char decoded = static_cast<char>((hi << 4) | lo);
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
        const std::uintmax_t file_size = std::filesystem::file_size(*resolved, ec);
        if (ec || file_size > static_cast<std::uintmax_t>(max_bytes))
        {
            return {.ok = false,
                    .body = {},
                    .error = std::format("Local file exceeds size limit ({} bytes)", max_bytes)};
        }
        std::ifstream input(*resolved, std::ios::binary);
        if (!input)
        {
            return {.ok = false,
                    .body = {},
                    .error = std::format("Failed to open local file: {}", resolved->string())};
        }
        std::vector<std::byte> bytes(static_cast<std::size_t>(file_size));
        if (!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()),
                                          static_cast<std::streamsize>(bytes.size())))
        {
            return {.ok = false, .body = {}, .error = "Failed to read local file"};
        }
        return {.ok = true, .body = std::move(bytes), .error = {}};
    }
};

#ifndef _WIN32
[[nodiscard]] std::vector<std::string> CurlCandidates()
{
    std::vector<std::string> candidates;
    const auto add = [&candidates](std::string_view item)
    {
        if (!item.empty() && std::ranges::find(candidates, item) == candidates.end())
        {
            candidates.emplace_back(item);
        }
    };
    if (const char* override_curl = std::getenv("BOF3_CURL");
        override_curl != nullptr && override_curl[0] != '\0')
    {
        add(override_curl);
    }
    add("curl");
    add("/usr/bin/curl");
    add("/usr/local/bin/curl");
    add("/opt/homebrew/bin/curl");
    add("/opt/local/bin/curl");
    add("/bin/curl");
    return candidates;
}

[[nodiscard]] bool ReadProcessPipe(SDL_Process* proc, std::size_t max_bytes,
                                   std::vector<std::byte>& body)
{
    SDL_IOStream* const stream = SDL_GetProcessOutput(proc);
    constexpr std::size_t kChunkBytes = 8192UZ;
    std::array<std::byte, kChunkBytes> chunk{};
    while (stream != nullptr)
    {
        const std::size_t n = SDL_ReadIO(stream, chunk.data(), chunk.size());
        if (n == 0U)
        {
            break;
        }
        if (n > max_bytes || body.size() > max_bytes - n)
        {
            (void)SDL_KillProcess(proc, true);
            return false;
        }
        body.insert(body.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n));
    }
    return true;
}

constexpr std::size_t kCurlSubprocessArgCount = 15UZ;

[[nodiscard]] SDL_Process*
SpawnCurlProcess(const std::array<const char*, kCurlSubprocessArgCount>& argv)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0U)
    {
        return nullptr;
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           const_cast<void*>(static_cast<const void*>(argv.data())));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process* const proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    return proc;
}

[[nodiscard]] TransferResult FetchViaCurlSubprocess(std::string_view uri, std::string_view proto,
                                                    std::size_t max_bytes)
{
    constexpr std::size_t kLargeBytes = 16UZ * 1024UZ * 1024UZ;
    const std::string max_size = std::to_string(max_bytes);
    const std::string max_time = max_bytes > kLargeBytes ? "300" : "30";
    const std::string proto_arg = std::format("={}", proto);
    const std::string uri_str(uri);
    std::string last_error = "curl was not found; install curl or set BOF3_CURL";
    for (const std::string& exe : CurlCandidates())
    {
        const auto full_argv = std::to_array<const char*>({
            exe.c_str(),
            "--silent",
            "--show-error",
            "--fail",
            "--proto",
            proto_arg.c_str(),
            "--connect-timeout",
            "10",
            "--max-time",
            max_time.c_str(),
            "--max-filesize",
            max_size.c_str(),
            "--",
            uri_str.c_str(),
            nullptr,
        });
        SDL_Process* const proc = SpawnCurlProcess(full_argv);
        if (proc == nullptr)
        {
            last_error = std::format("could not start curl \"{}\": {}", exe, SDL_GetError());
            continue;
        }
        std::vector<std::byte> body;
        const bool ok_size = ReadProcessPipe(proc, max_bytes, body);
        int exit_code = -1;
        const bool exited = SDL_WaitProcess(proc, true, &exit_code);
        SDL_DestroyProcess(proc);
        if (!ok_size)
        {
            return {.ok = false, .body = {}, .error = "Download exceeded maximum allowed size"};
        }
        if (!exited || exit_code != 0)
        {
            return {.ok = false,
                    .body = {},
                    .error = std::format("curl failed for {} (exit {})", proto, exit_code)};
        }
        return {.ok = true, .body = std::move(body), .error = {}};
    }
    return {.ok = false, .body = {}, .error = last_error};
}
#endif

class PlatformFallbackTransport final : public ITransport
{
public:
    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        if (scheme == TransportScheme::Https)
        {
            return true;
        }
#ifndef _WIN32
        return scheme == TransportScheme::Http || scheme == TransportScheme::Sftp;
#else
        return false;
#endif
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        const TransportScheme scheme = DetectScheme(uri);
        if (!IsAllowedTransferUri(uri, policy))
        {
            return {.ok = false, .body = {}, .error = "Source URI is not allowed by policy"};
        }
        if (scheme == TransportScheme::Https)
        {
            const UrlPolicy url_policy = policy == TransferPolicy::UserConfigured
                                             ? UrlPolicy::UserConfigured
                                             : UrlPolicy::ReleaseOnly;
            HttpResult res = HttpGet(uri, max_bytes, url_policy);
            return {.ok = res.ok, .body = std::move(res.body), .error = std::move(res.error)};
        }
#ifndef _WIN32
        if (scheme == TransportScheme::Http)
        {
            return FetchViaCurlSubprocess(uri, "http", max_bytes);
        }
        if (scheme == TransportScheme::Sftp)
        {
            return FetchViaCurlSubprocess(uri, "sftp", max_bytes);
        }
#else
        if (scheme == TransportScheme::Sftp)
        {
            return {.ok = false, .body = {}, .error = "SFTP transport requires libcurl"};
        }
#endif
        return {.ok = false, .body = {}, .error = "Unsupported transport scheme"};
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
    if (StartsWithSchemeIgnoreCase(uri, kHttpsPrefix))
    {
        return TransportScheme::Https;
    }
    if (StartsWithSchemeIgnoreCase(uri, kHttpPrefix))
    {
        return TransportScheme::Http;
    }
    if (StartsWithSchemeIgnoreCase(uri, kSftpPrefix))
    {
        return TransportScheme::Sftp;
    }
    if (StartsWithSchemeIgnoreCase(uri, kFilePrefix))
    {
        return TransportScheme::File;
    }
    return TransportScheme::Unknown;
}

bool IsLoopbackHttpUrl(std::string_view uri) noexcept
{
    if (!uri.starts_with(kHttpPrefix) || HasForbiddenChars(uri))
    {
        return false;
    }
    const std::string_view rest = uri.substr(kHttpPrefix.size());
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
    if (authority.contains('@') || !SplitHostAndPort(authority, host) || raw_path.contains('#') ||
        HasTraversalSegment(path_only))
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

bool IsAllowedSftpUrl(std::string_view uri) noexcept
{
    if (!uri.starts_with(kSftpPrefix) || HasForbiddenChars(uri))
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
    return StripOptionalSftpUser(authority, hostport) && SplitHostAndPort(hostport, host) &&
           !host.empty();
}

bool IsAllowedFileUri(std::string_view uri) noexcept
{
    if (!uri.starts_with(kFilePrefix) || HasForbiddenChars(uri))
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
        return IsAllowedReleaseUrl(uri);
    }
    return IsAllowedUserHttpsUrl(uri) || IsLoopbackHttpUrl(uri) || IsAllowedSftpUrl(uri) ||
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
#ifdef _WIN32
    if (decoded->size() >= 3U && (*decoded)[0] == '/' && (*decoded)[2] == ':')
    {
        return std::filesystem::path(decoded->substr(1U));
    }
#endif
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
#ifdef BOF3_HAVE_LIBCURL
    backends.push_back(MakeCurlLibraryTransport());
#endif
    backends.push_back(std::make_shared<PlatformFallbackTransport>());
    return std::make_shared<CompositeTransport>(std::move(backends));
}

const ITransport& DefaultTransport()
{
    static const std::shared_ptr<const ITransport> s_default = MakeDefaultTransport();
    return *s_default;
}

} // namespace platform::net
