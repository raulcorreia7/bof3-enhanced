#pragma once

#include "engine/platform/net/http_client.h"
#include "engine/platform/net/transport.h"

#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::net::detail
{

inline constexpr int kMaxHTTPRedirects = 5;
inline constexpr std::size_t kMaxHTTPHeaderBytes = 64UZ * 1024UZ;
inline constexpr int kHTTPStatusOk = 200;
inline constexpr int kHTTPRedirectMoved = 301;
inline constexpr int kHTTPRedirectFound = 302;
inline constexpr int kHTTPRedirectSeeOther = 303;
inline constexpr int kHTTPRedirectTemp = 307;
inline constexpr int kHTTPRedirectPerm = 308;

[[nodiscard]] inline std::size_t PipeCapBytes(std::size_t max_bytes) noexcept
{
    return max_bytes > std::numeric_limits<std::size_t>::max() - kMaxHTTPHeaderBytes
               ? std::numeric_limits<std::size_t>::max()
               : max_bytes + kMaxHTTPHeaderBytes;
}

[[nodiscard]] inline std::string BytesToString(const std::vector<std::byte>& bytes)
{
    std::string text;
    if (!bytes.empty())
    {
        text.resize(bytes.size());
        std::memcpy(text.data(), bytes.data(), bytes.size());
    }
    return text;
}

[[nodiscard]] bool HasForbiddenURLChars(std::string_view text) noexcept;
[[nodiscard]] bool HasEncodedPathTraversal(std::string_view path) noexcept;
[[nodiscard]] bool SplitHostAndPort(std::string_view hostport, std::string_view& host_out) noexcept;

[[nodiscard]] std::string DefaultUserAgent();
[[nodiscard]] bool IsGitHubApiUrl(std::string_view url) noexcept;
[[nodiscard]] bool IsRedirectStatus(int status) noexcept;

[[nodiscard]] std::unique_ptr<PendingStream> BeginBrowserStream(const std::string& url,
                                                                StreamRequest request);
[[nodiscard]] StreamResponse GetStreamBackend(const std::string& url, StreamRequest request);

[[nodiscard]] HTTPResult HTTPGetHop(std::string_view url, std::size_t max_bytes,
                                    std::string& redirect_out);
[[nodiscard]] HTTPResult HTTPGetBackend(std::string_view url, std::size_t max_bytes,
                                        URLPolicy policy);

[[nodiscard]] inline TransferResult
FetchHttpsViaHTTPGet(std::string_view uri, std::size_t max_bytes, TransferPolicy policy)
{
    const URLPolicy url_policy = policy == TransferPolicy::UserConfigured
                                     ? URLPolicy::UserConfigured
                                     : URLPolicy::ReleaseOnly;
    HTTPResult res = HTTPGet(uri, max_bytes, url_policy);
    return {.ok = res.ok, .body = std::move(res.body), .error = std::move(res.error)};
}

[[nodiscard]] HTTPResponse HTTPPostBackend(std::string_view url, std::string_view post_data,
                                           std::string_view content_type,
                                           std::string_view user_agent, std::size_t max_bytes);

[[nodiscard]] std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport();
[[nodiscard]] std::shared_ptr<const ITransport> MakePlatformFallbackTransport();

[[nodiscard]] bool ParseCurlHTTPResponse(std::vector<std::byte>& raw, std::size_t max_bytes,
                                         int& status_out, std::string& location_out,
                                         StreamResponse* stream = nullptr);

} // namespace platform::net::detail
