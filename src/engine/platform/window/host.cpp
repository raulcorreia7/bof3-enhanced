#include "engine/platform/window/host.h"

#include "compat/psx/gpu/video.h"
#include "compat/psx/kernel/vsync.h"
#include "engine/core/clock.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/log/metrics.h"
#include "engine/core/log/profile.h"
#include "engine/core/log/trace.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/raii.h"
#include "engine/core/state_machine.h"
#include "engine/core/text/strings.h"
#include "engine/platform/api/events.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/os/cpu.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/sdl/vulkan_device.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/frame_pacer.h"
#include "engine/platform/window/sdl_convert.h"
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
inline constexpr bool kSupportsVulkan = !core::kPlatformWasm;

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

void ApplyFullscreenState(bool fullscreen)
{
    if (core::kPlatformWasm)
    {
        // Browser fullscreen is owned by the web shell (document.documentElement),
        // never by SDL promoting #canvas alone into the browser Top Layer.
        s_host.fullscreen = false;
        return;
    }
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

void RequestTimingReset() noexcept
{
    SDL_SetAtomicInt(&s_host.timing_reset, static_cast<int>(TimingResetConsumer::Pacer) |
                                               static_cast<int>(TimingResetConsumer::GPU));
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
        RequestTimingReset();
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
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        s_host.fullscreen = event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
        RefreshHostWindowPixels(true);
        RequestTimingReset();
        break;
    case SDL_EVENT_WINDOW_RESTORED:
        RequestTimingReset();
        RefreshHostWindowPixels(true);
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
        if (core::math::Abs(static_cast<int>(event.gaxis.value)) >= kCursorHideAxisThreshold)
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
        s_host.cursor_seen_ns = 0U;
    }
}

void PollHostEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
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

void InstallHostLog()
{
    SDL_SetLogOutputFunction(ForwardSDLLog, nullptr);
}

bool IsHandheldOrGamescopeSession() noexcept
{
    if (gfx::IsGamescopeOrHandheldSession())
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
        .steam_deck = gfx::IsGamescopeOrHandheldSession() ||
                      gfx::QueryGpuFeatureCapabilities().adapter == gfx::GpuAdapterClass::SteamDeck,
    };
}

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
           is_windowless(core::os::GetEnv(SDL_HINT_VIDEO_DRIVER));
}

