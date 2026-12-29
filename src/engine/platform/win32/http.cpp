#include "engine/platform/net/http_client.h"
#include "engine/platform/net/http_internal.h"
#include "engine/platform/net/transport.h"

#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
  #define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <winhttp.h>
// clang-format on

#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::net::detail
{
namespace
{

struct WinHttpHandle
{
    HINTERNET handle = nullptr;

    ~WinHttpHandle()
    {
        if (handle != nullptr)
        {
            WinHttpCloseHandle(handle);
        }
    }
};

[[nodiscard]] std::wstring ToWideAscii(std::string_view text)
{
    std::wstring out;
    out.reserve(text.size());
    for (const char ch : text)
    {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] HTTPResult ReadWinHTTPBody(HINTERNET request, std::size_t max_bytes)
{
    HTTPResult result{};
    for (;;)
    {
        DWORD available = 0U;
        if (WinHttpQueryDataAvailable(request, &available) == FALSE)
        {
            result.error = "WinHTTP failed while checking response size";
            return result;
        }
        if (available == 0U)
        {
            break;
        }
        if (static_cast<std::size_t>(available) > max_bytes - result.body.size())
        {
            result.error = "Download exceeded maximum allowed size";
            result.body.clear();
            return result;
        }
        const std::size_t offset = result.body.size();
        result.body.resize(offset + static_cast<std::size_t>(available));
        DWORD read_bytes = 0U;
        if (WinHttpReadData(request, result.body.data() + offset, available, &read_bytes) == FALSE)
        {
            result.error = "WinHTTP failed while reading response body";
            result.body.clear();
            return result;
        }
        result.body.resize(offset + static_cast<std::size_t>(read_bytes));
    }
    result.ok = true;
    return result;
}

[[nodiscard]] std::string ReadWinHTTPHeader(HINTERNET request, DWORD field)
{
    DWORD size_bytes = 0U;
    WinHttpQueryHeaders(request, field, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER,
                        &size_bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size_bytes < sizeof(wchar_t))
    {
        return {};
    }
    std::wstring wide(size_bytes / sizeof(wchar_t), L'\0');
    if (WinHttpQueryHeaders(request, field, WINHTTP_HEADER_NAME_BY_INDEX, wide.data(), &size_bytes,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        return {};
    }
    while (!wide.empty() && wide.back() == L'\0')
    {
        wide.pop_back();
    }
    constexpr wchar_t kAsciiMax = 0x7F;
    std::string ascii;
    ascii.reserve(wide.size());
    for (const wchar_t ch : wide)
    {
        if (ch <= 0 || ch > kAsciiMax)
        {
            return {};
        }
        ascii.push_back(static_cast<char>(ch));
    }
    return ascii;
}

[[nodiscard]] HTTPResult HTTPGetWindowsHop(std::string_view url, std::size_t max_bytes,
                                           std::string& redirect_out,
                                           const StreamRequest* stream = nullptr,
                                           StreamResponse* response = nullptr)
{
    HTTPResult result{};
    const std::wstring wurl = ToWideAscii(url);
    URL_COMPONENTS comps{};
    comps.dwStructSize = sizeof(comps);
    std::vector<wchar_t> host_buf(wurl.size() + 1U, L'\0');
    std::vector<wchar_t> path_buf(wurl.size() + 1U, L'\0');
    comps.lpszHostName = host_buf.data();
    comps.dwHostNameLength = static_cast<DWORD>(host_buf.size());
    comps.lpszUrlPath = path_buf.data();
    comps.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    if (WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0U, &comps) == FALSE)
    {
        result.error = "Failed to parse HTTPS URL";
        return result;
    }

    const std::wstring wide_agent = ToWideAscii(DefaultUserAgent());
    const WinHttpHandle session{WinHttpOpen(wide_agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0U)};
    if (session.handle == nullptr)
    {
        result.error = "Failed to open WinHTTP session";
        return result;
    }
    constexpr int kConnectTimeoutMs = 10000;
    constexpr int kTransferTimeoutMs = 30000;
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kTransferTimeoutMs,
                       kTransferTimeoutMs);

    const WinHttpHandle conn{WinHttpConnect(session.handle, host_buf.data(), comps.nPort, 0U)};
    if (conn.handle == nullptr)
    {
        result.error = "Failed to connect to GitHub";
        return result;
    }

    const WinHttpHandle req{WinHttpOpenRequest(
        conn.handle, L"GET", path_buf.data(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        stream && comps.nScheme == INTERNET_SCHEME_HTTP ? 0U : WINHTTP_FLAG_SECURE)};
    if (req.handle == nullptr)
    {
        result.error = "Failed to create HTTPS request";
        return result;
    }
    // GitHub's API requires a User-Agent and returns JSON for the release endpoint.
    // Scope GitHub API headers strictly to api.github.com so asset redirects stay clean.
    std::wstring req_headers = L"User-Agent: " + wide_agent + L"\r\n";
    if (stream)
    {
        if (stream->offset)
        {
            req_headers += L"Range: " + ToWideAscii(stream->Range()) + L"\r\n";
        }
        if (!stream->if_match.empty())
        {
            req_headers += L"If-Match: " + ToWideAscii(stream->if_match) + L"\r\n";
        }
    }
    else if (IsGitHubApiUrl(url))
    {
        req_headers += L"Accept: application/vnd.github+json\r\n"
                       L"X-GitHub-Api-Version: 2022-11-28\r\n";
    }
    if (WinHttpAddRequestHeaders(req.handle, req_headers.c_str(), static_cast<DWORD>(-1L),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE) == FALSE)
    {
        result.error = "Failed to set HTTPS request headers";
        return result;
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                     sizeof(redirect_policy));
    if (WinHttpSendRequest(req.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, WINHTTP_NO_REQUEST_DATA,
                           0U, 0U, 0U) == FALSE ||
        WinHttpReceiveResponse(req.handle, nullptr) == FALSE)
    {
        result.error = "HTTPS request to GitHub failed";
        return result;
    }

    DWORD status = 0U;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        result.error = "Failed to read HTTP status from GitHub";
        return result;
    }
    if (stream && response)
    {
        response->status = static_cast<int>(status);
        response->etag = ReadWinHTTPHeader(req.handle, WINHTTP_QUERY_ETAG);
        response->content_range = ReadWinHTTPHeader(req.handle, WINHTTP_QUERY_CONTENT_RANGE);
        if (status != (stream->offset ? 206U : 200U))
        {
            result.error = std::format("Unexpected HTTP status {}", status);
            return result;
        }
        return ReadWinHTTPBody(req.handle, max_bytes);
    }
    if (IsRedirectStatus(static_cast<int>(status)))
    {
        redirect_out = ReadWinHTTPHeader(req.handle, WINHTTP_QUERY_LOCATION);
        if (redirect_out.empty())
        {
            result.error = "GitHub redirect missing Location header";
        }
        return result;
    }
    constexpr DWORD kHTTPForbidden = 403U;
    constexpr DWORD kHTTPTooManyRequests = 429U;
    if (status == kHTTPForbidden || status == kHTTPTooManyRequests)
    {
        result.error = std::format("GitHub API rate limit reached (HTTP {})", status);
        return result;
    }
    if (status != static_cast<DWORD>(kHTTPStatusOk))
    {
        result.error = std::format("GitHub returned HTTP {}", status);
        return result;
    }
    return ReadWinHTTPBody(req.handle, max_bytes);
}

class WinHttpFallbackTransport final : public ITransport
{
public:
    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        return scheme == TransportScheme::Https;
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        if (!IsAllowedTransferUri(uri, policy))
        {
            return {.ok = false, .body = {}, .error = "Source URI is not allowed by policy"};
        }
        if (DetectScheme(uri) != TransportScheme::Https)
        {
            return {.ok = false, .body = {}, .error = "Unsupported transport scheme"};
        }
        return FetchHttpsViaHTTPGet(uri, max_bytes, policy);
    }
};

} // namespace

