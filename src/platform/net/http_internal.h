#pragma once

#include "platform/net/http_client.h"
#include "platform/net/transport.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net::detail
{

inline constexpr int kMaxHTTPRedirects = 5;
inline constexpr int kHTTPStatusOk = 200;
inline constexpr int kHTTPRedirectMoved = 301;
inline constexpr int kHTTPRedirectFound = 302;
inline constexpr int kHTTPRedirectSeeOther = 303;
inline constexpr int kHTTPRedirectTemp = 307;
inline constexpr int kHTTPRedirectPerm = 308;

[[nodiscard]] bool HasForbiddenURLChars(std::string_view text) noexcept;
[[nodiscard]] bool HasEncodedPathTraversal(std::string_view path) noexcept;
[[nodiscard]] bool SplitHostAndPort(std::string_view hostport,
                                    std::string_view& host_out) noexcept;

[[nodiscard]] std::string DefaultUserAgent();
[[nodiscard]] bool IsGitHubApiUrl(std::string_view url) noexcept;
[[nodiscard]] bool IsRedirectStatus(int status) noexcept;

[[nodiscard]] HTTPResult HTTPGetBackend(std::string_view url, std::size_t max_bytes,
                                        URLPolicy policy);
[[nodiscard]] HTTPResponse HTTPPostBackend(std::string_view url, std::string_view post_data,
                                           std::string_view content_type,
                                           std::string_view user_agent, std::size_t max_bytes);

[[nodiscard]] std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport();
[[nodiscard]] std::shared_ptr<const ITransport> MakePlatformFallbackTransport();

[[nodiscard]] bool ParseCurlHTTPResponse(std::vector<std::byte>& raw, std::size_t max_bytes,
                                         int& status_out, std::string& location_out);

} // namespace platform::net::detail
