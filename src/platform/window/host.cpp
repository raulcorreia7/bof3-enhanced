#include "platform/window/host.h"

#include "platform/window/frame_pacer.h"
#include "platform/window/sdl_convert.h"
#ifdef __ANDROID__
  #include <SDL3/SDL_system.h>

  #include <jni.h>
#endif
#if defined(__linux__)
  #include <cerrno>
  #include <ctime>
#endif

#include "console/backend.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"

#include "base/clock.h"
#include "base/fs/fs.h"
#include "base/log/log.h"
#include "base/log/metrics.h"
#include "base/log/profile.h"
#include "base/log/trace.h"
#include "base/math/bits.h"
#include "base/math/math.h"
#include "base/memory/raii.h"
#include "base/os/cpu.h"
#include "base/os/os.h"
#include "base/state_machine.h"
#include "base/text/strings.h"
#include "platform/api/events.h"
#include "platform/api/handles.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_cpuinfo.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace platform::gfx::detail
{
bool InitGPUDevice(SDL_Window* window, bool headless);
void ShutdownGPUDevice();
void ResetGPUState();
void GPUNotifyWindowResized(int width, int height);
void GPUNotifyDisplayChanged();
void GPUNotifyLifecycleEvent(bool entering_background);
void GPUPrepareForSurfaceChange();
}

namespace platform::gfx
{
std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window, const char* renderer_driver,
                                                std::string* active_driver_out);
} // namespace platform::gfx

namespace platform
{

std::uint64_t CurrentVideoTick() noexcept
{
    return psx::VSyncCount();
}

const char* HostPlatformName() noexcept
{
    return SDL_GetPlatform();
}

namespace
{
#if defined(__ANDROID__)
inline constexpr bool kIsAndroid = true;
#else
inline constexpr bool kIsAndroid = false;
#endif
#if defined(__EMSCRIPTEN__)
inline constexpr bool kIsWasm = true;
#else
inline constexpr bool kIsWasm = false;
#endif
inline constexpr bool kSupportsGles = kIsWasm || kIsAndroid;
inline constexpr bool kSupportsVulkan = !kIsWasm;

const char* HostExecutableBasePath() noexcept
{
#ifdef __ANDROID__
    return SDL_GetAndroidInternalStoragePath();
#else
    return SDL_GetBasePath();
#endif
}

constexpr std::string_view kPsyzMarkers = "DIWE";

core::Log::Level SDLLevelOf(SDL_LogPriority priority)
{
    switch (priority)
    {
    case SDL_LOG_PRIORITY_CRITICAL:
    case SDL_LOG_PRIORITY_ERROR:
        return core::Log::Level::Error;
    case SDL_LOG_PRIORITY_WARN:
        return core::Log::Level::Warn;
    case SDL_LOG_PRIORITY_INFO:
        return core::Log::Level::Info;
    default:
        return core::Log::Level::Debug;
    }
}

std::string_view SDLCategoryOf(int category)
{
    switch (category)
    {
    case SDL_LOG_CATEGORY_AUDIO:
        return "audio";
    case SDL_LOG_CATEGORY_VIDEO:
    case SDL_LOG_CATEGORY_RENDER:
    case SDL_LOG_CATEGORY_GPU:
        return "video";
    case SDL_LOG_CATEGORY_INPUT:
        return "input";
    case SDL_LOG_CATEGORY_APPLICATION:
        return "psyz";
    default:
        return "sdl";
    }
}

core::Log::Level SDLPsyzLevel(std::string_view& message, core::Log::Level fallback)
{
    constexpr std::size_t kTagSize = 3;
    if (message.size() <= kTagSize || message[0] != '[' || message[2] != ']' ||
        message[kTagSize] != '[')
    {
        return fallback;
    }
    const auto marker = kPsyzMarkers.find(message[1]);
    const auto end = message.find("] ", kTagSize);
    if (marker == std::string_view::npos || end == std::string_view::npos)
    {
        return fallback;
    }
    message.remove_prefix(end + 2);
    constexpr core::Log::Level kLevels[] = {core::Log::Level::Debug, core::Log::Level::Info,
                                            core::Log::Level::Warn, core::Log::Level::Error};
    return kLevels[marker];
}

void ForwardSDLLog([[maybe_unused]] void* user, int category, SDL_LogPriority priority,
                   const char* message)
{
    std::string_view text = message;
    core::Log::Level level = SDLLevelOf(priority);
    if (category == SDL_LOG_CATEGORY_APPLICATION)
    {
        level = SDLPsyzLevel(text, level);
    }
    core::Log::Write(level, SDLCategoryOf(category), text);
}

constexpr int kDefaultWindowWidth = 1280;
constexpr int kDefaultWindowHeight = 960;
constexpr std::size_t kTitleCapacity = 256U;

template <auto DestroyFn> struct SdlDeleter
{
    template <typename T> void operator()(T* ptr) const noexcept
    {
        if (ptr != nullptr)
        {
            DestroyFn(ptr);
        }
    }
};

using UniqueWindow = core::memory::UniqueHandle<SDL_Window, SdlDeleter<SDL_DestroyWindow>>;
using UniqueSurface = core::memory::UniqueHandle<SDL_Surface, SdlDeleter<SDL_DestroySurface>>;

constexpr int kRgbBpp = 3;
constexpr int kRgbaBpp = 4;

bool SavePNGSurface(const std::filesystem::path& path, SDL_PixelFormat format,
                    std::span<const std::uint8_t> pixels, int stride_bytes, int x, int y, int w,
                    int h, int bpp)
{
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || stride_bytes < (x + w) * bpp)
    {
        return false;
    }
    const std::size_t required =
        (static_cast<std::size_t>(y + h - 1) * static_cast<std::size_t>(stride_bytes)) +
        (static_cast<std::size_t>(x + w) * static_cast<std::size_t>(bpp));
    if (pixels.size() < required)
    {
        return false;
    }
    const UniqueSurface surf(SDL_CreateSurface(w, h, format));
    if (!surf)
    {
        return false;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(bpp);
    auto* dst = static_cast<std::uint8_t*>(surf->pixels);
    for (int row = 0; row < h; ++row)
    {
        const std::size_t src_off =
            (static_cast<std::size_t>(y + row) * static_cast<std::size_t>(stride_bytes)) +
            (static_cast<std::size_t>(x) * static_cast<std::size_t>(bpp));
        std::memcpy(dst + (static_cast<std::size_t>(row) * static_cast<std::size_t>(surf->pitch)),
                    pixels.data() + src_off, row_bytes);
    }
    return SDL_SavePNG(surf.get(), path.string().c_str());
}

enum class HostLifecycle : std::uint8_t
{
    Uninitialized = 0,
    Failed = 1,
    Ready = 2,
};

constexpr bool CanTransitionHostLifecycle(HostLifecycle from, HostLifecycle to) noexcept
{
    return (from == HostLifecycle::Uninitialized && to != HostLifecycle::Uninitialized) ||
           to == HostLifecycle::Uninitialized;
}

struct HostPlatformState
{
    UniqueWindow window;
    std::unique_ptr<gfx::IHostVideo> software;
    core::StateMachine<HostLifecycle, CanTransitionHostLifecycle> lifecycle{
        HostLifecycle::Uninitialized};
    bool headless_mode = false;
    bool window_visible = false;
    bool fullscreen = false;
    std::optional<bool> pending_fullscreen;
    bool event_watch_installed = false;
    int win_w = kDefaultWindowWidth;
    int win_h = kDefaultWindowHeight;
    std::string last_init_error;
    std::optional<RendererMode> preferred_renderer;
    ActiveRendererBackend active_renderer = ActiveRendererBackend::None;
    std::string active_renderer_name;
    std::array<char, kTitleCapacity> title{"PSY-Z"};

    SDL_AtomicInt quit_requested{0};
    SDL_AtomicInt in_background{0};
    SDL_AtomicInt timing_reset{0};

