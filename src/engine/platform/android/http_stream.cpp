#include "engine/core/memory/raii.h"
#include "engine/platform/net/http_internal.h"
#include <SDL3/SDL_system.h>

#include <jni.h>
#include <limits>
#include <string>

namespace platform::net::detail
{
StreamResponse GetStreamBackend(const std::string& url, StreamRequest request)
{
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env || request.max_bytes > std::numeric_limits<jint>::max() || env->PushLocalFrame(16) < 0)
    {
        if (env)
        {
            env->ExceptionClear();
        }
        return {.error = "Android HTTP stream unavailable"};
    }
    const auto frame = core::memory::MakeScopeExit(
        [env]
        {
            env->ExceptionClear();
            env->PopLocalFrame(nullptr);
        });
    const auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    const auto cls = activity ? env->GetObjectClass(activity) : nullptr;
    const auto get = cls ? env->GetMethodID(cls, "streamGet",
                                            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/"
                                            "String;Ljava/nio/ByteBuffer;[Ljava/lang/String;)I")
                         : nullptr;
    if (!get)
    {
        return {.error = "Missing Android HTTP bridge"};
    }
    StreamResponse result;
    result.body.resize(request.max_bytes);
    const auto buffer =
        env->NewDirectByteBuffer(result.body.data(), static_cast<jlong>(result.body.size()));
    const auto headers = env->NewObjectArray(2, env->FindClass("java/lang/String"), nullptr);
    const auto uri = env->NewStringUTF(url.c_str());
    const auto range = env->NewStringUTF(request.Range().c_str());
    const auto match = env->NewStringUTF(std::string(request.if_match).c_str());
    if (env->ExceptionCheck())
    {
        return {.error = "Android HTTP allocation failed"};
    }
    result.status = env->CallIntMethod(activity, get, uri, range, match, buffer, headers);
    if (env->ExceptionCheck())
    {
        return {.error = "Android HTTP request failed"};
    }
    const auto position = env->GetMethodID(env->GetObjectClass(buffer), "position", "()I");
    if (!position)
    {
        return {.error = "Missing Android buffer position"};
    }
    const jint bytes = env->CallIntMethod(buffer, position);
    if (env->ExceptionCheck() || bytes < 0 || static_cast<std::size_t>(bytes) > result.body.size())
    {
        return {.error = "Invalid Android HTTP response size"};
    }
    result.body.resize(static_cast<std::size_t>(bytes));
    const auto header = [&](jsize i)
    {
        const auto value = static_cast<jstring>(env->GetObjectArrayElement(headers, i));
        const auto* text = value ? env->GetStringUTFChars(value, nullptr) : nullptr;
        std::string out;
        if (text)
        {
            out = text;
            env->ReleaseStringUTFChars(value, text);
        }
        return out;
    };
    result.etag = header(0);
    result.content_range = header(1);
    return result;
}
}
