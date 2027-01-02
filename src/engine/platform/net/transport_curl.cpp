#include "engine/core/text/strings.h"
#include "engine/platform/net/http_client.h"
#include "engine/platform/net/http_internal.h"
#include "engine/platform/net/transport.h"

#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <curl/curl.h>
#include <curl/curlver.h>
#include <curl/easy.h>
#include <curl/system.h>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace platform::net
{
namespace
{
constexpr int kMaxRedirects = 5;
constexpr int kMaxRetries = 2;
constexpr int kRetryBackoffStepMs = 100;
constexpr long kConnectTimeoutSeconds = 10L;
constexpr long kLowSpeedLimitBytesPerSec = 1024L;
constexpr long kLowSpeedTimeSeconds = 15L;
constexpr long kHTTPInfoMin = 100L;
constexpr long kHTTPInfoMax = 199L;
constexpr long kHTTPOk = 200L;
constexpr long kHTTPPartialContent = 206L;
constexpr long kHTTPMoved = 301L;
constexpr long kHTTPFound = 302L;
constexpr long kHTTPSeeOther = 303L;
constexpr long kHTTPTempRedirect = 307L;
constexpr long kHTTPPermRedirect = 308L;
constexpr long kHTTPForbidden = 403L;
constexpr long kHTTPTooManyRequests = 429L;
constexpr long kHTTPBadGateway = 502L;
constexpr long kHTTPServiceUnavailable = 503L;
constexpr long kHTTPGatewayTimeout = 504L;
constexpr std::size_t kMaxEagerReserveBytes = 1UZ << 20;
constexpr int kMaxRetryAfterSeconds = 3;

struct CurlSlist
{
    curl_slist* head = nullptr;

    ~CurlSlist()
    {
        if (head != nullptr)
        {
            curl_slist_free_all(head);
        }
    }
};

struct CurlGlobalInit
{
    CurlGlobalInit() { curl_global_init(CURL_GLOBAL_DEFAULT); }
};

struct CurlShare
{
    std::array<std::mutex, CURL_LOCK_DATA_LAST> mutexes{};
    CURLSH* ptr = nullptr;

    static void Lock(CURL*, curl_lock_data data, curl_lock_access, void* userdata)
    {
        auto* self = static_cast<CurlShare*>(userdata);
        const auto index = static_cast<std::size_t>(data);
        if (self != nullptr && index < self->mutexes.size())
        {
            self->mutexes[index].lock();
        }
    }

    static void Unlock(CURL*, curl_lock_data data, void* userdata)
    {
        auto* self = static_cast<CurlShare*>(userdata);
        const auto index = static_cast<std::size_t>(data);
        if (self != nullptr && index < self->mutexes.size())
        {
            self->mutexes[index].unlock();
        }
    }

    CurlShare()
    {
        static const CurlGlobalInit s_init{};
        ptr = curl_share_init();
        if (ptr == nullptr)
        {
            return;
        }
        curl_share_setopt(ptr, CURLSHOPT_USERDATA, this);
        curl_share_setopt(ptr, CURLSHOPT_LOCKFUNC, Lock);
        curl_share_setopt(ptr, CURLSHOPT_UNLOCKFUNC, Unlock);
        // Do not share CURL_LOCK_DATA_CONNECT across threads: libcurl 8.24.0 hits a NULL deref
        // SEGV in curl_multi_perform under concurrent easy handles (7/20 repro with ASan).
        // Each thread-local CURL* already keeps its own persistent TCP/TLS connection pool.
#if defined(LIBCURL_VERSION_NUM) && LIBCURL_VERSION_NUM >= 0x070a03
        curl_share_setopt(ptr, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        curl_share_setopt(ptr, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
#endif
    }

    ~CurlShare()
    {
        if (ptr != nullptr)
        {
            curl_share_cleanup(ptr);
        }
    }

    CurlShare(const CurlShare&) = delete;
    CurlShare& operator=(const CurlShare&) = delete;
    CurlShare(CurlShare&&) = delete;
    CurlShare& operator=(CurlShare&&) = delete;
};

[[nodiscard]] std::shared_ptr<CurlShare> GetCurlShare()
{
    static const std::shared_ptr<CurlShare> s_share = std::make_shared<CurlShare>();
    return s_share;
}

struct ThreadCurlHandle
{
    // Declared before ptr so curl_easy_cleanup always runs before curl_share_cleanup.
    std::shared_ptr<CurlShare> share;
    CURL* ptr = nullptr;

    CURL* Acquire()
    {
        if (!share)
        {
            share = GetCurlShare();
        }
        if (ptr == nullptr)
        {
            ptr = curl_easy_init();
        }
        else
        {
            curl_easy_reset(ptr);
        }
        if (ptr != nullptr && share && share->ptr != nullptr)
        {
            curl_easy_setopt(ptr, CURLOPT_SHARE, share->ptr);
        }
        return ptr;
    }

    ~ThreadCurlHandle()
    {
        // We never call curl_global_cleanup(), and share outlives ptr by member order.
        if (ptr != nullptr)
        {
            curl_easy_cleanup(ptr);
        }
    }
};

[[nodiscard]] CURL* AcquireThreadCurlHandle()
{
    thread_local ThreadCurlHandle s_handle{};
    return s_handle.Acquire();
}

struct WriteContext
{
    std::vector<std::byte>* body = nullptr;
    std::size_t max_bytes = 0U;
    std::size_t resume_base = 0U;
    StreamResponse* stream = nullptr;
    bool sent_range = false;
    bool overflow = false;
    bool range_mismatch = false;
    bool accept_ranges_none = false;
    bool rate_limited = false;
    long header_status = 0L;
    bool has_content_range = false;
    std::optional<std::size_t> content_length = std::nullopt;
    std::optional<std::size_t> content_range_start = std::nullopt;
    std::optional<std::size_t> content_range_total = std::nullopt;
    std::optional<int> retry_after_seconds = std::nullopt;

    void ResetResponseHeaders() noexcept
    {
        header_status = 0L;
        rate_limited = false;
        has_content_range = false;
        content_length.reset();
        content_range_start.reset();
        content_range_total.reset();
        retry_after_seconds.reset();
    }
};

[[nodiscard]] std::string_view TrimOws(std::string_view text) noexcept
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    {
        text.remove_prefix(1U);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
    {
        text.remove_suffix(1U);
    }
    return text;
}

[[nodiscard]] std::optional<long> ParseHTTPStatusLine(std::string_view line) noexcept
{
    const std::size_t space = line.find(' ');
    if (space == std::string_view::npos)
    {
        return std::nullopt;
    }
    std::string_view rest = TrimOws(line.substr(space + 1U));
    const std::size_t end = rest.find(' ');
    if (end != std::string_view::npos)
    {
        rest = rest.substr(0U, end);
    }
    long status = 0L;
    const auto [ptr, ec] = std::from_chars(rest.data(), rest.data() + rest.size(), status);
    if (ec != std::errc{} || ptr != rest.data() + rest.size())
    {
        return std::nullopt;
    }
    return status;
}

void ParseContentRangeHeader(std::string_view value, WriteContext& ctx) noexcept
{
    constexpr std::string_view kBytesPrefix = "bytes ";
    if (value.size() <= kBytesPrefix.size() ||
        !core::string::EqualsIgnoreCaseAscii(value.substr(0U, kBytesPrefix.size()), kBytesPrefix))
    {
        return;
    }
    const std::string_view spec = TrimOws(value.substr(kBytesPrefix.size()));
    const std::size_t dash = spec.find('-');
    const std::size_t slash = spec.find('/');
    if (dash == std::string_view::npos || slash == std::string_view::npos || slash <= dash)
    {
        return;
    }
    const auto start = core::string::ParseInt<std::size_t>(spec.substr(0U, dash));
    const auto end = core::string::ParseInt<std::size_t>(spec.substr(dash + 1U, slash - dash - 1U));
    if (!start || !end || *start > *end)
    {
        return;
    }
    const std::string_view total_text = spec.substr(slash + 1U);
    std::optional<std::size_t> total;
    if (total_text != "*")
    {
        total = core::string::ParseInt<std::size_t>(total_text);
        if (!total || *end >= *total)
        {
            return;
        }
    }
    ctx.has_content_range = true;
    ctx.content_range_start = start;
    ctx.content_range_total = total;
}

[[nodiscard]] bool FinalizeResponseHeaders(WriteContext& ctx)
{
    if (ctx.header_status >= kHTTPInfoMin && ctx.header_status <= kHTTPInfoMax)
    {
        return true;
    }
    if (ctx.header_status == kHTTPOk)
    {
        // A 200 OK response always starts from byte 0, even on retries.
        ctx.body->clear();
        ctx.resume_base = 0U;
        if (ctx.content_length.has_value())
        {
            if (*ctx.content_length > ctx.max_bytes)
            {
                ctx.overflow = true;
                return false;
            }
            const std::size_t reserve_target = std::min(*ctx.content_length, kMaxEagerReserveBytes);
            if (reserve_target > ctx.body->capacity())
            {
                ctx.body->reserve(reserve_target);
            }
        }
        return true;
    }
    if (ctx.header_status == kHTTPPartialContent && ctx.sent_range)
    {
        if (!ctx.has_content_range || !ctx.content_range_start.has_value())
        {
            ctx.range_mismatch = true;
            return false;
        }
        if (*ctx.content_range_start == 0U && ctx.resume_base != 0U)
        {
            ctx.body->clear();
            ctx.resume_base = 0U;
        }
        else if (*ctx.content_range_start != ctx.resume_base)
        {
            ctx.range_mismatch = true;
            return false;
        }
        std::size_t reserve_target = 0U;
        if (ctx.content_range_total.has_value())
        {
            if (*ctx.content_range_total > ctx.max_bytes)
            {
                ctx.overflow = true;
                return false;
            }
            reserve_target = *ctx.content_range_total;
        }
        else if (ctx.content_length.has_value())
        {
            if (ctx.resume_base > ctx.max_bytes ||
                *ctx.content_length > ctx.max_bytes - ctx.resume_base)
            {
                ctx.overflow = true;
                return false;
            }
            reserve_target = ctx.resume_base + *ctx.content_length;
        }
        const std::size_t capped_reserve = std::min(reserve_target, kMaxEagerReserveBytes);
        if (capped_reserve > ctx.body->capacity())
        {
            ctx.body->reserve(capped_reserve);
        }
    }
    return true;
}

std::size_t HeaderCallback(char* buffer, std::size_t size, std::size_t nitems, void* userdata)
{
    auto* ctx = static_cast<WriteContext*>(userdata);
    if (ctx == nullptr || ctx->body == nullptr || size == 0U || nitems == 0U)
    {
        return 0U;
    }
    const std::size_t total = size * nitems;
    std::string_view line(buffer, total);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
    {
        line.remove_suffix(1U);
    }
    if (line.starts_with("HTTP/"))
    {
        ctx->ResetResponseHeaders();
        if (ctx->stream)
        {
            ctx->stream->etag.clear();
            ctx->stream->content_range.clear();
        }
        if (const auto status = ParseHTTPStatusLine(line))
        {
            ctx->header_status = *status;
        }
        return total;
    }
    if (line.empty())
    {
        return ctx->stream || FinalizeResponseHeaders(*ctx) ? total : 0U;
    }
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos)
    {
        return total;
    }
    const std::string_view name = TrimOws(line.substr(0U, colon));
    const std::string_view value = TrimOws(line.substr(colon + 1U));
    if (ctx->stream && core::string::EqualsIgnoreCaseAscii(name, "ETag"))
    {
        ctx->stream->etag = value;
    }
    else if (ctx->stream && core::string::EqualsIgnoreCaseAscii(name, "Content-Range"))
    {
        ctx->stream->content_range = value;
    }
    else if (ctx->stream && ctx->sent_range &&
             core::string::EqualsIgnoreCaseAscii(name, "Content-Encoding") &&
             !core::string::EqualsIgnoreCaseAscii(value, "identity"))
    {
        return 0U;
    }
    else if (core::string::EqualsIgnoreCaseAscii(name, "Content-Length"))
    {
        ctx->content_length = core::string::ParseInt<std::size_t>(value);
    }
    else if (core::string::EqualsIgnoreCaseAscii(name, "Content-Range"))
    {
        ParseContentRangeHeader(value, *ctx);
    }
    else if (core::string::EqualsIgnoreCaseAscii(name, "Accept-Ranges") &&
             core::string::EqualsIgnoreCaseAscii(value, "none"))
    {
        ctx->accept_ranges_none = true;
    }
    else if (core::string::EqualsIgnoreCaseAscii(name, "X-RateLimit-Remaining") && value == "0")
    {
        ctx->rate_limited = true;
    }
    else if (core::string::EqualsIgnoreCaseAscii(name, "Retry-After"))
    {
        if (const auto secs = core::string::ParseInt<std::size_t>(value))
        {
            ctx->retry_after_seconds =
                static_cast<int>(std::min(*secs, static_cast<std::size_t>(kMaxRetryAfterSeconds)));
        }
    }
    return total;
}

std::size_t WriteBodyCallback(const char* ptr, std::size_t size, std::size_t nmemb, void* userdata)
{
    auto* ctx = static_cast<WriteContext*>(userdata);
    if (ctx == nullptr || ctx->body == nullptr || size == 0U || nmemb == 0U)
    {
        return 0U;
    }
    if (ctx->stream && ctx->header_status != (ctx->sent_range ? kHTTPPartialContent : kHTTPOk))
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
    case TransportScheme::HTTP:
        return "http";
    case TransportScheme::Sftp:
        return "sftp";
    case TransportScheme::File:
    case TransportScheme::Unknown:
        return "";
    }
    return "";
}

#if !(defined(LIBCURL_VERSION_NUM) && LIBCURL_VERSION_NUM >= 0x075500)
[[nodiscard]] long ProtocolBitmask(TransportScheme scheme) noexcept
{
    switch (scheme)
    {
    case TransportScheme::Https:
        return CURLPROTO_HTTPS;
    case TransportScheme::HTTP:
        return CURLPROTO_HTTP;
    case TransportScheme::Sftp:
        return CURLPROTO_SFTP;
    case TransportScheme::File:
    case TransportScheme::Unknown:
        return 0L;
    }
    return 0L;
}
#endif

[[nodiscard]] bool IsRedirectCode(long code) noexcept
{
    return code == kHTTPMoved || code == kHTTPFound || code == kHTTPSeeOther ||
           code == kHTTPTempRedirect || code == kHTTPPermRedirect;
}

[[nodiscard]] bool IsTransientHTTPStatus(long status) noexcept
{
    return status == kHTTPBadGateway || status == kHTTPServiceUnavailable ||
           status == kHTTPGatewayTimeout;
}

[[nodiscard]] bool IsRetryableCurlError(CURLcode rc) noexcept
{
    switch (rc)
    {
    case CURLE_PARTIAL_FILE:
    case CURLE_RECV_ERROR:
    case CURLE_SEND_ERROR:
    case CURLE_GOT_NOTHING:
#if defined(LIBCURL_VERSION_NUM) && LIBCURL_VERSION_NUM >= 0x073100
    case CURLE_HTTP2_STREAM:
#endif
        return true;
    default:
        return false;
    }
}

void ConfigureCurlHandle(CURL* handle, const std::string& url, const char* proto,
                         TransportScheme scheme, std::size_t max_bytes, WriteContext& ctx)
{
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
#if defined(LIBCURL_VERSION_NUM) && LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, proto);
#else
    (void)proto;
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS, ProtocolBitmask(scheme));
#endif
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutSeconds);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, kLowSpeedLimitBytesPerSec);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, kLowSpeedTimeSeconds);
    curl_easy_setopt(handle, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(max_bytes));
    curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, HeaderCallback);
    curl_easy_setopt(handle, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, WriteBodyCallback);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    if (scheme == TransportScheme::Https || scheme == TransportScheme::HTTP)
    {
        curl_easy_setopt(handle, CURLOPT_TCP_NODELAY, 1L);
        curl_easy_setopt(handle, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_2TLS));
        curl_easy_setopt(handle, CURLOPT_BUFFERSIZE, 64L * 1024L);
        const std::string agent = detail::DefaultUserAgent();
        curl_easy_setopt(handle, CURLOPT_USERAGENT, agent.c_str());
    }
    if (scheme == TransportScheme::Https)
    {
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
    }
}

