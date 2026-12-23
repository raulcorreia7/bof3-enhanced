#include "platform/classic/window/host.h"

#include "console/backend.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"

#include "base/bits.h"
#include "base/clock.h"
#include "base/cpu.h"
#include "base/log.h"
#include "base/math.h"
#include "base/os.h"
#include "base/raii.h"
#include "base/trace.h"
#include "platform/classic/video/video.h"
#include "platform/classic/window/host_events.h"
#ifdef __ANDROID__
  #include <SDL3/SDL_system.h>
#endif
#include <SDL3/SDL.h>
#include <SDL3/SDL_cpuinfo.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <ratio>
#include <string>
#include <string_view>
#include <system_error>

namespace platform::gfx::detail
{
bool InitGPUDevice(SDL_Window* window, bool headless);
void ShutdownGPUDevice();
void ResetGPUState();
void GPUNotifyWindowResized(int width, int height);
void GPUNotifyDisplayChanged();
void GPUPrepareForSurfaceChange();
}

namespace platform
{
namespace
{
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

using UniqueWindow = core::UniqueHandle<SDL_Window, SdlDeleter<SDL_DestroyWindow>>;

struct HostPlatformState
{
    UniqueWindow window;
    std::unique_ptr<IHostVideo> software;
    bool initialized = false;
    bool init_ok = false;
    bool headless_mode = false;
    bool window_visible = false;
    bool fullscreen = false;
    bool pending_fullscreen = false;
    bool fullscreen_dirty = false;
    bool event_watch_installed = false;
    int win_w = kDefaultWindowWidth;
    int win_h = kDefaultWindowHeight;
    std::string preferred_renderer;
    std::string last_init_error;
    std::array<char, kTitleCapacity> title{"PSY-Z"};

    SDL_AtomicInt quit_requested{0};
    SDL_AtomicInt in_background{0};
    SDL_AtomicInt timing_reset{0};

    std::array<IEventListener*, static_cast<std::size_t>(HostEventPriority::Count)> listeners{};
};

HostPlatformState s_host;

void ApplyFullscreenState(bool fullscreen)
{
    s_host.fullscreen = fullscreen;
    if (!s_host.window)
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
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 0);
        SDL_SetAtomicInt(&s_host.timing_reset, static_cast<int>(TimingResetConsumer::Pacer) |
                                                   static_cast<int>(TimingResetConsumer::GPU));
    }
    return true;
}

void HandleSystemEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (s_host.window)
        {
            SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
            platform::gfx::detail::GPUNotifyWindowResized(s_host.win_w, s_host.win_h);
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        platform::gfx::detail::GPUNotifyDisplayChanged();
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        SetHostWindowSizeInPixels(s_host.win_w, s_host.win_h);
        break;
    default:
        break;
    }
}

}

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

void PollHostEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        HandleSystemEvent(event);
        for (IEventListener* listener : s_host.listeners)
        {
            if (listener != nullptr)
            {
                listener->OnEvent(event);
            }
        }
    }
}