    std::array<IEventListener*, static_cast<std::size_t>(HostEventPriority::Count)> listeners{};
    std::uint64_t cursor_seen_ns = 0;
};

HostPlatformState s_host;
std::uint64_t s_pending_input_ns = 0U;

bool IsLatencyInputEvent(const SDL_Event& event) noexcept
{
    switch (event.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_FINGER_DOWN:
        return true;
    default:
        return false;
    }
}

void NoteInputTimestamp(const SDL_Event& event) noexcept
{
    const std::uint64_t now_ns = core::Metrics::NowNs();
    const std::uint64_t ticks_now = SDL_GetTicksNS();
    const std::uint64_t event_ticks = event.common.timestamp;
    std::uint64_t source_ns = now_ns;
    if (event_ticks != 0U && event_ticks <= ticks_now)
    {
        const std::uint64_t age = ticks_now - event_ticks;
        source_ns = age < now_ns ? now_ns - age : 0U;
    }
    s_pending_input_ns = source_ns != 0U ? source_ns : 1U;
}

void ApplyFullscreenState(bool fullscreen)
{
    s_host.fullscreen = fullscreen;
    if (!s_host.window || s_host.headless_mode || IsWindowlessVideoDriver())
    {
        return;
    }
    if (!SDL_SetWindowFullscreen(s_host.window.get(), s_host.fullscreen))
    {
        s_host.fullscreen = !s_host.fullscreen;
        return;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    platform::gfx::detail::GPUNotifyWindowResized(s_host.win_w, s_host.win_h);
}

bool SDLCALL OnAppEvent([[maybe_unused]] void* userdata, SDL_Event* event)
{
    if (event->type == SDL_EVENT_TERMINATING)
    {
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 1);
        if (!s_host.headless_mode)
        {
            (void)SDL_EnableScreenSaver();
        }
        platform::gfx::detail::GPUNotifyLifecycleEvent(true);
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 0);
        if (!s_host.headless_mode)
        {
            (void)SDL_DisableScreenSaver();
        }
        SDL_SetAtomicInt(&s_host.timing_reset, static_cast<int>(TimingResetConsumer::Pacer) |
                                                   static_cast<int>(TimingResetConsumer::GPU));
        platform::gfx::detail::GPUNotifyLifecycleEvent(false);
    }
    return true;
}

void RefreshHostWindowPixels(bool notify_display)
{
    if (!s_host.window)
    {
        return;
    }
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    platform::gfx::detail::GPUNotifyWindowResized(s_host.win_w, s_host.win_h);
    if (notify_display)
    {
        platform::gfx::detail::GPUNotifyDisplayChanged();
    }
}

void HandleSystemEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
        break;
    case SDL_EVENT_WINDOW_MINIMIZED:
        if (!s_host.headless_mode)
        {
            (void)SDL_EnableScreenSaver();
        }
        break;
    case SDL_EVENT_WINDOW_RESTORED:
        if (!s_host.headless_mode)
        {
            (void)SDL_DisableScreenSaver();
        }
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_DISPLAY_ORIENTATION:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
    {
        const bool notify_display = event.type == SDL_EVENT_DISPLAY_ORIENTATION ||
                                    event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED ||
                                    event.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED;
        RefreshHostWindowPixels(notify_display);
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
        s_host.cursor_seen_ns =
            event.common.timestamp != 0U ? event.common.timestamp : SDL_GetTicksNS();
        SDL_ShowCursor();
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        s_host.cursor_seen_ns = 0U;
        SDL_HideCursor();
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    {
        constexpr int kCursorHideAxisThreshold = 8192;
        if (std::abs(static_cast<int>(event.gaxis.value)) >= kCursorHideAxisThreshold)
        {
            s_host.cursor_seen_ns = 0U;
            SDL_HideCursor();
        }
        break;
    }
    default:
        break;
    }
}

} // namespace

void SetHostEventListener(HostEventPriority slot, IEventListener* listener) noexcept
{
    const auto idx = static_cast<std::size_t>(slot);
    if (idx < s_host.listeners.size())
    {
        s_host.listeners[idx] = listener;
    }
}

void RemoveHostEventListener(HostEventPriority slot, const IEventListener* listener) noexcept
{
    const auto idx = static_cast<std::size_t>(slot);
    if (idx < s_host.listeners.size() && s_host.listeners[idx] == listener)
    {
        s_host.listeners[idx] = nullptr;
    }
}

void HideIdleHostCursor(std::uint64_t now_ns) noexcept
{
    if (s_host.cursor_seen_ns == 0U)
    {
        return;
    }
    constexpr std::uint64_t kIdleNs = SDL_SECONDS_TO_NS(3);
    if (SDL_CursorVisible() && now_ns >= s_host.cursor_seen_ns + kIdleNs)
    {
        SDL_HideCursor();
    }
}

void PollHostEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        if (IsLatencyInputEvent(event))
        {
            NoteInputTimestamp(event);
        }
        HandleSystemEvent(event);
        const HostEvent host_event = detail::TranslateEvent(&event);
        for (IEventListener* listener : s_host.listeners)
        {
            if (listener != nullptr)
            {
                listener->OnEvent(host_event);
            }
        }
    }
    if (s_host.cursor_seen_ns != 0U)
    {
        HideIdleHostCursor(SDL_GetTicksNS());
    }
}

std::uint64_t TakePendingInputTimestampNs() noexcept
{
    const std::uint64_t source_ns = s_pending_input_ns;
    s_pending_input_ns = 0U;
    return source_ns;
}

void InstallHostLog()
{
    SDL_SetLogOutputFunction(ForwardSDLLog, nullptr);
}

bool EnvFlagTruthy(const char* name) noexcept
{
    const char* value = core::GetEnv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
}

bool IsHandheldOrGamescopeSession() noexcept
{
    if (EnvFlagTruthy("GAMESCOPE_WAYLAND_DISPLAY") || EnvFlagTruthy("STEAM_GAMEPADUI") ||
        EnvFlagTruthy("SteamDeck") || EnvFlagTruthy("SteamOS"))
    {
        return true;
    }
    const char* driver = SDL_GetCurrentVideoDriver();
    return driver != nullptr && std::string_view(driver) == "kmsdrm";
}

HostHardwareInfo ProbeHostHardware() noexcept
{
    return {
        .logical_cpus = SDL_GetNumLogicalCPUCores(),
        .system_ram_mib = SDL_GetSystemRAM(),
        .steam_deck = EnvFlagTruthy("SteamDeck"),
    };
}

#ifdef __ANDROID__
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
#else
AndroidPlatformContext GetAndroidPlatformContext() noexcept
{
    return {};
}

bool VibrateHostDevice(std::uint16_t, std::uint16_t, std::uint32_t) noexcept
{
    return false;
}

void StopHostVibration() noexcept {}
#endif

std::string ProbeGPUDrivers()
{
    const int count = SDL_GetNumGPUDrivers();
    if (count <= 0)
    {
        return "none";
    }
    std::string out;
    for (int i = 0; i < count; ++i)
    {
        if (i > 0)
        {
            out += ", ";
        }
        const char* name = SDL_GetGPUDriver(i);
        out += name != nullptr ? name : "unknown";
    }
    return out;
}

std::string ProbeAudioDevice()
{
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        return "unavailable";
    }
    SDL_AudioSpec spec{};
    int sample_frames = 0;
    const bool ok =
        SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &sample_frames);
    const char* name = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    std::string result =
        ok ? std::format("{} ({} Hz, {} ch, {} frames)", name != nullptr ? name : "default",
                         spec.freq, spec.channels, sample_frames)
           : "default device unavailable";
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return result;
}

void PreferOffscreenVideo()
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
}

void ForceOffscreenVideo()
{
    SDL_setenv_unsafe(SDL_HINT_VIDEO_DRIVER, "offscreen", 1);
}

bool IsWindowlessVideoDriver() noexcept
{
    const auto is_windowless = [](const char* driver) noexcept
    {
        return driver != nullptr &&
               (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
    };
    return is_windowless(SDL_GetCurrentVideoDriver()) ||
           is_windowless(SDL_GetHint(SDL_HINT_VIDEO_DRIVER)) ||
           is_windowless(core::GetEnv(SDL_HINT_VIDEO_DRIVER));
}

bool InitHostVideo(bool headless)
{
    platform::input::ConfigureGamepadHints();
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_Init: {}", err);
        s_host.last_init_error = std::format("Video subsystem failed to start ({}).", err);
        return false;
    }
    core::SetCPUFeatures({
        .sse2 = SDL_HasSSE2(),
        .sse4_1 = SDL_HasSSE41(),
        .avx2 = SDL_HasAVX2(),
        .neon = SDL_HasNEON(),
    });
    if (headless)
    {
        s_host.window.reset();
        s_host.window_visible = false;
        return true;
    }
    s_host.window.reset(SDL_CreateWindow(s_host.title.data(), kDefaultWindowWidth,
                                         kDefaultWindowHeight,
                                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY));
    if (!s_host.window)
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_CreateWindow: {}", err);
        s_host.last_init_error = std::format("Could not create game window ({}).", err);
        return false;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    s_host.window_visible = true;
    return true;
}

namespace gfx
{
IHostVideo& HostVideo() noexcept
{
    return s_host.software ? *s_host.software : DefaultVideo();
}
} // namespace gfx

bool UsesSdlRendererFallback() noexcept
{
    return s_host.software != nullptr;
}

bool IsCpuSoftwareRenderer() noexcept
{
    return s_host.active_renderer == ActiveRendererBackend::Software;
}

namespace gfx
{
bool SoftwareRendering() noexcept
{
    return UsesSdlRendererFallback();
}
} // namespace gfx

std::optional<RendererMode> ParseRendererMode(std::string_view text) noexcept
{
    const std::string_view trimmed = core::TrimAscii(text);
    if (core::EqualsIgnoreCaseAscii(trimmed, "auto"))
    {
        return RendererMode::Auto;
    }
    if (core::EqualsIgnoreCaseAscii(trimmed, "vulkan"))
    {
        return RendererMode::Vulkan;
    }
    if constexpr (kSupportsGles)
    {
        if (core::EqualsIgnoreCaseAscii(trimmed, "opengles") ||
            core::EqualsIgnoreCaseAscii(trimmed, "gles") ||
            core::EqualsIgnoreCaseAscii(trimmed, "opengl"))
        {
            return RendererMode::OpenGLES;
        }
    }
    if (core::EqualsIgnoreCaseAscii(trimmed, "software"))
    {
        return RendererMode::Software;
    }
    return std::nullopt;
}

