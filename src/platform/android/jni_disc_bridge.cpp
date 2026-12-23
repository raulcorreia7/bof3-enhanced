#include "platform/android/disc_import_abi.h"

#include <jni.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace
{

struct JniCallbackState
{
    JNIEnv* env = nullptr;
    jobject callback = nullptr;
    jmethodID on_progress = nullptr;
    jmethodID is_cancelled = nullptr;
};

void OnProgressThunk(int32_t track_index, int32_t track_count, const char* track_name,
                     int64_t bytes_done, int64_t total_bytes, void* user)
{
    auto* state = static_cast<JniCallbackState*>(user);
    if (state == nullptr || state->env == nullptr || state->callback == nullptr ||
        state->on_progress == nullptr)
    {
        return;
    }
    jstring jname = state->env->NewStringUTF(track_name != nullptr ? track_name : "");
    state->env->CallVoidMethod(state->callback, state->on_progress, static_cast<jint>(track_index),
                               static_cast<jint>(track_count), jname,
                               static_cast<jlong>(bytes_done), static_cast<jlong>(total_bytes));
    if (jname != nullptr)
    {
        state->env->DeleteLocalRef(jname);
    }
    if (state->env->ExceptionCheck())
    {
        state->env->ExceptionClear();
    }
}

int32_t IsCancelledThunk(void* user)
{
    auto* state = static_cast<JniCallbackState*>(user);
    if (state == nullptr || state->env == nullptr || state->callback == nullptr ||
        state->is_cancelled == nullptr)
    {
        return 0;
    }
    const jboolean cancelled = state->env->CallBooleanMethod(state->callback, state->is_cancelled);
    if (state->env->ExceptionCheck())
    {
        state->env->ExceptionClear();
        return 1;
    }
    return cancelled == JNI_TRUE ? 1 : 0;
}

JniCallbackState BindCallback(JNIEnv* env, jobject callback)
{
    JniCallbackState state{.env = env, .callback = callback};
    if (env == nullptr || callback == nullptr)
    {
        return state;
    }
    jclass cls = env->GetObjectClass(callback);
    if (cls == nullptr)
    {
        return state;
    }
    state.on_progress = env->GetMethodID(cls, "onProgress", "(IILjava/lang/String;JJ)V");
    state.is_cancelled = env->GetMethodID(cls, "isCancelled", "()Z");
    env->DeleteLocalRef(cls);
    return state;
}

std::string CopyJString(JNIEnv* env, jstring value)
{
    if (env == nullptr || value == nullptr)
    {
        return {};
    }
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr)
    {
        return {};
    }
    std::string out(chars);
    env->ReleaseStringUTFChars(value, chars);
    return out;
}

jobject BuildJavaStatus(JNIEnv* env, const AndroidDiscStatus& s)
{
    jclass cls = env->FindClass("org/bof3/port/NativeDisc$Status");
    if (cls == nullptr)
    {
        return nullptr;
    }
    jmethodID ctor = env->GetMethodID(cls, "<init>", "(ZZIIIJJILjava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    if (ctor == nullptr)
    {
        env->DeleteLocalRef(cls);
        return nullptr;
    }
    jstring jfmt = env->NewStringUTF(s.format_label);
    jstring jprimary = env->NewStringUTF(s.primary_name);
    jstring jsummary = env->NewStringUTF(s.summary);
    jobject obj = env->NewObject(cls, ctor, s.installed != 0 ? JNI_TRUE : JNI_FALSE,
                                 s.redump_exact != 0 ? JNI_TRUE : JNI_FALSE,
                                 static_cast<jint>(s.present_tracks),
                                 static_cast<jint>(s.total_tracks),
                                 static_cast<jint>(s.save_count),
                                 static_cast<jlong>(s.installed_bytes),
                                 static_cast<jlong>(s.expected_bytes),
                                 static_cast<jint>(s.mod_count), jfmt, jprimary, jsummary);
    env->DeleteLocalRef(jfmt);
    env->DeleteLocalRef(jprimary);
    env->DeleteLocalRef(jsummary);
    env->DeleteLocalRef(cls);
    return obj;
}

void ThrowIoError(JNIEnv* env, const char* msg)
{
    jclass io_cls = env->FindClass("java/io/IOException");
    if (io_cls != nullptr)
    {
        env->ThrowNew(io_cls, msg != nullptr && msg[0] != '\0' ? msg : "Disc operation failed.");
        env->DeleteLocalRef(io_cls);
    }
}

} // namespace