[[nodiscard]] TransferResult CheckHTTPResponse(CURL* handle, std::vector<std::byte> body,
                                               const WriteContext& ctx, std::string& redirect_out)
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
    if (status == kHTTPPartialContent && ctx.sent_range)
    {
        if (ctx.range_mismatch || !ctx.has_content_range)
        {
            return {.ok = false, .body = {}, .error = "Invalid partial HTTP response"};
        }
        if (ctx.content_range_total.has_value() && body.size() != *ctx.content_range_total)
        {
            return {.ok = false, .body = {}, .error = "Incomplete partial HTTP response"};
        }
        return {.ok = true, .body = std::move(body), .error = {}};
    }
    if ((status == kHTTPForbidden && ctx.rate_limited) || status == kHTTPTooManyRequests)
    {
        return {.ok = false,
                .body = {},
                .error = std::format("GitHub API rate limit reached (HTTP {})", status)};
    }
    if (status != kHTTPOk)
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
    const bool is_http = scheme == TransportScheme::HTTP || scheme == TransportScheme::Https;
    const int max_attempts = is_http ? (kMaxRetries + 1) : 1;
    std::vector<std::byte> body;
    bool accept_ranges_none = false;
    int next_retry_delay_ms = 0;

    for (int attempt = 0; attempt < max_attempts; ++attempt)
    {
        if (attempt > 0)
        {
            const int delay_ms =
                next_retry_delay_ms > 0 ? next_retry_delay_ms : kRetryBackoffStepMs * attempt;
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
            next_retry_delay_ms = 0;
        }
        CURL* handle = AcquireThreadCurlHandle();
        if (handle == nullptr)
        {
            return {.ok = false, .body = {}, .error = "Failed to initialize libcurl"};
        }
        const bool send_range = is_http && !body.empty() && !accept_ranges_none;
        if (!send_range)
        {
            body.clear();
        }
        WriteContext ctx{
            .body = &body,
            .max_bytes = max_bytes,
            .resume_base = body.size(),
            .sent_range = send_range,
            .accept_ranges_none = accept_ranges_none,
        };
        ConfigureCurlHandle(handle, url, proto, scheme, max_bytes, ctx);
        CurlSlist api_headers{};
        if (is_http && detail::IsGitHubApiUrl(url))
        {
            api_headers.head =
                curl_slist_append(api_headers.head, "Accept: application/vnd.github+json");
            api_headers.head =
                curl_slist_append(api_headers.head, "X-GitHub-Api-Version: 2022-11-28");
            curl_easy_setopt(handle, CURLOPT_HTTPHEADER, api_headers.head);
        }
        std::string range_header;
        if (send_range)
        {
            range_header = std::format("{}-", body.size());
            curl_easy_setopt(handle, CURLOPT_RANGE, range_header.c_str());
        }
        const CURLcode rc = curl_easy_perform(handle);
        accept_ranges_none = ctx.accept_ranges_none;
        if (ctx.overflow)
        {
            return {.ok = false, .body = {}, .error = "Download exceeded maximum allowed size"};
        }
        if (ctx.range_mismatch)
        {
            return {
                .ok = false, .body = {}, .error = "Server returned invalid Content-Range response"};
        }
        if (rc == CURLE_OK)
        {
            if (is_http)
            {
                long status = 0L;
                curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
                if (attempt + 1 < max_attempts && IsTransientHTTPStatus(status))
                {
                    body.clear();
                    if (ctx.retry_after_seconds.has_value() && *ctx.retry_after_seconds > 0)
                    {
                        next_retry_delay_ms = *ctx.retry_after_seconds * 1000;
                    }
                    continue;
                }
                return CheckHTTPResponse(handle, std::move(body), ctx, redirect_out);
            }
            return {.ok = true, .body = std::move(body), .error = {}};
        }
        if (attempt + 1 < max_attempts && IsRetryableCurlError(rc))
        {
            if (body.size() >= max_bytes)
            {
                return {.ok = false, .body = {}, .error = "Download exceeded maximum allowed size"};
            }
            continue;
        }
        return {.ok = false,
                .body = {},
                .error = std::format("libcurl transfer failed: {}", curl_easy_strerror(rc))};
    }
    return {.ok = false, .body = {}, .error = "libcurl transfer failed"};
}

