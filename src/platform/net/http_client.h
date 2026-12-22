#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net
{

inline constexpr std::size_t kDefaultMaxDownloadBytes = 16UZ * 1024UZ * 1024UZ;

struct HttpResult
{
    bool ok = false;
    std::vector<std::byte> body;
    std::string error;
};

enum class UrlPolicy : std::uint8_t
{
    /// Release assets, API metadata and catalogs from the project's GitHub repositories.
    ReleaseOnly,
    /// HTTPS URLs explicitly supplied by the user (for example their own mod catalogs).
    UserConfigured,
};

[[nodiscard]] bool IsAllowedUrl(std::string_view url, UrlPolicy policy) noexcept;
[[nodiscard]] bool IsAllowedReleaseUrl(std::string_view url) noexcept;
[[nodiscard]] bool IsAllowedModStoreUrl(std::string_view url) noexcept;
[[nodiscard]] bool IsAllowedUserSourceUrl(std::string_view url) noexcept;

struct HttpResponse
{
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};

[[nodiscard]] HttpResult HttpGet(std::string_view url,
                                 std::size_t max_bytes = kDefaultMaxDownloadBytes,
                                 UrlPolicy policy = UrlPolicy::ReleaseOnly);
// Sends an HTTPS POST without following redirects and never logs request or response bodies.
[[nodiscard]] HttpResponse HttpPost(std::string_view url, std::string_view post_data,
                                    std::string_view content_type, std::string_view user_agent,
                                    std::size_t max_bytes = kDefaultMaxDownloadBytes);

}