StreamResponse GetStreamBackend(const std::string& url, StreamRequest request)
{
    StreamResponse response;
    std::string redirect;
    auto result = HTTPGetWindowsHop(url, request.max_bytes, redirect, &request, &response);
    response.body = std::move(result.body);
    response.error = std::move(result.error);
    return response;
}

HTTPResult HTTPGetHop(std::string_view url, std::size_t max_bytes, std::string& redirect_out)
{
    return HTTPGetWindowsHop(url, max_bytes, redirect_out);
}

HTTPResponse HTTPPostBackend(std::string_view url, std::string_view post_data,
                             std::string_view content_type, std::string_view user_agent,
                             std::size_t max_bytes)
{
    const std::wstring wurl = ToWideAscii(url);
    URL_COMPONENTS comps{};
    comps.dwStructSize = sizeof(comps);
    std::vector<wchar_t> host_buf(wurl.size() + 1U, L'\0');
    std::vector<wchar_t> path_buf(wurl.size() + 1U, L'\0');
    comps.lpszHostName = host_buf.data();
    comps.dwHostNameLength = static_cast<DWORD>(host_buf.size());
    comps.lpszUrlPath = path_buf.data();
    comps.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    if (WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0U, &comps) == FALSE ||
        comps.nScheme != INTERNET_SCHEME_HTTPS || host_buf[0] == L'\0')
    {
        return {.ok = false, .status = 0, .body = {}, .error = "URL is not a valid HTTPS source"};
    }
    const WinHttpHandle session{WinHttpOpen(L"bof3-enhanced", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0U)};
    if (session.handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to initialize WinHTTP"};
    }
    constexpr int kConnectTimeoutMs = 10000;
    constexpr int kRequestTimeoutMs = 30000;
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kRequestTimeoutMs,
                       kRequestTimeoutMs);
    const WinHttpHandle conn{WinHttpConnect(session.handle, host_buf.data(), comps.nPort, 0U)};
    if (conn.handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to connect over HTTPS"};
    }
    const WinHttpHandle req{WinHttpOpenRequest(conn.handle, L"POST", path_buf.data(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE)};
    if (req.handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to create HTTPS request"};
    }
    std::wstring headers;
    if (!user_agent.empty())
    {
        headers += L"User-Agent: " + ToWideAscii(user_agent) + L"\r\n";
    }
    if (!content_type.empty())
    {
        headers += L"Content-Type: " + ToWideAscii(content_type) + L"\r\n";
    }
    if (!headers.empty())
    {
        WinHttpAddRequestHeaders(req.handle, headers.c_str(), static_cast<DWORD>(-1L),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                     sizeof(redirect_policy));
    const DWORD body_len = static_cast<DWORD>(post_data.size());
    void* body_ptr =
        post_data.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(post_data.data());
    if (WinHttpSendRequest(req.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, body_ptr, body_len,
                           body_len, 0U) == FALSE ||
        WinHttpReceiveResponse(req.handle, nullptr) == FALSE)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "HTTPS POST request failed"};
    }
    DWORD status = 0U;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to read HTTP status"};
    }
    HTTPResult res = ReadWinHTTPBody(req.handle, max_bytes);
    if (!res.ok)
    {
        return {.ok = false, .status = 0, .body = {}, .error = std::move(res.error)};
    }
    return {.ok = status > 0U,
            .status = static_cast<int>(status),
            .body = BytesToString(res.body),
            .error = {}};
}

std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport()
{
    return nullptr;
}

std::shared_ptr<const ITransport> MakePlatformFallbackTransport()
{
    return std::make_shared<WinHttpFallbackTransport>();
}

} // namespace platform::net::detail
