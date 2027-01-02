#include "engine/core/memory/raii.h"
#include "engine/platform/net/http_internal.h"
#include <SDL3/SDL_system.h>

#include <cstddef>
#include <format>
#include <jni.h>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net::detail
{
namespace
{

struct AndroidHttpCallResult
{
    int status = 0;
    std::vector<std::byte> body;
    std::string header0;
    std::string header1;
    std::string error;
};

struct JniMethodContext
{
    JNIEnv* env = nullptr;
    jobject activity = nullptr;
    jmethodID method = nullptr;
    jobject buffer = nullptr;
    jobjectArray headers = nullptr;
    bool pushed_frame = false;
};

[[nodiscard]] std::string ReadJavaString(JNIEnv* env, jstring value)
{
    if (value == nullptr)
    {
        return {};
    }
    const char* text = env->GetStringUTFChars(value, nullptr);
    std::string out;
    if (text != nullptr)
    {
        out = text;
        env->ReleaseStringUTFChars(value, text);
    }
    return out;
}

struct AndroidHttpReq
{
    std::string_view method;
    std::string_view url;
    std::string_view user_agent;
    std::string_view content_type;
    std::string_view post_data;
    std::size_t max_bytes = 0U;
};

struct JniBridgeSpec
{
    const char* method_name = nullptr;
    const char* method_sig = nullptr;
    jsize header_slots = 0;
    std::size_t max_bytes = 0U;
};

[[nodiscard]] bool PrepareJniBridge(JniMethodContext& ctx, const JniBridgeSpec& spec,
                                    std::vector<std::byte>& body, std::string& error_out)
{
    ctx.env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!ctx.env || spec.max_bytes > static_cast<std::size_t>(std::numeric_limits<jint>::max()) ||
        ctx.env->PushLocalFrame(24) < 0)
    {
        if (ctx.env)
        {
            ctx.env->ExceptionClear();
        }
        error_out = "Android HTTP bridge unavailable";
        return false;
    }
    ctx.pushed_frame = true;
    ctx.activity = static_cast<jobject>(SDL_GetAndroidActivity());
    const auto cls = ctx.activity ? ctx.env->GetObjectClass(ctx.activity) : nullptr;
    ctx.method = cls ? ctx.env->GetMethodID(cls, spec.method_name, spec.method_sig) : nullptr;
    if (!ctx.method)
    {
        error_out = "Missing Android HTTP bridge";
        return false;
    }
    body.resize(spec.max_bytes);
    ctx.buffer = ctx.env->NewDirectByteBuffer(body.data(), static_cast<jlong>(body.size()));
    ctx.headers =
        ctx.env->NewObjectArray(spec.header_slots, ctx.env->FindClass("java/lang/String"), nullptr);
    if (ctx.env->ExceptionCheck())
    {
        error_out = "Android HTTP allocation failed";
        return false;
    }
    return true;
}

[[nodiscard]] bool FinalizeJniResponse(const JniMethodContext& ctx, jsize header_slots,
                                       AndroidHttpCallResult& out)
{
    if (ctx.env->ExceptionCheck())
    {
        out.error = "Android HTTP request failed";
        return false;
    }
    const auto pos = ctx.env->GetMethodID(ctx.env->GetObjectClass(ctx.buffer), "position", "()I");
    if (!pos)
    {
        out.error = "Missing Android buffer position";
        return false;
    }
    const jint bytes = ctx.env->CallIntMethod(ctx.buffer, pos);
    if (ctx.env->ExceptionCheck() || bytes < 0 || static_cast<std::size_t>(bytes) > out.body.size())
    {
        out.error = "Invalid Android HTTP response size";
        return false;
    }
    out.body.resize(static_cast<std::size_t>(bytes));
    if (header_slots >= 1)
    {
        out.header0 = ReadJavaString(
            ctx.env, static_cast<jstring>(ctx.env->GetObjectArrayElement(ctx.headers, 0)));
    }
    if (header_slots >= 2)
    {
        out.header1 = ReadJavaString(
            ctx.env, static_cast<jstring>(ctx.env->GetObjectArrayElement(ctx.headers, 1)));
    }
    return true;
}

[[nodiscard]] AndroidHttpCallResult CallAndroidHttpRequest(const AndroidHttpReq& req)
{
    AndroidHttpCallResult out;
    if (req.post_data.size() > static_cast<std::size_t>(std::numeric_limits<jint>::max()))
    {
        out.error = "Android HTTP payload too large";
        return out;
    }
    JniMethodContext ctx;
    const auto cleanup = core::memory::MakeScopeExit(
        [&ctx]
        {
            if (ctx.pushed_frame && ctx.env)
            {
                ctx.env->ExceptionClear();
                ctx.env->PopLocalFrame(nullptr);
            }
        });
    constexpr const char* kSig = "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
                                 "Ljava/lang/String;[BLjava/nio/ByteBuffer;[Ljava/lang/String;)I";
    const JniBridgeSpec spec{.method_name = "httpRequest",
                             .method_sig = kSig,
                             .header_slots = 1,
                             .max_bytes = req.max_bytes};
    if (!PrepareJniBridge(ctx, spec, out.body, out.error))
    {
        return out;
    }
    const auto j_method = ctx.env->NewStringUTF(std::string(req.method).c_str());
    const auto j_url = ctx.env->NewStringUTF(std::string(req.url).c_str());
    const auto j_ua = ctx.env->NewStringUTF(std::string(req.user_agent).c_str());
    const auto j_ct = ctx.env->NewStringUTF(std::string(req.content_type).c_str());
    jbyteArray j_post = nullptr;
    if (!req.post_data.empty())
    {
        j_post = ctx.env->NewByteArray(static_cast<jsize>(req.post_data.size()));
        if (j_post != nullptr)
        {
            ctx.env->SetByteArrayRegion(j_post, 0, static_cast<jsize>(req.post_data.size()),
                                        reinterpret_cast<const jbyte*>(req.post_data.data()));
        }
    }
    if (ctx.env->ExceptionCheck())
    {
        out.error = "Android HTTP allocation failed";
        return out;
    }
    out.status = ctx.env->CallIntMethod(ctx.activity, ctx.method, j_method, j_url, j_ua, j_ct,
                                        j_post, ctx.buffer, ctx.headers);
    (void)FinalizeJniResponse(ctx, 1, out);
    return out;
}

class AndroidHttpTransport final : public ITransport
{
public:
    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        switch (scheme)
        {
        case TransportScheme::Https:
        case TransportScheme::HTTP:
            return true;
        default:
            return false;
        }
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        return FetchHttpsViaHTTPGet(uri, max_bytes, policy);
    }
};

} // namespace