bool IsWindowlessVideoDriver() noexcept
{
    const char* driver = core::GetEnv(SDL_HINT_VIDEO_DRIVER);
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

bool InitHostVideo(bool headless)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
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

IHostVideo& HostVideo() noexcept
{
    return s_host.software ? *s_host.software : DefaultVideo();
}

void SetPreferredRenderer(std::string_view renderer)
{
    s_host.preferred_renderer.assign(renderer);
}

std::string_view PreferredRenderer() noexcept
{
    return s_host.preferred_renderer;
}

static std::string_view ResolveRequestedRenderer() noexcept
{
    if (!s_host.preferred_renderer.empty())
    {
        return s_host.preferred_renderer;
    }
    const char* env_setting = core::GetEnv("BOF3_RENDERER");
    return (env_setting != nullptr && env_setting[0] != '\0') ? std::string_view{env_setting}
                                                              : std::string_view{"auto"};
}

static void SetSoftwareInitError(std::string_view prior_vulkan_error)
{
    if (!prior_vulkan_error.empty())
    {
        s_host.last_init_error = std::format("Software renderer failed ({}) (Vulkan error: {})",
                                             SDL_GetError(), prior_vulkan_error);
        return;
    }
    s_host.last_init_error = std::format("Software renderer failed ({}).", SDL_GetError());
}

static bool InitRenderer()
{
    const std::string_view renderer = ResolveRequestedRenderer();
    if (renderer != "auto" && renderer != "vulkan" && renderer != "software")
    {
        s_host.last_init_error = "Renderer must be auto, vulkan or software.";
        return false;
    }
    std::string prior_vulkan_error;
    if (renderer != "software")
    {
        if (platform::gfx::detail::InitGPUDevice(s_host.window.get(), s_host.headless_mode))
        {
            return true;
        }
        platform::gfx::detail::ShutdownGPUDevice();
        if (renderer == "vulkan")
        {
            return false;
        }
        prior_vulkan_error = s_host.last_init_error;
        core::Log::Warn("video", "Vulkan unavailable ({}), trying software rendering",
                        prior_vulkan_error);
    }
    s_host.software = CreateSoftwareVideo(s_host.window.get());
    if (!s_host.software)
    {
        SetSoftwareInitError(prior_vulkan_error);
        return false;
    }
    s_host.last_init_error.clear();
    core::Log::Info("video", "Using software rendering");
    return true;
}

bool InitHostPlatform()
{
    if (s_host.initialized)
    {
        return s_host.init_ok;
    }
    s_host.initialized = true;
    if (!InitHostVideo(s_host.headless_mode))
    {
        return false;
    }
    if (!InitRenderer())
    {
        return false;
    }
    if (psx::ActiveVideo() == nullptr)
    {
        psx::SetActiveVideo(&HostVideo());
    }
    s_host.event_watch_installed = SDL_AddEventWatch(OnAppEvent, nullptr);
    s_host.init_ok = true;
    if (s_host.window)
    {
        SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
        platform::gfx::detail::GPUNotifyWindowResized(s_host.win_w, s_host.win_h);
    }
    if (s_host.pending_fullscreen || s_host.fullscreen)
    {
        s_host.fullscreen_dirty = false;
        ApplyFullscreenState(true);
    }
    return true;
}

std::string_view LastHostInitError() noexcept
{
    return s_host.last_init_error;
}

namespace
{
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
}

void ShowHostErrorDialog(std::string_view title, std::string_view message)
{
    core::Log::Error("platform", "{}: {}", title, message);
    if (s_host.headless_mode || IsWindowlessVideoDriver() || IsHandheldOrGamescopeSession())
    {
        return;
    }
    const std::string title_str(title);
    const std::string msg_str(message);
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), msg_str.c_str(),
                                   s_host.window.get());
}

void ShutdownHostPlatform()
{
    if (s_host.event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAppEvent, nullptr);
        s_host.event_watch_installed = false;
    }
    if (psx::ActiveVideo() == &HostVideo())
    {
        psx::SetActiveVideo(nullptr);
    }
    s_host.software.reset();
    platform::gfx::detail::ShutdownGPUDevice();
    s_host.window.reset();
    s_host.window_visible = false;
    SDL_Quit();
    s_host.initialized = false;
    s_host.init_ok = false;
    s_host.last_init_error.clear();
}

namespace gfx::detail
{
void SetHostInitError(std::string_view message)
{
    s_host.last_init_error = std::string(message);
}
}

bool IsHeadlessMode() noexcept
{
    return s_host.headless_mode;
}

SDL_Window* HostWindow() noexcept
{
    return s_host.window.get();
}

bool IsHostWindowVisible() noexcept
{
    return s_host.window_visible;
}

bool IsHostInBackground() noexcept
{
    return SDL_GetAtomicInt(&s_host.in_background) != 0;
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
    if (!s_host.fullscreen_dirty)
    {
        return;
    }
    s_host.fullscreen_dirty = false;
    if (s_host.pending_fullscreen == s_host.fullscreen)
    {
        return;
    }
    platform::gfx::detail::GPUPrepareForSurfaceChange();
    ApplyFullscreenState(s_host.pending_fullscreen);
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
    if (fullscreen == s_host.pending_fullscreen && !s_host.fullscreen_dirty)
    {
        return;
    }
    s_host.pending_fullscreen = fullscreen;
    s_host.fullscreen_dirty = true;
}

void ToggleFullscreen()
{
    SetFullscreen(!IsFullscreen());
}