std::string_view RendererModeName(RendererMode mode) noexcept
{
    switch (mode)
    {
    case RendererMode::Auto:
        return "auto";
    case RendererMode::Vulkan:
        return "vulkan";
    case RendererMode::OpenGLES:
        return "opengles";
    case RendererMode::Software:
        return "software";
    }
    return "auto";
}

RendererFallbackPlan ResolveRendererFallbackPlan(RendererMode mode, bool supports_vulkan,
                                                 bool supports_gles) noexcept
{
    RendererFallbackPlan plan{};
    const auto push = [&](ActiveRendererBackend backend)
    {
        if (plan.count < plan.order.size())
        {
            plan.order[plan.count++] = backend;
        }
    };
    switch (mode)
    {
    case RendererMode::Auto:
        if (supports_vulkan)
        {
            push(ActiveRendererBackend::Vulkan);
        }
        if (supports_gles)
        {
            push(ActiveRendererBackend::HardwareGLES);
        }
        push(ActiveRendererBackend::Software);
        break;
    case RendererMode::Vulkan:
        if (supports_vulkan)
        {
            push(ActiveRendererBackend::Vulkan);
        }
        break;
    case RendererMode::OpenGLES:
        if (supports_gles)
        {
            push(ActiveRendererBackend::HardwareGLES);
        }
        break;
    case RendererMode::Software:
        push(ActiveRendererBackend::Software);
        break;
    }
    return plan;
}

std::optional<RendererMode> ResolveRequestedRenderer(std::optional<RendererMode> cli_override,
                                                     const char* env_value) noexcept
{
    if (cli_override.has_value())
    {
        return cli_override;
    }
    if (env_value == nullptr)
    {
        return RendererMode::Auto;
    }
    const std::string_view trimmed = core::TrimAscii(env_value);
    if (trimmed.empty())
    {
        return RendererMode::Auto;
    }
    return ParseRendererMode(trimmed);
}

void SetPreferredRenderer(std::optional<RendererMode> mode) noexcept
{
    s_host.preferred_renderer = mode;
}

std::optional<RendererMode> PreferredRenderer() noexcept
{
    return s_host.preferred_renderer;
}

ActiveRendererBackend ActiveRenderer() noexcept
{
    return s_host.active_renderer;
}

std::string_view ActiveRendererName() noexcept
{
    return s_host.active_renderer_name;
}

namespace
{
[[maybe_unused]] std::unique_ptr<gfx::IHostVideo> TryGlesCandidate(SDL_Window* window,
                                                                   const char* candidate,
                                                                   std::string& active_driver_out,
                                                                   std::string& error_out)
{
    std::string active;
    auto video = gfx::CreateSoftwareVideo(window, candidate, &active);
    if (!video)
    {
        const char* err = SDL_GetError();
        error_out = (err != nullptr && err[0] != '\0') ? err : "driver unavailable";
        return nullptr;
    }
    if (core::EqualsIgnoreCaseAscii(active, "software"))
    {
        error_out = "driver resolved to software rasterizer";
        return nullptr;
    }
    active_driver_out = active.empty() ? std::string(candidate) : std::move(active);
    return video;
}

[[maybe_unused]] std::unique_ptr<gfx::IHostVideo>
TryHardwareGlesVideo(SDL_Window* window, std::string& active_driver_out, std::string& error_out)
{
    if (window == nullptr)
    {
        error_out = "OpenGL ES requires a game window.";
        return nullptr;
    }
    constexpr std::array<const char*, 1> kCandidates{"opengles2"};
    std::string last_err;
    for (const char* candidate : kCandidates)
    {
        if (auto video = TryGlesCandidate(window, candidate, active_driver_out, last_err))
        {
            return video;
        }
    }
    error_out = last_err.empty() ? "no hardware OpenGL ES driver available" : last_err;
    return nullptr;
}

bool InitSoftwareFallback(RendererMode mode)
{
    std::string active_driver;
    s_host.software = gfx::CreateSoftwareVideo(s_host.window.get(), "software", &active_driver);
    if (!s_host.software)
    {
        s_host.last_init_error = std::format("Software renderer failed ({}).", SDL_GetError());
        return false;
    }
    s_host.last_init_error.clear();
    s_host.active_renderer = ActiveRendererBackend::Software;
    s_host.active_renderer_name = active_driver.empty() ? "software" : std::move(active_driver);
    psx::SetWidescreenHostExtraCols(0);
    core::Log::Info("video", "Active renderer backend: {} (mode={})", s_host.active_renderer_name,
                    RendererModeName(mode));
    return true;
}

[[maybe_unused]] bool InitHardwareGlesFallback(RendererMode mode)
{
    std::string active_driver;
    std::string gles_err;
    auto gles = TryHardwareGlesVideo(s_host.window.get(), active_driver, gles_err);
    if (!gles)
    {
        s_host.last_init_error = std::format("OpenGL ES renderer failed ({}).", gles_err);
        return false;
    }
    s_host.software = std::move(gles);
    s_host.last_init_error.clear();
    s_host.active_renderer = ActiveRendererBackend::HardwareGLES;
    s_host.active_renderer_name = std::move(active_driver);
    psx::SetWidescreenHostExtraCols(0);
    core::Log::Info("video", "Active renderer backend: {} (hardware compatibility, mode={})",
                    s_host.active_renderer_name, RendererModeName(mode));
    return true;
}

[[maybe_unused]] bool TryInitVulkanBackend(RendererMode mode)
{
    if (platform::gfx::detail::InitGPUDevice(s_host.window.get(), s_host.headless_mode))
    {
        const char* gpu_driver = platform::gfx::GetGPUDriverName();
        s_host.active_renderer = ActiveRendererBackend::Vulkan;
        s_host.active_renderer_name =
            (gpu_driver != nullptr && gpu_driver[0] != '\0') ? gpu_driver : "vulkan";
        core::Log::Info("video", "Active renderer backend: {} (SDL_GPU, mode={})",
                        s_host.active_renderer_name, RendererModeName(mode));
        return true;
    }
    platform::gfx::detail::ShutdownGPUDevice();
    return false;
}

bool TryVulkanCandidate(RendererMode mode, bool has_fallback, ActiveRendererBackend next,
                        std::string& prior_vulkan_error)
{
    if constexpr (kSupportsVulkan)
    {
        if (TryInitVulkanBackend(mode))
        {
            return true;
        }
        if (has_fallback)
        {
            prior_vulkan_error = s_host.last_init_error;
            const std::string_view next_name = next == ActiveRendererBackend::HardwareGLES
                                                   ? std::string_view("hardware OpenGL ES")
                                                   : std::string_view("software rendering");
            core::Log::Warn("video", "Vulkan unavailable ({}), trying {}", s_host.last_init_error,
                            next_name);
        }
    }
    return false;
}

bool TryGlesCandidateBackend(RendererMode mode, bool has_fallback, bool& tried_gles)
{
    if constexpr (kIsAndroid)
    {
        tried_gles = true;
    }
    if constexpr (kSupportsGles)
    {
        if (InitHardwareGlesFallback(mode))
        {
            return true;
        }
        if (has_fallback)
        {
            core::Log::Warn("video",
                            "Hardware OpenGL ES unavailable ({}), trying software rendering",
                            s_host.last_init_error);
        }
    }
    return false;
}

bool TrySoftwareCandidate(RendererMode mode, bool tried_gles)
{
    if (InitSoftwareFallback(mode))
    {
        return true;
    }
    if constexpr (kIsAndroid)
    {
        if (!tried_gles)
        {
            const std::string software_error = s_host.last_init_error;
            core::Log::Warn("video",
                            "Software renderer unavailable ({}), trying hardware OpenGL ES",
                            software_error);
            if (InitHardwareGlesFallback(mode))
            {
                return true;
            }
            s_host.last_init_error = std::format("{} {}", software_error, s_host.last_init_error);
        }
    }
    return false;
}

bool TryRendererCandidate(ActiveRendererBackend candidate, RendererMode mode, bool has_fallback,
                          const RendererFallbackPlan& plan, std::size_t index,
                          std::string& prior_vulkan_error, bool& tried_gles)
{
    if (candidate == ActiveRendererBackend::Vulkan)
    {
        const ActiveRendererBackend next =
            has_fallback ? plan.order[index + 1U] : ActiveRendererBackend::None;
        return TryVulkanCandidate(mode, has_fallback, next, prior_vulkan_error);
    }
    if (candidate == ActiveRendererBackend::HardwareGLES)
    {
        return TryGlesCandidateBackend(mode, has_fallback, tried_gles);
    }
    return TrySoftwareCandidate(mode, tried_gles);
}

void AppendPriorVulkanError(std::string&& prior_vulkan_error)
{
    if (prior_vulkan_error.empty())
    {
        return;
    }
    if (s_host.last_init_error.empty())
    {
        s_host.last_init_error = std::move(prior_vulkan_error);
    }
    else
    {
        s_host.last_init_error =
            std::format("{} (Vulkan error: {})", s_host.last_init_error, prior_vulkan_error);
    }
}

RendererFallbackPlan ResolvePlatformFallbackPlan(RendererMode mode) noexcept
{
    return ResolveRendererFallbackPlan(mode, kSupportsVulkan, kSupportsGles);
}
} // namespace