bool InitHostVideo(bool headless)
{
    if constexpr (core::kPlatformWasm)
    {
        // Drive frames via emscripten_set_main_loop_arg (rAF), so keep SDL3 from calling
        // emscripten_sleep(0) on every Present/Delay inside the main loop.
        (void)SDL_SetHint(SDL_HINT_EMSCRIPTEN_ASYNCIFY, "0");
        // Scope SDL keyboard capture to #canvas so shell UI controls and inputs stay usable.
        (void)SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#canvas");
    }
    platform::input::ConfigureGamepadHints();
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_Init: {}", err);
        s_host.last_init_error = std::format("Video subsystem failed to start ({}).", err);
        return false;
    }
    core::os::SetCPUFeatures({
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
    SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if constexpr (core::kPlatformWasm)
    {
        // Include SDL_WINDOW_OPENGL upfront so SDL_CreateRenderer("opengles2") does not
        // recreate the Emscripten window and clobber responsive CSS sizing to 1x1 on HiDPI.
        if (s_host.preferred_renderer != RendererMode::Software)
        {
            window_flags |= SDL_WINDOW_OPENGL;
        }
    }
    s_host.window.reset(SDL_CreateWindow(s_host.title.data(), kDefaultWindowWidth,
                                         kDefaultWindowHeight, window_flags));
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

namespace gfx
{
bool SoftwareRendering() noexcept
{
    return UsesSdlRendererFallback();
}
} // namespace gfx

std::optional<RendererMode> ParseRendererMode(std::string_view text) noexcept
{
    const std::string_view trimmed = core::string::TrimAscii(text);
    if (core::string::EqualsIgnoreCaseAscii(trimmed, "auto"))
    {
        return RendererMode::Auto;
    }
    if (core::string::EqualsIgnoreCaseAscii(trimmed, "vulkan"))
    {
        return RendererMode::Vulkan;
    }
    if constexpr (core::kSupportsGlesRenderer)
    {
        if (core::string::EqualsIgnoreCaseAscii(trimmed, "opengles") ||
            core::string::EqualsIgnoreCaseAscii(trimmed, "gles") ||
            core::string::EqualsIgnoreCaseAscii(trimmed, "opengl") ||
            (core::kPlatformWasm && (core::string::EqualsIgnoreCaseAscii(trimmed, "webgl2") ||
                                     core::string::EqualsIgnoreCaseAscii(trimmed, "webgl"))))
        {
            return RendererMode::OpenGLES;
        }
    }
    if (core::string::EqualsIgnoreCaseAscii(trimmed, "software"))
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
    const std::string_view trimmed = core::string::TrimAscii(env_value);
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
    if (core::string::EqualsIgnoreCaseAscii(active, "software"))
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
    if constexpr (core::kPlatformAndroid)
    {
        tried_gles = true;
    }
    if constexpr (core::kSupportsGlesRenderer)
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
    if constexpr (core::kPlatformAndroid)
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
} // namespace

static bool InitRenderer()
{
    s_host.active_renderer = ActiveRendererBackend::None;
    s_host.active_renderer_name.clear();
    const std::optional<RendererMode> resolved =
        ResolveRequestedRenderer(s_host.preferred_renderer, core::os::GetEnv("BOF3_RENDERER"));
    if (!resolved.has_value())
    {
        s_host.last_init_error =
            core::kSupportsGlesRenderer
                ? "Renderer must be auto, vulkan, opengles (or gles/opengl), or software."
                : "Renderer must be auto, vulkan, or software.";
        return false;
    }
    const RendererMode mode = *resolved;
    const RendererFallbackPlan plan =
        ResolveRendererFallbackPlan(mode, kSupportsVulkan, core::kSupportsGlesRenderer);
    if (plan.count == 0U)
    {
        if constexpr (core::kPlatformWasm)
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
        core::os::ConfigureCurrentThreadForPacing();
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
    if (core::kPlatformWasm || s_host.headless_mode || IsWindowlessVideoDriver() ||
        IsHandheldOrGamescopeSession())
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
    if (core::kPlatformWasm || s_host.headless_mode || IsWindowlessVideoDriver() ||
        IsHandheldOrGamescopeSession())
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
    s_host.fullscreen = false;
    s_host.pending_fullscreen.reset();
    s_host.cursor_seen_ns = 0U;
    SDL_SetAtomicInt(&s_host.quit_requested, 0);
    SDL_SetAtomicInt(&s_host.in_background, 0);
    SDL_SetAtomicInt(&s_host.timing_reset, 0);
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
    float density = SDL_GetWindowPixelDensity(s_host.window.get());
    if (density <= 0.0F)
    {
        density = 1.0F;
    }
    SDL_SetWindowSize(s_host.window.get(),
                      core::math::RoundAwayFromZero(static_cast<float>(width) / density),
                      core::math::RoundAwayFromZero(static_cast<float>(height) / density));
    SDL_SyncWindow(s_host.window.get());
    if (SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h))
    {
        platform::gfx::detail::GPUNotifyWindowResized(s_host.win_w, s_host.win_h);
    }
}

void SetHeadlessMode(bool headless)
{
    s_host.headless_mode = headless;
}

void SetFullscreen(bool fullscreen)
{
    if (core::kPlatformWasm || fullscreen == IsFullscreen())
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
    const char* base = detail::HostExecutableBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path BundledModsDir(const std::filesystem::path& exe_dir)
{
    return core::kPlatformAndroid ? (exe_dir / "bundled-mods") : (exe_dir / "mods");
}

std::filesystem::path ResolveConfigDir(std::string_view config_name, std::string_view extra_marker)
{
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (core::fs::Exists(exe_dir / "portable.txt") ||
                             core::fs::Exists(exe_dir / std::format("{}.toml", config_name)) ||
                             (!extra_marker.empty() && core::fs::Exists(exe_dir / extra_marker))))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    const std::string pref = HostOs().PrefPath("", pref_app.c_str());
    return pref.empty() ? std::filesystem::path{} : std::filesystem::path(pref);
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
    if (!rgb || w <= 0 || h <= 0 || !core::fs::EnsureParentDir(path))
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
    if (!rgb || w <= 0 || h <= 0 || !core::fs::EnsureParentDir(path))
    {
        return false;
    }
    const core::memory::UniqueFile out = core::fs::OpenFile(path, "wb");
    if (!out)
    {
        return false;
    }
    const std::size_t pixel_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    const int header_written = std::fprintf(out.get(), "P6\n%d %d\n255\n", w, h);
    const std::size_t pixels_written =
        std::fwrite(rgb.get(), static_cast<std::size_t>(kRgbBpp), pixel_count, out.get());
    return header_written > 0 && pixels_written == pixel_count && std::ferror(out.get()) == 0;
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
}
// NOLINTEND(readability-identifier-naming)
