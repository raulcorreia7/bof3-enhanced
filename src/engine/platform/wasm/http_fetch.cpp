#include "engine/core/text/strings.h"
#include "engine/platform/net/http_internal.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <emscripten/emscripten.h>
#include <emscripten/fetch.h>
#include <emscripten/threading.h>
#include <mutex>

namespace platform::net::detail
{
namespace
{
// The browser owns Accept-Encoding and exposes decoded bytes to Fetch. Range endpoints must
// serve identity bytes. Asyncify lets the synchronous sector API yield to the browser event loop.
class BrowserStream final : public PendingStream
{
public:
    BrowserStream(const std::string& url, StreamRequest request)
        : m_limit(request.max_bytes), m_range(request.offset.has_value()),
          m_cancelled(std::move(request.cancelled))
    {
        const auto range = request.Range();
        const std::string tag(request.if_match);
        std::array<const char*, 5> headers{};
        std::size_t next = 0;
        if (m_range)
        {
            headers[next++] = "Range";
            headers[next++] = range.c_str();
        }
        if (!tag.empty())
        {
            headers[next++] = "If-Match";
            headers[next++] = tag.c_str();
        }
        m_response.body.reserve(std::min(m_limit, 1UZ << 20));
        emscripten_fetch_attr_t attr;
        emscripten_fetch_attr_init(&attr);
        std::strcpy(attr.requestMethod, "GET");
        attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_REPLACE |
                          EMSCRIPTEN_FETCH_STREAM_DATA;
        attr.requestHeaders = headers.data();
        attr.timeoutMSecs = 15000;
        attr.userData = this;
        attr.onreadystatechange = Headers;
        attr.onprogress = Progress;
        attr.onsuccess = Done;
        attr.onerror = Failed;
        m_fetch = emscripten_fetch(&attr, url.c_str());
        if (!m_fetch)
        {
            m_response.error = "Cannot start browser fetch";
            m_done = true;
        }
    }

    ~BrowserStream() override { Close(); }

    StreamResponse Finish() override
    {
#if defined(__EMSCRIPTEN_PTHREADS__)
        if (!emscripten_is_main_browser_thread())
        {
            std::unique_lock lock{m_mutex};
            m_cv.wait(lock, [this] { return m_done; });
        }
        else
#endif
        {
            while (!IsDone())
            {
                emscripten_sleep(1);
            }
        }
        return std::move(m_response);
    }

private:
    [[nodiscard]] bool IsDone() const
    {
        std::scoped_lock lock{m_mutex};
        return m_done;
    }

    void MarkDone()
    {
        {
            std::scoped_lock lock{m_mutex};
            m_done = true;
        }
        m_cv.notify_all();
    }

    void AbortFetch(const char* reason)
    {
        {
            std::scoped_lock lock{m_mutex};
            if (m_response.error.empty())
            {
                m_response.error = reason != nullptr ? reason : "Browser fetch aborted";
            }
            m_response.body.clear();
            m_done = true;
        }
        Close();
        m_cv.notify_all();
    }

    void Close()
    {
        if (auto* fetch = std::exchange(m_fetch, nullptr))
        {
            emscripten_fetch_close(fetch);
        }
    }

    static BrowserStream& Owner(emscripten_fetch_t* fetch)
    {
        return *static_cast<BrowserStream*>(fetch->userData);
    }

    static void Headers(emscripten_fetch_t* fetch)
    {
        if (fetch->readyState != 2)
        {
            return;
        }
        auto& self = Owner(fetch);
        self.m_response.status = fetch->status;
        const auto length = emscripten_fetch_get_response_headers_length(fetch);
        if (fetch->status != (self.m_range ? 206 : 200) || length > kMaxHTTPHeaderBytes ||
            (fetch->responseUrl && std::string_view(fetch->responseUrl) != fetch->url))
        {
            self.AbortFetch("Unexpected browser fetch status or redirect");
            return;
        }
        std::vector<char> raw(length + 1U);
        emscripten_fetch_get_response_headers(fetch, raw.data(), raw.size());
        char** headers = emscripten_fetch_unpack_response_headers(raw.data());
        bool encoded = false;
        for (auto** it = headers; it && *it; it += 2)
        {
            if (core::string::EqualsIgnoreCaseAscii(it[0], "ETag"))
            {
                self.m_response.etag = core::string::TrimAscii(it[1]);
            }
            else if (core::string::EqualsIgnoreCaseAscii(it[0], "Content-Range"))
            {
                self.m_response.content_range = core::string::TrimAscii(it[1]);
            }
            else if (core::string::EqualsIgnoreCaseAscii(it[0], "Content-Encoding"))
            {
                encoded = !core::string::EqualsIgnoreCaseAscii(core::string::TrimAscii(it[1]),
                                                               "identity");
            }
        }
        emscripten_fetch_free_unpacked_response_headers(headers);
        if (self.m_range && (encoded || self.m_response.content_range.empty()))
        {
            self.AbortFetch("Browser fetch missing identity Content-Range");
        }
    }

    static void Progress(emscripten_fetch_t* fetch)
    {
        auto& self = Owner(fetch);
        auto& body = self.m_response.body;
        if ((self.m_cancelled && self.m_cancelled()) ||
            fetch->numBytes > self.m_limit - body.size())
        {
            self.AbortFetch("Browser fetch cancelled or exceeded limit");
            return;
        }
        if (fetch->numBytes)
        {
            const auto* bytes = reinterpret_cast<const std::byte*>(fetch->data);
            body.insert(body.end(), bytes, bytes + static_cast<std::size_t>(fetch->numBytes));
        }
    }

    static void Done(emscripten_fetch_t* fetch) { Owner(fetch).MarkDone(); }

    static void Failed(emscripten_fetch_t* fetch)
    {
        auto& self = Owner(fetch);
        {
            std::scoped_lock lock{self.m_mutex};
            self.m_response.error = "Browser fetch failed or exceeded its bounds";
            self.m_response.body.clear();
            self.m_done = true;
        }
        self.m_cv.notify_all();
    }

    emscripten_fetch_t* m_fetch = nullptr;
    StreamResponse m_response;
    std::size_t m_limit;
    bool m_range;
    std::function<bool()> m_cancelled;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_done = false;
};
}

extern "C" EMSCRIPTEN_KEEPALIVE int engine_native_http()
{
    return 1;
}

std::unique_ptr<PendingStream> BeginBrowserStream(const std::string& url, StreamRequest request)
{
    return std::make_unique<BrowserStream>(url, request);
}

StreamResponse GetStreamBackend(const std::string& url, StreamRequest request)
{
    return BrowserStream(url, request).Finish();
}

std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport()
{
    return {};
}

std::shared_ptr<const ITransport> MakePlatformFallbackTransport()
{
    return {};
}

HTTPResult HTTPGetHop(std::string_view url, std::size_t max_bytes, std::string&)
{
    auto result = GetStreamBackend(std::string(url), {.max_bytes = max_bytes});
    return {.ok = result.status == 200 && result.error.empty(),
            .body = std::move(result.body),
            .error = std::move(result.error)};
}

HTTPResponse HTTPPostBackend(std::string_view, std::string_view, std::string_view, std::string_view,
                             std::size_t)
{
    return {.ok = false, .status = 0, .body = {}, .error = "Browser POST unavailable"};
}
}