static bool InitRenderer()
{
    s_host.active_renderer = ActiveRendererBackend::None;
    s_host.active_renderer_name.clear();
    const std::optional<RendererMode> resolved =
        ResolveRequestedRenderer(s_host.preferred_renderer, core::GetEnv("BOF3_RENDERER"));
    if (!resolved.has_value())
    {
        s_host.last_init_error =
            kSupportsGles ? "Renderer must be auto, vulkan, opengles (or gles/opengl), or software."
                          : "Renderer must be auto, vulkan, or software.";
        return false;
    }
    const RendererMode mode = *resolved;
    const RendererFallbackPlan plan = ResolvePlatformFallbackPlan(mode);
    if (plan.count == 0U)
    {
        if constexpr (kIsWasm)
        {
            if (mode == RendererMode::Vulkan)
            {
                s_host.last_init_error = "Vulkan is unavailable in WebAssembly builds.";
                return false;
            }
        }
        s_host.last_init_error =
            std::format("Renderer '{}' is unavailable on this platform.", RendererModeName(mode));
        return false;
    }
    std::string prior_vulkan_error;
    bool tried_gles = false;
    for (std::size_t i = 0U; i < plan.count; ++i)
    {
        if (TryRendererCandidate(plan.order[i], mode, (i + 1U) < plan.count, plan, i,
                                 prior_vulkan_error, tried_gles))
        {
            return true;
        }
    }
    AppendPriorVulkanError(std::move(prior_vulkan_error));
    return false;
}

bool InitHostPlatform()
{
    if (psx::ActiveVideo() == nullptr)
    {
        psx::SetActiveVideo(&gfx::HostVideo());
    }
    if (s_host.lifecycle.Current() != HostLifecycle::Uninitialized)
    {
        return s_host.lifecycle.Current() == HostLifecycle::Ready;
    }
    if (!InitHostVideo(s_host.headless_mode) || !InitRenderer())
    {
        (void)s_host.lifecycle.Transition(HostLifecycle::Failed, s_host.last_init_error);
        return false;
    }
    if (s_host.software && psx::ActiveVideo() == &gfx::DefaultVideo())
    {
        psx::SetActiveVideo(s_host.software.get());
    }
    if (!s_host.headless_mode)
    {
        core::ConfigureCurrentThreadForPacing();
        (void)SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    }
    s_host.event_watch_installed = SDL_AddEventWatch(OnAppEvent, nullptr);
    (void)s_host.lifecycle.Transition(HostLifecycle::Ready);
    if (s_host.window)
    {
        SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
        platform::gfx::detail::GPUNotifyWindowResized(s_host.win_w, s_host.win_h);
    }
    if (IsFullscreen() && !s_host.headless_mode && !IsWindowlessVideoDriver())
    {
        s_host.pending_fullscreen.reset();
        ApplyFullscreenState(true);
    }
    return true;
}

std::string_view LastHostInitError() noexcept
{
    return s_host.last_init_error;
}

bool ShowHostConfirmation(const char* title, const char* message, const char* confirm,
                          const char* cancel)
{
    if (s_host.headless_mode || IsWindowlessVideoDriver() || IsHandheldOrGamescopeSession())
    {
        return false;
    }
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, confirm},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, cancel},
    };
    const SDL_MessageBoxData data{
        .flags = SDL_MESSAGEBOX_INFORMATION,
        .window = nullptr,
        .title = title,
        .message = message,
        .numbuttons = 2,
        .buttons = buttons,
        .colorScheme = nullptr,
    };
    int choice = 0;
    return SDL_ShowMessageBox(&data, &choice) && choice == 1;
}

static void ShowHostDialog(SDL_MessageBoxFlags flags, std::string_view title,
                           std::string_view message)
{
    if (s_host.headless_mode || IsWindowlessVideoDriver() || IsHandheldOrGamescopeSession())
    {
        return;
    }
    const std::string title_str(title);
    const std::string msg_str(message);
    (void)SDL_ShowSimpleMessageBox(flags, title_str.c_str(), msg_str.c_str(), s_host.window.get());
}

void ShowHostErrorDialog(std::string_view title, std::string_view message)
{
    core::Log::Error("platform", "{}: {}", title, message);
    ShowHostDialog(SDL_MESSAGEBOX_ERROR, title, message);
}

void ShowHostWarningDialog(std::string_view title, std::string_view message)
{
    core::Log::Warn("platform", "{}: {}", title, message);
    ShowHostDialog(SDL_MESSAGEBOX_WARNING, title, message);
}

void ShowHostInfoDialog(std::string_view title, std::string_view message)
{
    core::Log::Info("platform", "{}: {}", title, message);
    ShowHostDialog(SDL_MESSAGEBOX_INFORMATION, title, message);
}

void ShutdownHostPlatform()
{
    if (s_host.event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAppEvent, nullptr);
        s_host.event_watch_installed = false;
    }
    if (s_host.software && psx::ActiveVideo() == s_host.software.get())
    {
        psx::SetActiveVideo(nullptr);
    }
    s_host.software.reset();
    platform::gfx::detail::ShutdownGPUDevice();
    s_host.window.reset();
    s_host.window_visible = false;
    SDL_Quit();
    s_host.lifecycle.Reset(HostLifecycle::Uninitialized);
    s_host.active_renderer = ActiveRendererBackend::None;
    s_host.active_renderer_name.clear();
    s_host.last_init_error.clear();
}

namespace gfx::detail
{
void SetHostInitError(std::string_view message)
{
    s_host.last_init_error = std::string(message);
}
} // namespace gpu_detail

bool IsHeadlessMode() noexcept
{
    return s_host.headless_mode;
}

SafeFraction WindowSafeFraction() noexcept
{
    SDL_Window* window = s_host.window.get();
    SDL_Rect safe{};
    int win_w = 0;
    int win_h = 0;
    if (window == nullptr || !SDL_GetWindowSafeArea(window, &safe) ||
        !SDL_GetWindowSize(window, &win_w, &win_h) || win_w <= 0 || win_h <= 0)
    {
        return {};
    }
    const auto w = static_cast<float>(win_w);
    const auto h = static_cast<float>(win_h);
    return {static_cast<float>(safe.x) / w, static_cast<float>(safe.y) / h,
            static_cast<float>(safe.x + safe.w) / w, static_cast<float>(safe.y + safe.h) / h};
}

WindowHandle HostWindowHandle() noexcept
{
    return WindowHandle{s_host.window.get()};
}

bool IsHostWindowVisible() noexcept
{
    return s_host.window_visible;
}

bool IsHostInBackground() noexcept
{
    return SDL_GetAtomicInt(&s_host.in_background) != 0;
}

void WaitHostEventsTimeoutMs(int timeout_ms) noexcept
{
    if (!s_host.headless_mode && timeout_ms > 0)
    {
        (void)SDL_WaitEventTimeout(nullptr, timeout_ms);
    }
}

bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept
{
    const int bit = static_cast<int>(consumer);
    int cur = SDL_GetAtomicInt(&s_host.timing_reset);
    while ((cur & bit) != 0)
    {
        if (SDL_CompareAndSwapAtomicInt(&s_host.timing_reset, cur, cur & ~bit))
        {
            return true;
        }
        cur = SDL_GetAtomicInt(&s_host.timing_reset);
    }
    return false;
}

void ApplyPendingHostFullscreen()
{
    const auto desired = std::exchange(s_host.pending_fullscreen, std::nullopt);
    if (!desired || *desired == s_host.fullscreen)
    {
        return;
    }
    platform::gfx::detail::GPUPrepareForSurfaceChange();
    ApplyFullscreenState(*desired);
}

namespace
{
void AppendDisplayModes(SDL_DisplayID disp, std::vector<std::pair<unsigned, unsigned>>& dims)
{
    constexpr int kMinModeW = 320;
    constexpr int kMinModeH = 240;
    if (disp == 0U)
    {
        return;
    }
    int mode_count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(disp, &mode_count);
    if (modes == nullptr)
    {
        return;
    }
    for (int i = 0; i < mode_count; ++i)
    {
        if (modes[i] != nullptr && modes[i]->w >= kMinModeW && modes[i]->h >= kMinModeH)
        {
            dims.emplace_back(static_cast<unsigned>(modes[i]->w),
                              static_cast<unsigned>(modes[i]->h));
        }
    }
    SDL_free(static_cast<void*>(modes));
}

std::pair<unsigned, unsigned> DesktopBounds(SDL_DisplayID disp) noexcept
{
    const SDL_DisplayMode* mode = disp != 0U ? SDL_GetDesktopDisplayMode(disp) : nullptr;
    if (mode == nullptr || mode->w <= 0 || mode->h <= 0)
    {
        return {0U, 0U};
    }
    return {static_cast<unsigned>(mode->w), static_cast<unsigned>(mode->h)};
}

}

std::pair<unsigned, unsigned> AppendWindowModes(std::vector<std::pair<unsigned, unsigned>>& modes)
{
    auto* window = static_cast<SDL_Window*>(HostWindowHandle().value);
    const SDL_DisplayID display =
        window != nullptr ? SDL_GetDisplayForWindow(window) : SDL_GetPrimaryDisplay();
    AppendDisplayModes(display, modes);
    return DesktopBounds(display);
}

