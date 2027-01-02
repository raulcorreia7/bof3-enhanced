#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net
{

// Only this immutable catalog is trusted outside the release asset hosts.
inline constexpr std::string_view kOfficialModCatalog =
    "https://raw.githubusercontent.com/raulcorreia7/bof3-mods/"
    "669b44267ad4f25efb865f2bf8c0f2810785d292/catalog.toml";

inline constexpr std::size_t kDefaultMaxDownloadBytes = 16UZ * 1024UZ * 1024UZ;

struct HTTPResult
{
    bool ok = false;
    std::vector<std::byte> body;
    std::string error;
};

enum class URLPolicy : std::uint8_t
{
    /// Release assets, API metadata and catalogs from the project's GitHub repositories.
    ReleaseOnly,
    /// HTTPS URLs explicitly supplied by the user (for example their own mod catalogs).
    UserConfigured,
    Paste,
};

[[nodiscard]] bool IsAllowedURL(std::string_view url, URLPolicy policy) noexcept;
[[nodiscard]] bool IsAllowedReleaseURL(std::string_view url) noexcept;
[[nodiscard]] bool IsAllowedModStoreURL(std::string_view url) noexcept;
[[nodiscard]] bool IsAllowedUserSourceURL(std::string_view url) noexcept;

struct HTTPResponse
{
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};

[[nodiscard]] HTTPResult HTTPGet(std::string_view url,
                                 std::size_t max_bytes = kDefaultMaxDownloadBytes,
                                 URLPolicy policy = URLPolicy::ReleaseOnly);
// Sends a policy-checked POST without following redirects and never logs request or response
// bodies.
[[nodiscard]] HTTPResponse HTTPPost(std::string_view url, std::string_view post_data,
                                    std::string_view content_type, std::string_view user_agent,
                                    std::size_t max_bytes = kDefaultMaxDownloadBytes,
                                    URLPolicy policy = URLPolicy::UserConfigured);

}