StreamResponse GetStreamBackend(const std::string& url, StreamRequest request)
{
    AndroidHttpCallResult out;
    JniMethodContext ctx;
    const auto cleanup = core::memory::MakeScopeExit(
        [&ctx]
        {
            if (ctx.pushed_frame && ctx.env)
            {
                ctx.env->ExceptionClear();
                ctx.env->PopLocalFrame(nullptr);
            }
        });
    constexpr const char* kSig = "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
                                 "Ljava/nio/ByteBuffer;[Ljava/lang/String;)I";
    const JniBridgeSpec spec{.method_name = "streamGet",
                             .method_sig = kSig,
                             .header_slots = 2,
                             .max_bytes = request.max_bytes};
    if (!PrepareJniBridge(ctx, spec, out.body, out.error))
    {
        return {.error = std::move(out.error)};
    }
    const auto uri = ctx.env->NewStringUTF(url.c_str());
    const auto range = ctx.env->NewStringUTF(request.Range().c_str());
    const auto match = ctx.env->NewStringUTF(std::string(request.if_match).c_str());
    if (ctx.env->ExceptionCheck())
    {
        return {.error = "Android HTTP allocation failed"};
    }
    out.status = ctx.env->CallIntMethod(ctx.activity, ctx.method, uri, range, match, ctx.buffer,
                                        ctx.headers);
    if (!FinalizeJniResponse(ctx, 2, out))
    {
        return {.error = std::move(out.error)};
    }
    return {
        .status = out.status,
        .etag = std::move(out.header0),
        .content_range = std::move(out.header1),
        .body = std::move(out.body),
    };
}

HTTPResult HTTPGetHop(std::string_view url, std::size_t max_bytes, std::string& redirect_out)
{
    redirect_out.clear();
    AndroidHttpCallResult call = CallAndroidHttpRequest({.method = "GET",
                                                         .url = url,
                                                         .user_agent = DefaultUserAgent(),
                                                         .content_type = {},
                                                         .post_data = {},
                                                         .max_bytes = max_bytes});
    if (!call.error.empty())
    {
        return {.ok = false, .body = {}, .error = std::move(call.error)};
    }
    if (IsRedirectStatus(call.status))
    {
        if (call.header0.empty())
        {
            return {.ok = false, .body = {}, .error = "HTTP redirect missing Location header"};
        }
        redirect_out = std::move(call.header0);
        return {.ok = false, .body = {}, .error = {}};
    }
    if (call.status != kHTTPStatusOk)
    {
        return {.ok = false, .body = {}, .error = std::format("HTTP status {}", call.status)};
    }
    return {.ok = true, .body = std::move(call.body), .error = {}};
}

HTTPResponse HTTPPostBackend(std::string_view url, std::string_view post_data,
                             std::string_view content_type, std::string_view user_agent,
                             std::size_t max_bytes)
{
    const std::string ua = user_agent.empty() ? DefaultUserAgent() : std::string(user_agent);
    AndroidHttpCallResult call = CallAndroidHttpRequest({.method = "POST",
                                                         .url = url,
                                                         .user_agent = ua,
                                                         .content_type = content_type,
                                                         .post_data = post_data,
                                                         .max_bytes = max_bytes});
    if (!call.error.empty())
    {
        return {.ok = false, .status = 0, .body = {}, .error = std::move(call.error)};
    }
    return {.ok = call.status >= 200 && call.status < 300,
            .status = call.status,
            .body = BytesToString(call.body),
            .error = {}};
}

std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport()
{
    return nullptr;
}

std::shared_ptr<const ITransport> MakePlatformFallbackTransport()
{
    return std::make_shared<AndroidHttpTransport>();
}

} // namespace platform::net::detail