void SetHostWindowSizeInPixels(int width, int height)
{
    if (!s_host.window)
    {
        return;
    }
    s_host.win_w = width;
    s_host.win_h = height;
    float density = SDL_GetWindowPixelDensity(s_host.window.get());
    if (density <= 0.0F)
    {
        density = 1.0F;
    }
    SDL_SetWindowSize(s_host.window.get(),
                      core::RoundAwayFromZero(static_cast<float>(width) / density),
                      core::RoundAwayFromZero(static_cast<float>(height) / density));
    platform::gfx::detail::GPUNotifyWindowResized(width, height);
}

void SetHeadlessMode(bool headless)
{
    s_host.headless_mode = headless;
}

void SetFullscreen(bool fullscreen)
{
    if (fullscreen == IsFullscreen())
    {
        return;
    }
    s_host.pending_fullscreen = fullscreen;
}

void ToggleFullscreen()
{
    SetFullscreen(!IsFullscreen());
}

bool IsFullscreen()
{
    return s_host.pending_fullscreen.value_or(s_host.fullscreen);
}

bool IsWindowFocused()
{
    if (!s_host.window)
    {
        return true;
    }
    return (SDL_GetWindowFlags(s_host.window.get()) & SDL_WINDOW_INPUT_FOCUS) != 0U;
}

bool QuitRequested()
{
    return SDL_GetAtomicInt(&s_host.quit_requested) != 0;
}

void RequestQuit()
{
    SDL_SetAtomicInt(&s_host.quit_requested, 1);
}

void ShutdownPlatform()
{
    ShutdownHostPlatform();
}

bool SaveRgb24PNG(const std::filesystem::path& path, std::span<const std::uint8_t> rgb,
                  int stride_w, int x, int y, int w, int h)
{
    return SavePNGSurface(path, SDL_PIXELFORMAT_RGB24, rgb, stride_w * kRgbBpp, x, y, w, h,
                          kRgbBpp);
}

bool SaveRgba32PNG(const std::filesystem::path& path, std::span<const std::uint8_t> rgba, int w,
                   int h)
{
    return SavePNGSurface(path, SDL_PIXELFORMAT_RGBA32, rgba, w * kRgbaBpp, 0, 0, w, h, kRgbaBpp);
}

std::filesystem::path ExecutableDir()
{
    const char* base = HostExecutableBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path BundledModsDir(const std::filesystem::path& exe_dir)
{
    return kIsAndroid ? (exe_dir / "bundled-mods") : (exe_dir / "mods");
}

std::filesystem::path ResolveConfigDir(std::string_view config_name, std::string_view extra_marker)
{
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() &&
        (std::filesystem::exists(exe_dir / "portable.txt", ec) ||
         std::filesystem::exists(exe_dir / std::format("{}.toml", config_name), ec) ||
         (!extra_marker.empty() && std::filesystem::exists(exe_dir / extra_marker, ec))))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    const core::memory::UniqueHandle<char, SdlDeleter<SDL_free>> pref(
        SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

bool OpenDirectoryURL(const std::filesystem::path& dir)
{
    if (dir.empty())
    {
        return false;
    }
    const std::string url = "file://" + dir.string();
    return SDL_OpenURL(url.c_str());
}

bool SaveCapturedFramePNG(const std::filesystem::path& path, bool composite)
{
    int w = 0;
    int h = 0;
    const core::memory::UniqueMalloc<unsigned char> rgb(
        composite ? platform::gfx::AllocCapturedCompositeFrame(w, h)
                  : platform::gfx::AllocCapturedFrame(w, h));
    if (!rgb || w <= 0 || h <= 0 || !core::EnsureParentDir(path))
    {
        return false;
    }
    return SaveRgb24PNG(path,
                        {rgb.get(), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) *
                                        static_cast<std::size_t>(kRgbBpp)},
                        w, 0, 0, w, h);
}

bool SaveVRAMPpm(const std::filesystem::path& path, int* width_out, int* height_out)
{
    int w = 0;
    int h = 0;
    const core::memory::UniqueMalloc<unsigned char> rgb(platform::gfx::AllocVRAMDump(w, h));
    if (width_out != nullptr)
    {
        *width_out = w;
    }
    if (height_out != nullptr)
    {
        *height_out = h;
    }
    if (!rgb || w <= 0 || h <= 0 || !core::EnsureParentDir(path))
    {
        return false;
    }
    const core::memory::UniqueFile out = core::OpenFile(path, "wb");
    if (!out)
    {
        return false;
    }
    std::fprintf(out.get(), "P6\n%d %d\n255\n", w, h);
    std::fwrite(rgb.get(), static_cast<std::size_t>(kRgbBpp),
                static_cast<std::size_t>(w) * static_cast<std::size_t>(h), out.get());
    return true;
}

namespace
{
constexpr int kBackgroundWaitMs = 50;
constexpr std::uint32_t kPlanCatchupTicks = 2U;
constexpr std::int64_t kFramePresentToleranceNs = 1'500'000;
constexpr std::int64_t kMinPresentIntervalNs = 1;

#if !defined(__linux__)
bool IsLowPowerSession(std::uint64_t now_ns) noexcept
{
    if (IsHandheldOrGamescopeSession())
    {
        return true;
    }
    constexpr std::uint64_t kPowerPollIntervalNs = SDL_SECONDS_TO_NS(2);
    static std::uint64_t s_last_power_poll_ns = 0U;
    static SDL_PowerState s_cached_power_state = SDL_POWERSTATE_UNKNOWN;
    if (s_last_power_poll_ns == 0U || now_ns >= s_last_power_poll_ns + kPowerPollIntervalNs)
    {
        s_last_power_poll_ns = now_ns;
        s_cached_power_state = SDL_GetPowerInfo(nullptr, nullptr);
    }
    return s_cached_power_state == SDL_POWERSTATE_ON_BATTERY;
}
#endif

void SleepPacedNs(std::int64_t sleep_ns) noexcept
{
    // Browser requestAnimationFrame paces the main loop; blocking inside a tick stalls JS.
    if constexpr (kIsWasm)
    {
        return;
    }
    if (sleep_ns <= 0)
    {
        return;
    }
#if defined(__linux__)
    // With PR_SET_TIMERSLACK=1 set in ConfigureCurrentThreadForPacing(), an absolute
    // CLOCK_MONOTONIC sleep wakes near the deadline without a busy-spin tail.
    struct timespec deadline{};
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) == 0)
    {
        constexpr std::int64_t kNsPerSec = core::FrameClock::kNsPerSecond;
        const std::int64_t sec =
            static_cast<std::int64_t>(deadline.tv_sec) + (sleep_ns / kNsPerSec);
        const std::int64_t nsec =
            static_cast<std::int64_t>(deadline.tv_nsec) + (sleep_ns % kNsPerSec);
        deadline.tv_sec = static_cast<time_t>(sec + (nsec >= kNsPerSec ? 1 : 0));
        deadline.tv_nsec = static_cast<long>(nsec >= kNsPerSec ? nsec - kNsPerSec : nsec);
        int rc = 0;
        do
        {
            rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr);
        } while (rc == EINTR);
        if (rc == 0)
        {
            return;
        }
    }
#else
    // Single OS sleep up to a measured adaptive spin tail so handhelds and battery hosts enter
    // deep C-states cleanly between frames while landing on every VBlank.
  #if defined(_WIN32) || defined(__APPLE__)
    static detail::AdaptiveSleepMargin s_sleep_margin{
        .min_ns = 150'000,
        .max_ns = 750'000,
        .margin_ns = 350'000,
    };
  #else
    static detail::AdaptiveSleepMargin s_sleep_margin{
        .min_ns = 80'000,
        .max_ns = 500'000,
        .margin_ns = 180'000,
    };
  #endif
    const std::uint64_t now_ns = SDL_GetTicksNS();
    const std::uint64_t deadline_ns = now_ns + static_cast<std::uint64_t>(sleep_ns);
    const std::int64_t margin_ns = s_sleep_margin.EffectiveMarginNs(IsLowPowerSession(now_ns));
    if (sleep_ns > margin_ns)
    {
        const std::uint64_t req_sleep_ns = static_cast<std::uint64_t>(sleep_ns - margin_ns);
        const std::uint64_t req_wake_ns = now_ns + req_sleep_ns;
        SDL_DelayNS(req_sleep_ns);
        const std::uint64_t woke_ns = SDL_GetTicksNS();
        const std::int64_t oversleep_ns =
            woke_ns > req_wake_ns ? static_cast<std::int64_t>(woke_ns - req_wake_ns) : 0;
        s_sleep_margin.ObserveOversleep(oversleep_ns);
    }
    while (SDL_GetTicksNS() < deadline_ns)
    {
        SDL_CPUPauseInstruction();
    }
#endif
}

bool IsHighHzInterpolationEnabled() noexcept
{
    return platform::gfx::MotionInterpolationModeValue() >=
           static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth);
}

bool ShouldPresentHighRate(bool allow_idle_present, bool decoupled_render) noexcept
{
    return allow_idle_present && (decoupled_render || IsHighHzInterpolationEnabled());
}

std::int64_t ComputeHighHzPresentIntervalNs(bool high_rate_present, std::int64_t vblank_duration_ns,
                                            double display_hz) noexcept
{
    if (!high_rate_present || vblank_duration_ns <= 0)
    {
        return 0;
    }
    const double console_hz = static_cast<double>(core::FrameClock::kNsPerSecond) /
                              static_cast<double>(vblank_duration_ns);
    if (display_hz <= console_hz * core::kIdleInterpolationRefreshMargin)
    {
        return 0;
    }
    return std::max<std::int64_t>(
        kMinPresentIntervalNs,
        std::llround(static_cast<double>(core::FrameClock::kNsPerSecond) / display_hz));
}