class CurlLibraryTransport final : public ITransport
{
public:
    CurlLibraryTransport() { (void)GetCurlShare(); }

    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        return scheme == TransportScheme::Https || scheme == TransportScheme::HTTP ||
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

namespace detail
{
// A stalled peer may leave the easy progress callback idle for a second. Poll only on the
// speculative reader and retain its connection pool for the lifetime of that thread.
static CURLcode PerformStream(CURL* handle, const std::function<bool()>& cancelled)
{
    if (!cancelled)
    {
        return curl_easy_perform(handle);
    }
    thread_local const std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> pool(
        curl_multi_init(), curl_multi_cleanup);
    if (!pool || curl_multi_add_handle(pool.get(), handle) != CURLM_OK)
    {
        return CURLE_FAILED_INIT;
    }
    CURLcode result = CURLE_ABORTED_BY_CALLBACK;
    int running = 0;
    while (!cancelled() && curl_multi_perform(pool.get(), &running) == CURLM_OK)
    {
        if (!running)
        {
            int remaining = 0;
            if (const auto* message = curl_multi_info_read(pool.get(), &remaining))
            {
                result = message->data.result;
            }
            break;
        }
        if (curl_multi_poll(pool.get(), nullptr, 0, 10, nullptr) != CURLM_OK)
        {
            break;
        }
    }
    curl_multi_remove_handle(pool.get(), handle);
    return result;
}

StreamResponse GetStreamBackend(const std::string& url, StreamRequest request)
{
    CURL* handle = AcquireThreadCurlHandle();
    if (!handle)
    {
        return {.error = "Failed to initialize libcurl"};
    }
    StreamResponse result;
    result.body.reserve(std::min(request.max_bytes, kMaxEagerReserveBytes));
    WriteContext ctx{.body = &result.body,
                     .max_bytes = request.max_bytes,
                     .stream = &result,
                     .sent_range = request.offset.has_value()};
    const auto scheme = DetectScheme(url);
    ConfigureCurlHandle(handle, url, ProtocolName(scheme), scheme, request.max_bytes, ctx);
    CurlSlist headers{};
    if (request.offset)
    {
        const auto range = request.Range();
        if (curl_easy_setopt(handle, CURLOPT_RANGE, range.c_str() + sizeof("bytes=") - 1U) !=
            CURLE_OK)
        {
            return {.error = "Cannot set HTTP byte range"};
        }
    }
    if (!request.if_match.empty())
    {
        headers.head =
            curl_slist_append(nullptr, std::format("If-Match: {}", request.if_match).c_str());
        if (!headers.head || curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.head) != CURLE_OK)
        {
            return {.error = "Cannot set HTTP validator"};
        }
    }
    if (!request.offset && request.accept_encoding)
    {
        const auto features = curl_version_info(CURLVERSION_NOW)->features;
        const bool gzip = (features & CURL_VERSION_LIBZ) != 0;
#ifdef CURL_VERSION_ZSTD
        const bool zstd = (features & CURL_VERSION_ZSTD) != 0;
#else
        const bool zstd = false;
#endif
        const char* coding = zstd ? (gzip ? "zstd, gzip" : "zstd") : (gzip ? "gzip" : "identity");
        curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, coding);
        // Content-Length is encoded. The write callback independently caps decoded bytes.
        curl_easy_setopt(handle, CURLOPT_MAXFILESIZE_LARGE,
                         static_cast<curl_off_t>(PipeCapBytes(request.max_bytes)));
    }
    const auto rc = PerformStream(handle, request.cancelled);
    result.status = static_cast<int>(ctx.header_status);
    if (rc != CURLE_OK)
    {
        result.error = curl_easy_strerror(rc);
        result.body.clear();
    }
    return result;
}

