#include "engine/platform/net/http_client.h"

#include "engine/core/build_info.h"
#include "engine/platform/net/http_internal.h"
#include "engine/platform/net/transport.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace platform::net
{
namespace detail
{
[[nodiscard]] bool IsBlockedPercentPair(char h1, char h2) noexcept
{
    const auto lower = [](char c) noexcept -> char
    { return (c >= 'A' && c <= 'F') ? static_cast<char>(c - 'A' + 'a') : c; };
    const char a = lower(h1);
    const char b = lower(h2);
    return (a == '2' && (b == 'e' || b == 'f')) || (a == '5' && b == 'c') || (a == '0' && b == '0');
}

[[nodiscard]] bool HasForbiddenURLChars(std::string_view text) noexcept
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

[[nodiscard]] bool HasEncodedPathTraversal(std::string_view path) noexcept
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
    constexpr unsigned kMaxPort = 65535U;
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

std::string DefaultUserAgent()
{
    const std::string_view version = core::GetBuildInfo().version;
    return version.empty() ? std::string("bof3-enhanced")
                           : std::format("bof3-enhanced/{}", version);
}

bool IsGitHubApiUrl(std::string_view url) noexcept
{
    return url.starts_with("https://api.github.com/");
}

bool IsRedirectStatus(int status) noexcept
{
    return status == kHTTPRedirectMoved || status == kHTTPRedirectFound ||
           status == kHTTPRedirectSeeOther || status == kHTTPRedirectTemp ||
           status == kHTTPRedirectPerm;
}

HTTPResult HTTPGetBackend(std::string_view url, std::size_t max_bytes, URLPolicy policy)
{
    std::string current(url);
    for (int hop = 0; hop <= kMaxHTTPRedirects; ++hop)
    {
        if (!IsAllowedURL(current, policy))
        {
            return HTTPResult{.ok = false, .body = {}, .error = "Redirect URL is not allowed"};
        }
        std::string next_url;
        HTTPResult res = HTTPGetHop(current, max_bytes, next_url);
        if (res.ok || next_url.empty() || policy == URLPolicy::Paste)
        {
            return res;
        }
        current = ResolveRelativeUri(current, next_url);
    }
    return HTTPResult{.ok = false, .body = {}, .error = "Too many HTTP redirects"};
}
} // namespace detail

namespace
{
constexpr std::string_view kHttpsPrefix = "https://";
constexpr std::string_view kGithubHost = "github.com";
constexpr std::string_view kGithubAPIHost = "api.github.com";
constexpr std::string_view kGithubOwnerPrefix = "/raulcorreia7/";
constexpr std::array<std::string_view, 4> kReleaseRepos = {
    "bof3-mods",
    "bof3-enhanced",
    "bof3-classic",
    "bof3-downloads",
};
constexpr std::array<std::string_view, 3> kRedirectHosts = {
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
    "github-releases.githubusercontent.com",
};

[[nodiscard]] bool IsAllowedRepoPath(std::string_view path, std::string_view suffix,
                                     bool require_end) noexcept
{
    if (!path.starts_with(kGithubOwnerPrefix))
    {
        return false;
    }
    const std::string_view owner_path = path.substr(kGithubOwnerPrefix.size());
    const std::size_t slash = owner_path.find('/');
    if (slash == std::string_view::npos)
    {
        return false;
    }
    const std::string_view repo = owner_path.substr(0U, slash);
    const std::string_view rest = owner_path.substr(slash);
    const bool known_repo =
        std::ranges::any_of(kReleaseRepos, [repo](std::string_view name) { return name == repo; });
    if (!known_repo)
    {
        return false;
    }
    if (!rest.starts_with(suffix))
    {
        return false;
    }
    return !require_end || rest.size() == suffix.size();
}

[[nodiscard]] bool IsAllowedHostAndPath(std::string_view host, std::string_view path) noexcept
{
    if (host == kGithubHost)
    {
        return IsAllowedRepoPath(path, "/releases/", false) ||
               IsAllowedRepoPath(path, "/releases.atom", true);
    }
    if (host == kGithubAPIHost)
    {
        constexpr std::string_view kReposPrefix = "/repos";
        if (!path.starts_with(kReposPrefix))
        {
            return false;
        }
        const std::string_view repo_path = path.substr(kReposPrefix.size());
        // Stable releases use releases/latest; the prerelease channel asks for the newest
        // releases list (`releases?per_page=1`, with the query stripped before path checks).
        return IsAllowedRepoPath(repo_path, "/releases/latest", true) ||
               IsAllowedRepoPath(repo_path, "/releases", true);
    }
    if (std::ranges::find(kRedirectHosts, host) != kRedirectHosts.end())
    {
        return path.starts_with('/');
    }
    return false;
}

}

namespace
{
struct ParsedHttpsURL
{
    std::string_view authority;
    std::string_view path;
};

[[nodiscard]] std::optional<ParsedHttpsURL> ParseHttpsURL(std::string_view url,
                                                          bool allow_port_and_ipv6) noexcept
{
    if (!url.starts_with(kHttpsPrefix) || detail::HasForbiddenURLChars(url))
    {
        return std::nullopt;
    }
    const std::string_view rest = url.substr(kHttpsPrefix.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0U)
    {
        return std::nullopt;
    }
    const std::string_view authority = rest.substr(0, slash);
    const std::string_view raw_path = rest.substr(slash);
    const std::size_t query = raw_path.find('?');
    const std::string_view path_only = raw_path.substr(0U, query);
    if (authority.contains('@') || path_only.contains("..") || raw_path.contains('#') ||
        detail::HasEncodedPathTraversal(path_only))
    {
        return std::nullopt;
    }
    if (allow_port_and_ipv6)
    {
        std::string_view host;
        if (!detail::SplitHostAndPort(authority, host) || host.empty())
        {
            return std::nullopt;
        }
    }
    else if (authority.contains(':'))
    {
        return std::nullopt;
    }
    return ParsedHttpsURL{.authority = authority, .path = path_only};
}
}

bool IsAllowedReleaseURL(std::string_view url) noexcept
{
    const auto parsed = ParseHttpsURL(url, false);
    return url == kOfficialModCatalog ||
           (parsed && IsAllowedHostAndPath(parsed->authority, parsed->path));
}

bool IsAllowedUserSourceURL(std::string_view url) noexcept
{
    const auto parsed = ParseHttpsURL(url, true);
    return parsed && parsed->path.starts_with('/');
}

bool IsAllowedURL(std::string_view url, URLPolicy policy) noexcept
{
    if (policy == URLPolicy::Paste)
    {
        constexpr std::string_view secure = "https://";
        constexpr std::string_view local = "http://";
        if (!url.starts_with(secure) && !url.starts_with(local))
        {
            return false;
        }
        const auto rest = url.substr(url.starts_with(secure) ? secure.size() : local.size());
        if (rest.substr(0, rest.find('/')).find_first_of("%?#") != std::string_view::npos)
        {
            return false;
        }
        return IsAllowedUserSourceURL(url) ||
               (IsLoopbackHTTPURL(url) && !url.starts_with("http://["));
    }
    return policy == URLPolicy::UserConfigured ? IsAllowedUserSourceURL(url)
                                               : IsAllowedReleaseURL(url);
}

bool IsAllowedModStoreURL(std::string_view url) noexcept
{
    return IsAllowedReleaseURL(url);
}

HTTPResult HTTPGet(std::string_view url, std::size_t max_bytes, URLPolicy policy)
{
    if (!IsAllowedURL(url, policy))
    {
        return HTTPResult{.ok = false,
                          .body = {},
                          .error = policy == URLPolicy::UserConfigured
                                       ? "URL is not a valid HTTPS source"
                                       : "URL is not in the GitHub allowlist"};
    }
    if (max_bytes == 0U)
    {
        return HTTPResult{.ok = false, .body = {}, .error = "Invalid download size limit"};
    }
    return detail::HTTPGetBackend(url, max_bytes, policy);
}

HTTPResponse HTTPPost(std::string_view url, std::string_view post_data,
                      std::string_view content_type, std::string_view user_agent,
                      std::size_t max_bytes, URLPolicy policy)
{
    if (!IsAllowedURL(url, policy))
    {
        return {.ok = false, .status = 0, .body = {}, .error = "URL is not a valid HTTPS source"};
    }
    if (max_bytes == 0U)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Invalid response size limit"};
    }
    return detail::HTTPPostBackend(url, post_data, content_type, user_agent, max_bytes);
}

}