using SteadyTp = std::chrono::steady_clock::time_point;

std::int64_t NsBetween(SteadyTp from, SteadyTp to) noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(to - from).count();
}

std::int64_t ClampWaitToPresentNs(std::int64_t wait_ns, bool idle_present,
                                  std::int64_t present_interval_ns, SteadyTp next_present,
                                  SteadyTp now) noexcept
{
    if (!idle_present || present_interval_ns <= 0 || next_present == SteadyTp{})
    {
        return wait_ns;
    }
    const std::int64_t to_present = NsBetween(now, next_present);
    // Never let an already-elapsed present deadline zero out the sleep to the next VBlank.
    return to_present > 0 ? std::min(wait_ns, to_present) : wait_ns;
}

SteadyTp AdvanceNextPresentTime(SteadyTp current, SteadyTp present_start,
                                std::int64_t interval_ns) noexcept
{
    if (interval_ns <= 0)
    {
        return {};
    }
    const auto interval = std::chrono::nanoseconds(interval_ns);
    if (current == SteadyTp{} || present_start >= current + interval)
    {
        return present_start + interval;
    }
    return current + interval;
}

void SleepUntilNextWork(const PacedPlan& plan, SteadyTp present_end, SteadyTp next_present,
                        std::int64_t vblank_ns) noexcept
{
    const std::int64_t wait_ns = ClampWaitToPresentNs(
        plan.clock_plan.time_to_next_tick_ns - NsBetween(plan.sim_start, present_end),
        plan.idle_present, plan.present_interval_ns, next_present, present_end);
    const std::int64_t max_sleep_ns =
        plan.present_interval_ns > 0 ? std::max(vblank_ns, plan.present_interval_ns) : vblank_ns;
    const auto sleep_ns = core::Clamp<std::int64_t>(wait_ns, 0, max_sleep_ns);
    if (sleep_ns > 0)
    {
        SleepPacedNs(sleep_ns);
    }
}

std::optional<std::int64_t> SoftwareIdlePresentWaitNs(bool driver_vsync, bool idle_present,
                                                      std::int64_t present_interval_ns,
                                                      SteadyTp next_present, SteadyTp now) noexcept
{
    if (driver_vsync || !idle_present || present_interval_ns <= 0 || next_present == SteadyTp{})
    {
        return std::nullopt;
    }
    const std::int64_t to_present = NsBetween(now, next_present);
    if (to_present <= 0)
    {
        return std::nullopt;
    }
    return core::Clamp<std::int64_t>(to_present, 0, present_interval_ns);
}

bool SleepIfIdleBeforeTick(const PacedPlan& plan, bool driver_vsync, SteadyTp next_present,
                           std::int64_t vblank_ns) noexcept
{
    const bool idle_present_due = plan.idle_present && plan.present_interval_ns > 0 &&
                                  (next_present == SteadyTp{} || plan.sim_start >= next_present);
    const bool idle_vsync = plan.idle_present && driver_vsync;
    if (plan.vblanks != 0U || idle_vsync || idle_present_due)
    {
        return false;
    }
    if (const auto wait_ns =
            SoftwareIdlePresentWaitNs(driver_vsync, plan.idle_present, plan.present_interval_ns,
                                      next_present, plan.sim_start))
    {
        SleepPacedNs(*wait_ns);
        return true;
    }
    if (plan.clock_plan.time_to_next_tick_ns <= 0)
    {
        return false;
    }
    const std::int64_t wait_ns =
        ClampWaitToPresentNs(plan.clock_plan.time_to_next_tick_ns, plan.idle_present,
                             plan.present_interval_ns, next_present, plan.sim_start);
    SleepPacedNs(core::Clamp<std::int64_t>(wait_ns, 0, vblank_ns));
    return true;
}

bool TrySkipIdleForVBlank(PacedPlan& out, bool driver_vsync, std::int64_t vblank_ns) noexcept
{
    if (!ShouldSkipIdleForVBlank(driver_vsync, out.vblanks, out.idle_present,
                                 out.clock_plan.time_to_next_tick_ns))
    {
        return false;
    }
    // Avoid spending a full idle present when the next simulation VBlank is imminent or overdue.
    out.idle_present = false;
    out.present = false;
    if (out.clock_plan.time_to_next_tick_ns > 0)
    {
        SleepPacedNs(core::Clamp<std::int64_t>(out.clock_plan.time_to_next_tick_ns, 0, vblank_ns));
        out.slept = true;
    }
    return true;
}

void TracePlan(unsigned speed, bool uncapped, unsigned vblanks, bool slept, unsigned clock_vblanks,
               std::int64_t dt_ns, bool driver_vsync)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event(
        "plan",
        "speed={} uncapped={} vblanks={} slept={} clock_vblanks={} dt_ns={} driver_vsync={}", speed,
        uncapped, vblanks, slept, clock_vblanks, dt_ns, driver_vsync);
}

void TraceTickEnd(const PacedTickTiming& timing)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event(
        "tick_end", "vblanks={} total_ms={:.3f} sim_ms={:.3f} present_ms={:.3f} pace_ms={:.3f}",
        timing.vblanks, timing.total_ms, timing.sim_ms, timing.present_wall_ms, timing.pace_ms);
}
}

PacedLoop::PacedLoop(bool is_pal) noexcept
    : m_clock(is_pal ? core::VideoStandard::Pal : core::VideoStandard::Ntsc),
      m_prev_clock_tp(std::chrono::steady_clock::now()), m_prev_frame_tp(m_prev_clock_tp)
{
}

void PacedLoop::SetFrameLimit(int mode) noexcept
{
    const bool valid =
        mode == core::kFrameLimitFollowVsync || mode == core::kFrameLimitAdaptive ||
        mode == core::kFrameLimitUnlimited ||
        (mode >= core::kMinExplicitFrameLimitFps && mode <= core::kMaxExplicitFrameLimitFps);
    const int normalized = valid ? mode : core::kFrameLimitFollowVsync;
    if (normalized != m_frame_limit)
    {
        m_frame_limit = normalized;
        m_next_present_tp = {};
    }
}

void PacedLoop::SetDecoupledRender(bool enabled) noexcept
{
    if (enabled != m_decoupled_render)
    {
        m_decoupled_render = enabled;
        m_next_present_tp = {};
    }
}

void PacedLoop::ResetClock() noexcept
{
    m_clock.Reset();
    m_prev_clock_tp = m_prev_frame_tp = std::chrono::steady_clock::now();
    m_next_present_tp = {};
    m_harmonic_rem_ns = 0;
    m_pending_vblanks = 0U;
    m_pending_sim_ms = 0.0F;
    m_pending_input_step_ms = 0.0F;
}

int ResolveHarmonicVsyncHalfRatio(double display_hz, double console_hz) noexcept
{
    constexpr double kVsyncLockSkewLimit = 0.0045;
    if (display_hz <= 0.0 || console_hz <= 0.0)
    {
        return 0;
    }
    constexpr std::array<int, 6> kHalfRatios = {2, 3, 4, 5, 6, 8};
    for (const int k : kHalfRatios)
    {
        const double target_hz = (static_cast<double>(k) * 0.5) * console_hz;
        if (std::abs(display_hz - target_hz) / target_hz <= kVsyncLockSkewLimit)
        {
            return k;
        }
    }
    return 0;
}

bool ShouldSkipIdleForVBlank(bool driver_vsync, unsigned vblanks, bool idle_present,
                             std::int64_t time_to_next_tick_ns) noexcept
{
    if (driver_vsync)
    {
        return false;
    }
    return vblanks == 0U && idle_present && time_to_next_tick_ns <= kFramePresentToleranceNs;
}

bool ShouldLockVsyncTick(bool driver_vsync, bool idle_present, unsigned speed, int frame_limit,
                         double display_hz, double console_hz, std::int64_t dt_ns,
                         std::int64_t vblank_ns) noexcept
{
    const bool vsync_mode =
        frame_limit == core::kFrameLimitFollowVsync || frame_limit == core::kFrameLimitAdaptive;
    if (!driver_vsync || idle_present || speed != 1U || !vsync_mode || display_hz <= 0.0 ||
        console_hz <= 0.0 || vblank_ns <= 0)
    {
        return false;
    }
    if (ResolveHarmonicVsyncHalfRatio(display_hz, console_hz) != 2)
    {
        return false;
    }
    constexpr std::int64_t kVsyncLockMaxNum = 3;
    constexpr std::int64_t kVsyncLockDen = 2;
    return dt_ns >= (vblank_ns / kVsyncLockDen) &&
           dt_ns <= ((vblank_ns * kVsyncLockMaxNum) / kVsyncLockDen);
}

void PacedLoop::RefreshDisplayHzCache() noexcept
{
    const std::uint64_t gen = platform::gfx::DisplayConfigGeneration();
    if (m_display_hz <= 0.0 || gen != m_display_hz_gen)
    {
        m_display_hz = platform::gfx::DisplayRefreshHz();
        m_display_hz_gen = gen;
    }
}

