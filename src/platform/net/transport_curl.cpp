#include "platform/net/transport.h"

#include <cstddef>
#include <curl/curl.h>
#include <curl/easy.h>
#include <curl/system.h>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::net
{
namespace
{
constexpr int kMaxRedirects = 5;
constexpr long kConnectTimeoutSeconds = 10L;
constexpr long kDefaultTimeoutSeconds = 30L;
constexpr long kLargeTimeoutSeconds = 300L;
constexpr std::size_t kLargeTransferBytes = 16UZ * 1024UZ * 1024UZ;
constexpr long kHttpOk = 200L;
constexpr long kHttpMoved = 301L;
constexpr long kHttpFound = 302L;
constexpr long kHttpSeeOther = 303L;
constexpr long kHttpTempRedirect = 307L;
constexpr long kHttpPermRedirect = 308L;

struct CurlGlobalInit
{
    CurlGlobalInit() { curl_global_init(CURL_GLOBAL_DEFAULT); }
};

struct CurlHandle
{
    CURL* ptr = nullptr;

    ~CurlHandle()
    {
        if (ptr != nullptr)
        {
            curl_easy_cleanup(ptr);
        }
    }
};

struct WriteContext
{
    std::vector<std::byte>* body = nullptr;
    std::size_t max_bytes = 0U;
    bool overflow = false;
};

std::size_t WriteBodyCallback(const char* ptr, std::size_t size, std::size_t nmemb, void* userdata)
{
    auto* ctx = static_cast<WriteContext*>(userdata);
    if (ctx == nullptr || ctx->body == nullptr || size == 0U || nmemb == 0U)
    {
        return 0U;
    }
    if (nmemb > (ctx->max_bytes / size))
    {
        ctx->overflow = true;
        return 0U;
    }
    const std::size_t total = size * nmemb;
    if (ctx->body->size() > ctx->max_bytes - total)
    {
        ctx->overflow = true;
        return 0U;
    }
    const auto* raw = reinterpret_cast<const std::byte*>(ptr);
    ctx->body->insert(ctx->body->end(), raw, raw + total);
    return total;
}

[[nodiscard]] const char* ProtocolName(TransportScheme scheme) noexcept
{
    switch (scheme)
    {
    case TransportScheme::Https:
        return "https";
    case TransportScheme::Http:
        return "http";
    case TransportScheme::Sftp:
        return "sftp";
    case TransportScheme::File:
    case TransportScheme::Unknown:
        return "";
    }
    return "";
}

[[nodiscard]] bool IsRedirectCode(long code) noexcept
{
    return code == kHttpMoved || code == kHttpFound || code == kHttpSeeOther ||
           code == kHttpTempRedirect || code == kHttpPermRedirect;
}

void ConfigureCurlHandle(CURL* handle, const std::string& url, const char* proto,
                         TransportScheme scheme, std::size_t max_bytes, WriteContext& ctx)
{
    const long timeout =
        max_bytes > kLargeTransferBytes ? kLargeTimeoutSeconds : kDefaultTimeoutSeconds;
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, proto);
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutSeconds);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(handle, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(max_bytes));
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, WriteBodyCallback);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    if (scheme == TransportScheme::Https)
    {
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
    }
}

[[nodiscard]] TransferResult CheckHttpResponse(CURL* handle, std::vector<std::byte> body,
                                               std::string& redirect_out)
{
    long status = 0L;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    if (IsRedirectCode(status))
    {
        char* redirect_url = nullptr;
        curl_easy_getinfo(handle, CURLINFO_REDIRECT_URL, &redirect_url);
        if (redirect_url == nullptr || redirect_url[0] == '\0')
        {
            return {.ok = false, .body = {}, .error = "HTTP redirect missing Location header"};
        }
        redirect_out = redirect_url;
        return {.ok = false, .body = {}, .error = {}};
    }
    if (status != kHttpOk)
    {
        return {.ok = false, .body = {}, .error = std::format("Server returned HTTP {}", status)};
    }
    return {.ok = true, .body = std::move(body), .error = {}};
}

[[nodiscard]] TransferResult PerformCurlHop(const std::string& url, TransportScheme scheme,
                                            std::size_t max_bytes, std::string& redirect_out)
{
    const char* proto = ProtocolName(scheme);
    if (proto[0] == '\0')
    {
        return {.ok = false, .body = {}, .error = "Unsupported transport scheme"};
    }
    CurlHandle curl{curl_easy_init()};
    if (curl.ptr == nullptr)
    {
        return {.ok = false, .body = {}, .error = "Failed to initialize libcurl"};
    }
    std::vector<std::byte> body;
    WriteContext ctx{.body = &body, .max_bytes = max_bytes, .overflow = false};
    ConfigureCurlHandle(curl.ptr, url, proto, scheme, max_bytes, ctx);
    const CURLcode rc = curl_easy_perform(curl.ptr);
    if (ctx.overflow)
    {
        return {.ok = false, .body = {}, .error = "Download exceeded maximum allowed size"};
    }
    if (rc != CURLE_OK)
    {
        return {.ok = false,
                .body = {},
                .error = std::format("libcurl transfer failed: {}", curl_easy_strerror(rc))};
    }
    if (scheme == TransportScheme::Http || scheme == TransportScheme::Https)
    {
        return CheckHttpResponse(curl.ptr, std::move(body), redirect_out);
    }
    return {.ok = true, .body = std::move(body), .error = {}};
}

class CurlLibraryTransport final : public ITransport
{
public:
    CurlLibraryTransport() { static const CurlGlobalInit s_init{}; }

    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        return scheme == TransportScheme::Https || scheme == TransportScheme::Http ||
               scheme == TransportScheme::Sftp;
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        if (max_bytes == 0U)
        {
            return {.ok = false, .body = {}, .error = "Invalid download size limit"};
        }
        std::string current(uri);
        for (int hop = 0; hop <= kMaxRedirects; ++hop)
        {
            if (!IsAllowedTransferUri(current, policy))
            {
                return {.ok = false,
                        .body = {},
                        .error = hop == 0 ? "Source URI is not allowed by policy"
                                          : "Redirect URI is not allowed by policy"};
            }
            std::string redirect_out;
            TransferResult res =
                PerformCurlHop(current, DetectScheme(current), max_bytes, redirect_out);
            if (res.ok || redirect_out.empty())
            {
                return res;
            }
            current = std::move(redirect_out);
        }
        return {.ok = false, .body = {}, .error = "Too many HTTP redirects"};
    }
};

} // namespace

std::shared_ptr<const ITransport> MakeCurlLibraryTransport()
{
    return std::make_shared<CurlLibraryTransport>();
}

} // namespace platform::net