extern "C"
{

    JNIEXPORT jobject JNICALL Java_org_bof3_port_NativeDisc_nativeInspect(JNIEnv* env, jclass,
                                                                          jstring files_dir)
    {
        const std::string dir = CopyJString(env, files_dir);
        AndroidDiscStatus status{};
        (void)bof3_android_disc_inspect(dir.c_str(), &status);
        return BuildJavaStatus(env, status);
    }

    JNIEXPORT jstring JNICALL Java_org_bof3_port_NativeDisc_nativePrimaryPath(JNIEnv* env, jclass,
                                                                              jstring files_dir)
    {
        const std::string dir = CopyJString(env, files_dir);
        std::array<char, ANDROID_DISC_PATH_MAX> path{};
        if (bof3_android_disc_primary_path(dir.c_str(), path.data(), path.size()) !=
            ANDROID_DISC_OK)
        {
            return env->NewStringUTF("");
        }
        return env->NewStringUTF(path.data());
    }

    JNIEXPORT jobject JNICALL Java_org_bof3_port_NativeDisc_nativeVerify(JNIEnv* env, jclass,
                                                                         jstring files_dir,
                                                                         jobject callback)
    {
        const std::string dir = CopyJString(env, files_dir);
        JniCallbackState cb = BindCallback(env, callback);
        AndroidDiscStatus status{};
        std::array<char, ANDROID_DISC_MSG_MAX> err{};
        const int32_t rc =
            bof3_android_disc_verify(dir.c_str(), &OnProgressThunk, &IsCancelledThunk, &cb, &status,
                                     err.data(), err.size());
        if (rc != ANDROID_DISC_OK)
        {
            ThrowIoError(env, err.data());
            return nullptr;
        }
        return BuildJavaStatus(env, status);
    }

    JNIEXPORT jobject JNICALL Java_org_bof3_port_NativeDisc_nativeImportFds(
        JNIEnv* env, jclass, jstring files_dir, jobjectArray names, jobjectArray parent_ids,
        jintArray depths, jintArray fds, jobject callback)
    {
        const std::string dir = CopyJString(env, files_dir);
        const jsize count = names != nullptr ? env->GetArrayLength(names) : 0;
        std::vector<std::string> name_storage(static_cast<std::size_t>(count));
        std::vector<std::string> parent_storage(static_cast<std::size_t>(count));
        std::vector<AndroidDiscFdEntry> entries(static_cast<std::size_t>(count));

        jint* depth_ptr = depths != nullptr ? env->GetIntArrayElements(depths, nullptr) : nullptr;
        jint* fd_ptr = fds != nullptr ? env->GetIntArrayElements(fds, nullptr) : nullptr;
        for (jsize i = 0; i < count; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            auto* jname = static_cast<jstring>(env->GetObjectArrayElement(names, i));
            name_storage[idx] = CopyJString(env, jname);
            if (jname != nullptr)
            {
                env->DeleteLocalRef(jname);
            }
            if (parent_ids != nullptr)
            {
                auto* jparent = static_cast<jstring>(env->GetObjectArrayElement(parent_ids, i));
                parent_storage[idx] = CopyJString(env, jparent);
                if (jparent != nullptr)
                {
                    env->DeleteLocalRef(jparent);
                }
            }
            entries[idx] = AndroidDiscFdEntry{
                .name = name_storage[idx].c_str(),
                .parent_id = parent_storage[idx].c_str(),
                .depth = depth_ptr != nullptr ? depth_ptr[i] : 0,
                .fd = fd_ptr != nullptr ? fd_ptr[i] : -1,
                .take_ownership = 1,
            };
        }
        if (depth_ptr != nullptr)
        {
            env->ReleaseIntArrayElements(depths, depth_ptr, JNI_ABORT);
        }
        if (fd_ptr != nullptr)
        {
            env->ReleaseIntArrayElements(fds, fd_ptr, JNI_ABORT);
        }

        JniCallbackState cb = BindCallback(env, callback);
        AndroidDiscStatus status{};
        std::array<char, ANDROID_DISC_MSG_MAX> err{};
        const int32_t rc = bof3_android_disc_import_fds(
            dir.c_str(), entries.data(), entries.size(), &OnProgressThunk, &IsCancelledThunk, &cb,
            &status, err.data(), err.size());
        if (rc != ANDROID_DISC_OK)
        {
            ThrowIoError(env, err.data());
            return nullptr;
        }
        return BuildJavaStatus(env, status);
    }

    JNIEXPORT void JNICALL Java_org_bof3_port_NativeDisc_nativeClear(JNIEnv* env, jclass,
                                                                     jstring files_dir)
    {
        const std::string dir = CopyJString(env, files_dir);
        std::array<char, ANDROID_DISC_MSG_MAX> err{};
        if (bof3_android_disc_clear(dir.c_str(), err.data(), err.size()) != ANDROID_DISC_OK)
        {
            ThrowIoError(env, err.data());
        }
    }

    JNIEXPORT jstring JNICALL Java_org_bof3_port_NativeDisc_nativeSanitizeRenderer(JNIEnv* env,
                                                                                   jclass,
                                                                                   jstring mode)
    {
        const std::string raw = CopyJString(env, mode);
        return env->NewStringUTF(
            bof3_android_disc_sanitize_renderer(mode != nullptr ? raw.c_str() : nullptr));
    }

    JNIEXPORT jstring JNICALL Java_org_bof3_port_NativeDisc_nativeDefaultRenderer(
        JNIEnv* env, jclass, jboolean has_vulkan)
    {
        return env->NewStringUTF(
            bof3_android_disc_default_renderer(has_vulkan == JNI_TRUE ? 1 : 0));
    }

    JNIEXPORT jboolean JNICALL Java_org_bof3_port_NativeDisc_nativeIsCandidate(JNIEnv* env, jclass,
                                                                               jstring name)
    {
        const std::string raw = CopyJString(env, name);
        return bof3_android_disc_is_candidate(raw.c_str()) != 0 ? JNI_TRUE : JNI_FALSE;
    }

    JNIEXPORT jstring JNICALL Java_org_bof3_port_NativeDisc_nativeFormatSize(JNIEnv* env, jclass,
                                                                             jlong bytes)
    {
        std::array<char, 64> buf{};
        bof3_android_disc_format_size(static_cast<int64_t>(bytes), buf.data(), buf.size());
        return env->NewStringUTF(buf.data());
    }

} // extern "C"