PacedPlan PacedLoop::BeginTick(unsigned speed, bool uncapped, bool allow_idle_present)
{
    PacedPlan out{};
    if (IsHostInBackground())
    {
        (void)SDL_WaitEventTimeout(nullptr, kBackgroundWaitMs);
        ResetClock();
        out.slept = true;
        return out;
    }
    if (ConsumeHostTimingReset(TimingResetConsumer::Pacer))
    {
        ResetClock();
    }
    m_clock.SetVideoStandard(psx::IsPalVideoMode() ? core::VideoStandard::Pal
                                                   : core::VideoStandard::Ntsc);
    const auto now = std::chrono::steady_clock::now();
    RefreshDisplayHzCache();
    out.sim_start = now;
    const std::int64_t dt_ns =
        m_first_frame
            ? m_clock.VBlankDurationNs()
            : std::chrono::duration_cast<std::chrono::nanoseconds>(out.sim_start - m_prev_clock_tp)
                  .count();
    m_prev_clock_tp = out.sim_start;
    m_first_frame = false;

    CORE_ZONE_SCOPED_N("PacedLoop::BeginTick");
    const unsigned mult = std::max(1U, speed);
    if (uncapped)
    {
        m_clock.Reset();
        m_next_present_tp = {};
        out.vblanks = mult;
        out.present = true;
        TracePlan(speed, true, out.vblanks, false, 0U, 0, false);
        return out;
    }
    return PlanCappedTick(out, speed, mult, dt_ns, allow_idle_present);
}

void PacedLoop::PlanFollowVsync(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                                std::int64_t vblank_ns)
{
    const bool high_rate_present = ShouldPresentHighRate(allow_idle_present, m_decoupled_render);
    out.present_interval_ns =
        ComputeHighHzPresentIntervalNs(high_rate_present, vblank_ns, m_display_hz);
    out.idle_present = out.present_interval_ns > 0;
    if (TrySkipIdleForVBlank(out, driver_vsync, vblank_ns))
    {
        return;
    }
    out.present = out.idle_present || out.vblanks > 0U;
    out.slept = SleepIfIdleBeforeTick(out, driver_vsync, m_next_present_tp, vblank_ns);
}

void PacedLoop::PlanUnlimited(PacedPlan& out, bool allow_idle_present,
                              std::int64_t vblank_ns) const noexcept
{
    const double console_hz =
        static_cast<double>(core::FrameClock::kNsPerSecond) / static_cast<double>(vblank_ns);
    constexpr double kMaxHighHzPresentHz = 360.0;
    if (allow_idle_present && m_decoupled_render)
    {
        out.idle_present = true;
        out.present = true;
        out.present_interval_ns = 0;
        out.slept = false;
        return;
    }
    if (allow_idle_present && IsHighHzInterpolationEnabled() &&
        m_display_hz > console_hz * core::kIdleInterpolationRefreshMargin)
    {
        const double target_hz = std::min(m_display_hz, kMaxHighHzPresentHz);
        out.present_interval_ns = std::max<std::int64_t>(
            kMinPresentIntervalNs,
            std::llround(static_cast<double>(core::FrameClock::kNsPerSecond) / target_hz));
        out.idle_present = true;
        if (TrySkipIdleForVBlank(out, false, vblank_ns))
        {
            return;
        }
        out.present = true;
        return;
    }
    out.present = out.vblanks > 0U;
    out.present_interval_ns = 0;
    if (out.vblanks == 0U && out.clock_plan.time_to_next_tick_ns > 0)
    {
        const auto wait_ns =
            core::Clamp<std::int64_t>(out.clock_plan.time_to_next_tick_ns, 0, vblank_ns);
        SleepPacedNs(wait_ns);
        out.slept = true;
    }
}

void PacedLoop::SleepExplicitIdle(PacedPlan& out, std::int64_t vblank_ns) noexcept
{
    // Sleep directly to the software present grid instead of waking early at a VBlank boundary
    // only to sleep again inside WaitBeforeSoftwarePresent.
    if (const auto wait_ns =
            SoftwareIdlePresentWaitNs(out.driver_vsync, out.idle_present, out.present_interval_ns,
                                      m_next_present_tp, out.sim_start))
    {
        SleepPacedNs(*wait_ns);
        out.slept = true;
        return;
    }
    if (out.clock_plan.time_to_next_tick_ns <= 0)
    {
        return;
    }
    std::int64_t wait_ns =
        ClampWaitToPresentNs(out.clock_plan.time_to_next_tick_ns, out.idle_present,
                             out.present_interval_ns, m_next_present_tp, out.sim_start);
    wait_ns = core::Clamp<std::int64_t>(
        wait_ns, 0,
        m_decoupled_render && out.present_interval_ns > 0 ? out.present_interval_ns : vblank_ns);
    if (wait_ns > 0)
    {
        SleepPacedNs(wait_ns);
        out.slept = true;
    }
}

void PacedLoop::PlanExplicitRate(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                                 std::int64_t vblank_ns)
{
    auto target_hz = static_cast<double>(m_frame_limit);
    if (m_frame_limit == core::kFrameLimitAdaptive)
    {
        target_hz = m_display_hz > 0.0 ? m_display_hz : core::kDefaultDisplayRefreshHz;
    }
    out.present_interval_ns = std::max<std::int64_t>(
        kMinPresentIntervalNs,
        std::llround(static_cast<double>(core::FrameClock::kNsPerSecond) / target_hz));
    const double console_hz =
        static_cast<double>(core::FrameClock::kNsPerSecond) / static_cast<double>(vblank_ns);
    const bool high_rate_present = ShouldPresentHighRate(allow_idle_present, m_decoupled_render);
    const bool idle_allowed =
        high_rate_present && target_hz > console_hz * core::kIdleInterpolationRefreshMargin;
    out.idle_present = idle_allowed;
    // When driver VSync already caps presentation at or below target_hz, or when target_hz is at
    // or above the console VBlank rate, every simulated VBlank can present without exceeding
    // target_hz; gating on a software deadline would only phase-beat and drop frames.
    constexpr double kVsyncMatchRatio = 0.98;
    constexpr double kConsoleMatchRatio = 0.995;
    const bool vsync_caps_rate =
        driver_vsync && m_display_hz > 0.0 && target_hz >= m_display_hz * kVsyncMatchRatio;
    const bool console_caps_rate = target_hz >= console_hz * kConsoleMatchRatio;
    const bool due = vsync_caps_rate || m_next_present_tp == SteadyTp{} ||
                     NsBetween(out.sim_start, m_next_present_tp) <= kFramePresentToleranceNs;
    if (out.vblanks > 0U)
    {
        out.present = console_caps_rate || due;
        return;
    }
    if (idle_allowed && due && TrySkipIdleForVBlank(out, driver_vsync, vblank_ns))
    {
        return;
    }
    out.present = idle_allowed && due;
    if (!out.present)
    {
        SleepExplicitIdle(out, vblank_ns);
    }
}

PacedPlan PacedLoop::PlanCappedTick(PacedPlan out, unsigned speed, unsigned mult,
                                    std::int64_t dt_ns, bool allow_idle_present)
{
    m_clock.SetSpeedRatio(1, 1);
    const std::int64_t vblank_ns = m_clock.VBlankDurationNs();
    const double console_hz = vblank_ns > 0 ? static_cast<double>(core::FrameClock::kNsPerSecond) /
                                                  static_cast<double>(vblank_ns)
                                            : core::kDefaultDisplayRefreshHz;
    const bool driver_vsync = platform::gfx::IsDriverVsyncActive();
    // Under driver VSync at 1x speed, limit catch-up to 1 tick so a single host jitter
    // blip does not trigger a 2-VBlank burst that misses the next VBlank too.
    m_clock.SetMaxCatchupTicks((speed == 1U && driver_vsync) ? 1U : kPlanCatchupTicks);
    const bool high_rate_present = ShouldPresentHighRate(allow_idle_present, m_decoupled_render);
    const bool will_idle_present =
        high_rate_present && m_display_hz > console_hz * core::kIdleInterpolationRefreshMargin;
    const bool vsync_mode =
        m_frame_limit == core::kFrameLimitFollowVsync || m_frame_limit == core::kFrameLimitAdaptive;
    const int harmonic_k =
        (!m_clock.IsPaused() && mult == 1U && driver_vsync && speed == 1U && vsync_mode)
            ? ResolveHarmonicVsyncHalfRatio(m_display_hz, console_hz)
            : 0;
    bool harmonic_locked = false;
    if (harmonic_k > 0 && m_display_hz > 0.0 && vblank_ns > 0)
    {
        const std::int64_t display_period_ns = std::max<std::int64_t>(
            1, std::llround(static_cast<double>(core::FrameClock::kNsPerSecond) / m_display_hz));
        const bool dt_in_window =
            dt_ns >= (display_period_ns / 2) && dt_ns <= ((display_period_ns * 3) / 2);
        if (dt_in_window && harmonic_k == 2 && !will_idle_present)
        {
            m_harmonic_rem_ns = 0;
            m_clock.Reset();
            out.clock_plan = m_clock.Advance(vblank_ns);
            harmonic_locked = true;
        }
        else if (dt_in_window && harmonic_k >= 3 && will_idle_present)
        {
            const std::int64_t numerator = (2 * vblank_ns) + m_harmonic_rem_ns;
            const std::int64_t step_ns = numerator / harmonic_k;
            m_harmonic_rem_ns = numerator % harmonic_k;
            out.clock_plan = m_clock.Advance(step_ns);
            harmonic_locked = true;
        }
    }
    if (!harmonic_locked)
    {
        m_harmonic_rem_ns = 0;
        out.clock_plan = m_clock.Advance(dt_ns);
    }
    const std::uint64_t scaled =
        static_cast<std::uint64_t>(out.clock_plan.vblanks) * static_cast<std::uint64_t>(mult);
    out.vblanks = out.clock_plan.vblanks > 0U
                      ? static_cast<unsigned>(std::min<std::uint64_t>(scaled, kMaxBatchVBlanks))
                      : 0U;
    out.driver_vsync = driver_vsync;
    if (m_frame_limit == core::kFrameLimitFollowVsync)
    {
        PlanFollowVsync(out, allow_idle_present, driver_vsync, vblank_ns);
    }
    else if (m_frame_limit == core::kFrameLimitUnlimited)
    {
        PlanUnlimited(out, allow_idle_present, vblank_ns);
    }
    else
    {
        PlanExplicitRate(out, allow_idle_present, driver_vsync, vblank_ns);
    }
    TracePlan(speed, false, out.vblanks, out.slept, out.clock_plan.vblanks, dt_ns,
              out.driver_vsync);
    return out;
}

