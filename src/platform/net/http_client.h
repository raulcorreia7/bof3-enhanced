#pragma once

#include <cstddef>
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

[[nodiscard]] bool IsAllowedModStoreUrl(std::string_view url) noexcept;
[[nodiscard]] HttpResult HttpGet(std::string_view url,
                                 std::size_t max_bytes = kDefaultMaxDownloadBytes);

}