bool IsFullscreen()
{
    return s_host.fullscreen_dirty ? s_host.pending_fullscreen : s_host.fullscreen;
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

std::filesystem::path ExecutableDir()
{
#ifdef __ANDROID__
    const char* base = SDL_GetAndroidInternalStoragePath();
#else
    const char* base = SDL_GetBasePath();
#endif
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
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
    const core::UniqueHandle<char, SdlDeleter<SDL_free>> pref(
        SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

namespace
{
constexpr int kBackgroundWaitMs = 50;

void SleepPacedNs(std::int64_t sleep_ns) noexcept
{
    if (sleep_ns > 0)
    {
        SDL_DelayPrecise(static_cast<Uint64>(sleep_ns));
    }
}
}

PacedLoop::PacedLoop(bool is_pal) noexcept
    : m_clock(is_pal ? core::VideoStandard::Pal : core::VideoStandard::Ntsc),
      m_prev_clock_tp(std::chrono::steady_clock::now()), m_prev_frame_tp(m_prev_clock_tp)
{
}

void PacedLoop::ResetClock() noexcept
{
    m_clock.Reset();
    m_prev_clock_tp = m_prev_frame_tp = std::chrono::steady_clock::now();
}

PacedPlan PacedLoop::BeginTick(unsigned speed, bool uncapped)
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
    out.sim_start = std::chrono::steady_clock::now();
    const std::int64_t dt_ns =
        m_first_frame
            ? m_clock.VBlankDurationNs()
            : std::chrono::duration_cast<std::chrono::nanoseconds>(out.sim_start - m_prev_clock_tp)
                  .count();
    m_prev_clock_tp = out.sim_start;
    m_first_frame = false;

    const unsigned mult = std::max(1U, speed);
    if (uncapped)
    {
        m_clock.Reset();
        out.vblanks = mult;
        CORE_TRACE_EVENT("plan", "speed={} uncapped=1 vblanks={} slept=0", speed, out.vblanks);
        return out;
    }
    m_clock.SetSpeedRatio(1, 1);
    out.clock_plan = m_clock.Advance(dt_ns);
    // Run at most one real-time VBlank group per tick so a late tick cannot
    // burst catch-up work into the audio ring or a frame spike.
    out.vblanks = out.clock_plan.vblanks > 0U ? std::min(mult, kMaxBatchVBlanks) : 0U;
    if (out.vblanks == 0U && out.clock_plan.time_to_next_tick_ns > 0)
    {
        SleepPacedNs(core::Clamp<std::int64_t>(out.clock_plan.time_to_next_tick_ns, 0,
                                               m_clock.VBlankDurationNs()));
        out.slept = true;
    }
    CORE_TRACE_EVENT("plan", "speed={} uncapped=0 vblanks={} slept={} clock_vblanks={} dt_ns={}",
                     speed, out.vblanks, out.slept ? 1 : 0, out.clock_plan.vblanks, dt_ns);
    return out;
}

PacedTickTiming PacedLoop::EndTick(IHostVideo& video, const PacedPlan& plan, bool uncapped,
                                   bool flush)
{
    const auto present_start = std::chrono::steady_clock::now();
    video.Present(flush);
    const auto present_end = std::chrono::steady_clock::now();
    if (!uncapped && !IsDriverVsyncActive())
    {
        const auto spent_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(present_end - plan.sim_start)
                .count();
        const auto sleep_ns = core::Clamp<std::int64_t>(
            plan.clock_plan.time_to_next_tick_ns - spent_ns, 0, m_clock.VBlankDurationNs());
        if (sleep_ns > 0)
        {
            SleepPacedNs(sleep_ns);
        }
    }
    const auto after_tp = std::chrono::steady_clock::now();
    const auto ms = [](auto a, auto b)
    { return static_cast<float>(std::chrono::duration<double, std::milli>(b - a).count()); };
    const float input_step_ms = plan.input_polled && plan.vblanks > 0U
                                    ? std::max(0.0F, ms(plan.input_done, plan.sim_start))
                                    : 0.0F;
    const PacedTickTiming timing{
        .total_ms = ms(m_prev_frame_tp, after_tp),
        .sim_ms = ms(plan.sim_start, present_start),
        .input_step_ms = input_step_ms,
        .present_wall_ms = ms(present_start, present_end),
        .pace_ms = ms(present_end, after_tp),
        .vblanks = plan.vblanks,
    };
    m_prev_frame_tp = after_tp;
    if (core::Trace::Get().Enabled())
    {
        CORE_TRACE_EVENT(
            "tick_end", "vblanks={} total_ms={:.3f} sim_ms={:.3f} present_ms={:.3f} pace_ms={:.3f}",
            timing.vblanks, timing.total_ms, timing.sim_ms, timing.present_wall_ms, timing.pace_ms);
    }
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

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    bool Classic_InitPlatform(void)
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