std::chrono::steady_clock::time_point PacedLoop::PresentFrame(gfx::IHostVideo& video,
                                                              const PacedPlan& plan, bool flush,
                                                              SteadyTp present_start)
{
    if (!plan.present)
    {
        return present_start;
    }
    {
        CORE_ZONE_SCOPED_N("Host::Present");
        video.Present(flush);
    }
    const SteadyTp present_end = std::chrono::steady_clock::now();
    // Under driver VSync, completion aligns to hardware VBlank; under software pacing, anchor
    // to present_start on the effective console/limit cadence so Present() lands on a flat grid.
    const std::int64_t pace_interval_ns =
        plan.driver_vsync || plan.idle_present
            ? plan.present_interval_ns
            : std::max(plan.present_interval_ns, m_clock.VBlankDurationNs());
    const SteadyTp anchor = plan.driver_vsync ? present_end : present_start;
    m_next_present_tp = AdvanceNextPresentTime(m_next_present_tp, anchor, pace_interval_ns);
    return present_end;
}

bool PacedLoop::ShouldSleepAfterPresent(const PacedPlan& plan) const noexcept
{
    // Software-paced presents wait right before Present() so present-to-present intervals stay
    // flat regardless of sim/GPU jitter; only skipped/idle ticks sleep after EndTick.
    if (plan.present || plan.slept || plan.clock_plan.time_to_next_tick_ns <= 0)
    {
        return false;
    }
    if (m_frame_limit == core::kFrameLimitFollowVsync)
    {
        return !plan.driver_vsync;
    }
    return true;
}

void PacedLoop::SleepAfterPresent(const PacedPlan& plan, SteadyTp present_end)
{
    if (!ShouldSleepAfterPresent(plan))
    {
        return;
    }
    core::PauseScope paused;
    SleepUntilNextWork(plan, present_end, m_next_present_tp, m_clock.VBlankDurationNs());
}

namespace
{
void WaitBeforeSoftwarePresent(SteadyTp sim_end, SteadyTp next_present,
                               std::int64_t interval_ns) noexcept
{
    if (next_present == SteadyTp{})
    {
        return;
    }
    const auto wait_ns =
        core::Clamp<std::int64_t>(NsBetween(sim_end, next_present), 0, interval_ns);
    if (wait_ns > 0)
    {
        core::PauseScope paused;
        SleepPacedNs(wait_ns);
    }
}

std::int64_t ResolveSoftwarePresentIntervalNs(const PacedPlan& plan, std::int64_t vblank_ns,
                                              bool decoupled_render) noexcept
{
    if (plan.idle_present || (decoupled_render && plan.present_interval_ns > 0))
    {
        return plan.present_interval_ns;
    }
    return std::max(plan.present_interval_ns, vblank_ns);
}

float ElapsedMs(std::chrono::steady_clock::time_point from,
                std::chrono::steady_clock::time_point to)
{
    return static_cast<float>(std::chrono::duration<double, std::milli>(to - from).count());
}

void RefreshLiveMotionAlpha(const PacedPlan& plan, bool uncapped, bool paused,
                            bool decoupled_render, std::int64_t vblank_ns,
                            std::chrono::steady_clock::time_point present_start) noexcept
{
    // Enable smooth fractional alpha for Smooth/Fluid always, and for Standard when decoupled
    // rendering is active.
    const bool interp_fractional =
        !uncapped && (IsHighHzInterpolationEnabled() ||
                      (platform::gfx::MotionInterpolationModeValue() > 0 && decoupled_render));
    const bool refresh_alpha = interp_fractional && !paused && vblank_ns > 0;
    const double live_alpha =
        refresh_alpha
            ? core::Clamp(plan.clock_plan.alpha +
                              (static_cast<double>(NsBetween(plan.sim_start, present_start)) /
                               static_cast<double>(vblank_ns)),
                          0.0, 1.0)
            : plan.clock_plan.alpha;
    platform::gfx::SetMotionInterpolationAlpha(
        interp_fractional ? static_cast<float>(live_alpha) : 0.0F, interp_fractional);
}
} // namespace

bool MaybeWaitBeforeSoftwarePresent(const PacedPlan& plan, bool uncapped, SteadyTp sim_end,
                                    SteadyTp next_present, std::int64_t vblank_ns,
                                    bool decoupled_render) noexcept
{
    if (uncapped || plan.driver_vsync || !plan.present)
    {
        return false;
    }
    WaitBeforeSoftwarePresent(sim_end, next_present,
                              ResolveSoftwarePresentIntervalNs(plan, vblank_ns, decoupled_render));
    return true;
}

PacedTickTiming PacedLoop::EndTick(gfx::IHostVideo& video, const PacedPlan& plan, bool uncapped,
                                   bool flush)
{
    CORE_ZONE_SCOPED_N("PacedLoop::EndTick");
    const auto sim_end = std::chrono::steady_clock::now();
    const bool waited_before = MaybeWaitBeforeSoftwarePresent(
        plan, uncapped, sim_end, m_next_present_tp, m_clock.VBlankDurationNs(), m_decoupled_render);
    const auto present_start = std::chrono::steady_clock::now();
    RefreshLiveMotionAlpha(plan, uncapped, m_clock.IsPaused(), m_decoupled_render,
                           m_clock.VBlankDurationNs(), present_start);
    const auto present_end = PresentFrame(video, plan, flush, present_start);
    if (!uncapped && !waited_before)
    {
        SleepAfterPresent(plan, present_end);
    }
    const auto after_tp = std::chrono::steady_clock::now();
    const float tick_sim_ms = ElapsedMs(plan.sim_start, sim_end);
    const float tick_input_step_ms =
        plan.input_polled && plan.vblanks > 0U
            ? std::max(0.0F, ElapsedMs(plan.input_done, plan.sim_start))
            : 0.0F;
    if (!plan.present)
    {
        m_pending_vblanks += plan.vblanks;
        m_pending_sim_ms += tick_sim_ms;
        m_pending_input_step_ms = std::max(m_pending_input_step_ms, tick_input_step_ms);
        const PacedTickTiming timing{.sim_ms = tick_sim_ms,
                                     .input_step_ms = tick_input_step_ms,
                                     .pace_ms = ElapsedMs(present_end, after_tp),
                                     .vblanks = plan.vblanks,
                                     .presented = false};
        TraceTickEnd(timing);
        return timing;
    }
    const PacedTickTiming timing{
        .total_ms = ElapsedMs(m_prev_frame_tp, after_tp),
        .sim_ms = m_pending_sim_ms + tick_sim_ms,
        .input_step_ms = std::max(m_pending_input_step_ms, tick_input_step_ms),
        .present_wall_ms = ElapsedMs(present_start, present_end),
        .pace_ms = ElapsedMs(sim_end, present_start) + ElapsedMs(present_end, after_tp),
        .vblanks = m_pending_vblanks + plan.vblanks,
        .presented = true};
    m_pending_vblanks = 0U;
    m_pending_sim_ms = 0.0F;
    m_pending_input_step_ms = 0.0F;
    m_prev_frame_tp = after_tp;
    TraceTickEnd(timing);
    return timing;
}

void SetWindowTitle(const char* title)
{
    if (title == nullptr)
    {
        return;
    }
    std::strncpy(s_host.title.data(), title, s_host.title.size() - 1U);
    s_host.title.back() = '\0';
    if (s_host.window)
    {
        SDL_SetWindowTitle(s_host.window.get(), s_host.title.data());
    }
}

} // namespace frontend

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    bool InitPlatform(void)
    {
        return platform::InitHostPlatform();
    }

    void ResetPlatform(void)
    {
        platform::gfx::detail::ResetGPUState();
        platform::ShutdownHostPlatform();
    }

    void PsxBackend_SetTitle(const char* str)
    {
        platform::SetWindowTitle(str);
    }
}
// NOLINTEND(readability-identifier-naming)
