#include "platform/net/http_client.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net
{
namespace
{
constexpr std::string_view kHttpsPrefix = "https://";
constexpr std::string_view kGithubHost = "github.com";
constexpr std::string_view kGithubReleasePath = "/raulcorreia7/bof3-mods/releases/";
constexpr std::array<std::string_view, 2> kRedirectHosts = {
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
};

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

[[nodiscard]] bool IsAllowedHostAndPath(std::string_view host, std::string_view path) noexcept
{
    if (host == kGithubHost)
    {
        return path.starts_with(kGithubReleasePath);
    }
    if (std::ranges::find(kRedirectHosts, host) != kRedirectHosts.end())
    {
        return path.starts_with('/');
    }
    return false;
}

}

bool IsAllowedModStoreUrl(std::string_view url) noexcept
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
    const std::string_view authority = rest.substr(0, slash);
    const std::string_view path = rest.substr(slash);
    if (authority.contains('@') || authority.contains(':') || path.contains("..") ||
        path.contains('#'))
    {
        return false;
    }
    return IsAllowedHostAndPath(authority, path);
}

}
