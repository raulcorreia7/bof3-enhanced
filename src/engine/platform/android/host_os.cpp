#include "engine/core/memory/raii.h"
#include "engine/platform/window/host.h"
#include <SDL3/SDL_system.h>

#include <algorithm>
#include <cstdint>
#include <jni.h>

namespace platform
{
namespace
{

jobject CallAndroidSystemService(JNIEnv* env, jobject activity, jmethodID get_service,
                                 const char* service_name) noexcept
{
    jstring name = env->NewStringUTF(service_name);
    if (name == nullptr)
    {
        env->ExceptionClear();
        return nullptr;
    }
    jobject service = env->CallObjectMethod(activity, get_service, name);
    env->DeleteLocalRef(name);
    if (env->ExceptionCheck())
    {
        env->ExceptionClear();
        return nullptr;
    }
    return service;
}

jobject AcquireAndroidVibratorFromManager(JNIEnv* env, jobject activity,
                                          jmethodID get_service) noexcept
{
    jobject manager = CallAndroidSystemService(env, activity, get_service, "vibrator_manager");
    if (manager == nullptr)
    {
        return nullptr;
    }
    jobject vibrator = nullptr;
    jclass mgr_cls = env->GetObjectClass(manager);
    jmethodID get_default = mgr_cls != nullptr ? env->GetMethodID(mgr_cls, "getDefaultVibrator",
                                                                  "()Landroid/os/Vibrator;")
                                               : nullptr;
    if (get_default != nullptr)
    {
        vibrator = env->CallObjectMethod(manager, get_default);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            vibrator = nullptr;
        }
    }
    if (mgr_cls != nullptr)
    {
        env->DeleteLocalRef(mgr_cls);
    }
    env->DeleteLocalRef(manager);
    return vibrator;
}

jobject AcquireAndroidVibrator(JNIEnv* env, jobject activity) noexcept
{
    jclass activity_cls = env->GetObjectClass(activity);
    if (activity_cls == nullptr)
    {
        env->ExceptionClear();
        return nullptr;
    }
    jmethodID get_service = env->GetMethodID(activity_cls, "getSystemService",
                                             "(Ljava/lang/String;)Ljava/lang/Object;");
    env->DeleteLocalRef(activity_cls);
    if (get_service == nullptr)
    {
        env->ExceptionClear();
        return nullptr;
    }
    if (SDL_GetAndroidSDKVersion() >= 31)
    {
        if (jobject vibrator = AcquireAndroidVibratorFromManager(env, activity, get_service);
            vibrator != nullptr)
        {
            return vibrator;
        }
    }
    return CallAndroidSystemService(env, activity, get_service, "vibrator");
}

bool VibrateWithEffectOrLegacy(JNIEnv* env, jobject vibrator, jclass vib_cls, jlong ms,
                               int amplitude) noexcept
{
    if (SDL_GetAndroidSDKVersion() >= 26)
    {
        jclass eff_cls = env->FindClass("android/os/VibrationEffect");
        jmethodID create_one_shot = eff_cls != nullptr
                                        ? env->GetStaticMethodID(eff_cls, "createOneShot",
                                                                 "(JI)Landroid/os/VibrationEffect;")
                                        : nullptr;
        jmethodID vibrate_eff =
            env->GetMethodID(vib_cls, "vibrate", "(Landroid/os/VibrationEffect;)V");
        bool ok = false;
        if (create_one_shot != nullptr && vibrate_eff != nullptr)
        {
            jobject effect = env->CallStaticObjectMethod(eff_cls, create_one_shot, ms, amplitude);
            if (!env->ExceptionCheck() && effect != nullptr)
            {
                env->CallVoidMethod(vibrator, vibrate_eff, effect);
                ok = !env->ExceptionCheck();
                env->DeleteLocalRef(effect);
            }
            env->ExceptionClear();
        }
        if (eff_cls != nullptr)
        {
            env->DeleteLocalRef(eff_cls);
        }
        return ok;
    }
    jmethodID vibrate_ms = env->GetMethodID(vib_cls, "vibrate", "(J)V");
    if (vibrate_ms == nullptr)
    {
        env->ExceptionClear();
        return false;
    }
    env->CallVoidMethod(vibrator, vibrate_ms, ms);
    const bool ok = !env->ExceptionCheck();
    env->ExceptionClear();
    return ok;
}

} // namespace

namespace detail
{

const char* HostExecutableBasePath() noexcept
{
    return SDL_GetAndroidInternalStoragePath();
}

} // namespace detail

AndroidPlatformContext GetAndroidPlatformContext() noexcept
{
    return {
        .jni_env = SDL_GetAndroidJNIEnv(),
        .activity = SDL_GetAndroidActivity(),
    };
}

bool VibrateHostDevice(std::uint16_t low_frequency, std::uint16_t high_frequency,
                       std::uint32_t duration_ms) noexcept
{
    if (duration_ms == 0U || (low_frequency == 0U && high_frequency == 0U))
    {
        StopHostVibration();
        return true;
    }
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr)
    {
        return false;
    }
    const auto free_activity =
        core::memory::MakeScopeExit([env, activity]() noexcept { env->DeleteLocalRef(activity); });
    jobject vibrator = AcquireAndroidVibrator(env, activity);
    if (vibrator == nullptr)
    {
        return false;
    }
    bool ok = false;
    jclass vib_cls = env->GetObjectClass(vibrator);
    if (vib_cls != nullptr)
    {
        jmethodID has_vib = env->GetMethodID(vib_cls, "hasVibrator", "()Z");
        const bool supported =
            has_vib != nullptr && env->CallBooleanMethod(vibrator, has_vib) == JNI_TRUE;
        env->ExceptionClear();
        if (supported)
        {
            const std::uint32_t peak = std::max(static_cast<std::uint32_t>(low_frequency),
                                                static_cast<std::uint32_t>(high_frequency));
            const int amplitude = static_cast<int>(std::clamp((peak * 255U) / 65535U, 1U, 255U));
            const auto ms = static_cast<jlong>(std::min<std::uint32_t>(duration_ms, 2000U));
            ok = VibrateWithEffectOrLegacy(env, vibrator, vib_cls, ms, amplitude);
        }
        env->DeleteLocalRef(vib_cls);
    }
    env->DeleteLocalRef(vibrator);
    return ok;
}

void StopHostVibration() noexcept
{
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr)
    {
        return;
    }
    const auto free_activity =
        core::memory::MakeScopeExit([env, activity]() noexcept { env->DeleteLocalRef(activity); });
    jobject vibrator = AcquireAndroidVibrator(env, activity);
    if (vibrator == nullptr)
    {
        return;
    }
    jclass vib_cls = env->GetObjectClass(vibrator);
    if (vib_cls != nullptr)
    {
        jmethodID cancel = env->GetMethodID(vib_cls, "cancel", "()V");
        if (cancel != nullptr)
        {
            env->CallVoidMethod(vibrator, cancel);
            env->ExceptionClear();
        }
        env->DeleteLocalRef(vib_cls);
    }
    env->DeleteLocalRef(vibrator);
}

} // namespace platform