std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport()
{
    return std::make_shared<CurlLibraryTransport>();
}
} // namespace detail

namespace
{
void ConfigureCurlPost(CURL* handle, const std::string& url, const std::string& post_body,
                       std::string_view content_type, const std::string& agent,
                       std::size_t max_bytes, WriteContext& ctx, CurlSlist& headers)
{
    const auto scheme = DetectScheme(url);
    ConfigureCurlHandle(handle, url, ProtocolName(scheme), scheme, max_bytes, ctx);
    curl_easy_setopt(handle, CURLOPT_POST, 1L);
    curl_easy_setopt(handle, CURLOPT_POSTFIELDS, post_body.c_str());
    curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE,
                     static_cast<curl_off_t>(post_body.size()));
    if (!agent.empty())
    {
        curl_easy_setopt(handle, CURLOPT_USERAGENT, agent.c_str());
    }
    if (!content_type.empty())
    {
        const std::string header = std::format("Content-Type: {}", content_type);
        headers.head = curl_slist_append(headers.head, header.c_str());
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.head);
    }
}
} // namespace

namespace detail
{
HTTPResponse HTTPPostBackend(std::string_view url, std::string_view post_data,
                             std::string_view content_type, std::string_view user_agent,
                             std::size_t max_bytes)
{
    CURL* handle = AcquireThreadCurlHandle();
    if (handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to initialize libcurl"};
    }
    const std::string url_str(url);
    const std::string post_body(post_data);
    const std::string agent_str(user_agent);
    std::vector<std::byte> body;
    WriteContext ctx{.body = &body, .max_bytes = max_bytes};
    CurlSlist headers{};
    ConfigureCurlPost(handle, url_str, post_body, content_type, agent_str, max_bytes, ctx, headers);
    const CURLcode rc = curl_easy_perform(handle);
    if (ctx.overflow)
    {
        return {.ok = false,
                .status = 0,
                .body = {},
                .error = "Response exceeded maximum allowed size"};
    }
    if (rc != CURLE_OK)
    {
        return {.ok = false,
                .status = 0,
                .body = {},
                .error = std::format("libcurl POST failed: {}", curl_easy_strerror(rc))};
    }
    long status = 0L;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    return {.ok = status > 0L,
            .status = static_cast<int>(status),
            .body = detail::BytesToString(body),
            .error = {}};
}
} // namespace detail

} // namespace platform::net
