#pragma once

#include "base/clock.h"
#include "platform/api/handles.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx
{
class IHostVideo;
} // namespace platform::gfx

namespace platform
{
// Identifies the simulation tick for frame matching, including paused and batched presentations.
[[nodiscard]] std::uint64_t CurrentVideoTick() noexcept;

void PollHostEvents();
[[nodiscard]] std::uint64_t TakePendingInputTimestampNs() noexcept;
void HideIdleHostCursor(std::uint64_t now_ns) noexcept;

void InstallHostLog();

struct HostHardwareInfo
{
    int logical_cpus = 0;
    int system_ram_mib = 0;
    bool steam_deck = false;
};

struct AndroidPlatformContext
{
    void* jni_env = nullptr;
    void* activity = nullptr;
};

[[nodiscard]] HostHardwareInfo ProbeHostHardware() noexcept;
[[nodiscard]] AndroidPlatformContext GetAndroidPlatformContext() noexcept;
[[nodiscard]] std::string ProbeGPUDrivers();
[[nodiscard]] std::string ProbeAudioDevice();
void PreferOffscreenVideo();
void ForceOffscreenVideo();
[[nodiscard]] bool IsWindowlessVideoDriver() noexcept;
[[nodiscard]] const char* HostPlatformName() noexcept;
[[nodiscard]] bool ShowHostConfirmation(const char* title, const char* message, const char* confirm,
                                        const char* cancel);

enum class RendererMode : std::uint8_t
{
    Auto = 0,
    Vulkan = 1,
    OpenGLES = 2,
    Software = 3,
};

enum class ActiveRendererBackend : std::uint8_t
{
    None = 0,
    Vulkan = 1,
    HardwareGLES = 2,
    Software = 3,
};

struct RendererFallbackPlan
{
    std::array<ActiveRendererBackend, 3> order{};
    std::size_t count = 0U;
};

[[nodiscard]] RendererFallbackPlan
ResolveRendererFallbackPlan(RendererMode mode, bool supports_vulkan, bool supports_gles) noexcept;
[[nodiscard]] std::optional<RendererMode> ParseRendererMode(std::string_view text) noexcept;
[[nodiscard]] std::string_view RendererModeName(RendererMode mode) noexcept;
[[nodiscard]] std::optional<RendererMode>
ResolveRequestedRenderer(std::optional<RendererMode> cli_override, const char* env_value) noexcept;
void SetPreferredRenderer(std::optional<RendererMode> mode) noexcept;
[[nodiscard]] std::optional<RendererMode> PreferredRenderer() noexcept;
[[nodiscard]] ActiveRendererBackend ActiveRenderer() noexcept;
[[nodiscard]] std::string_view ActiveRendererName() noexcept;
[[nodiscard]] bool UsesSdlRendererFallback() noexcept;
[[nodiscard]] bool IsCpuSoftwareRenderer() noexcept;

[[nodiscard]] bool InitHostVideo(bool headless);
[[nodiscard]] bool InitHostPlatform();
[[nodiscard]] std::string_view LastHostInitError() noexcept;
void ShowHostErrorDialog(std::string_view title, std::string_view message);
void ShowHostWarningDialog(std::string_view title, std::string_view message);
void ShowHostInfoDialog(std::string_view title, std::string_view message);
void ShutdownHostPlatform();

[[nodiscard]] bool IsHeadlessMode() noexcept;
[[nodiscard]] WindowHandle HostWindowHandle() noexcept;

struct SafeFraction
{
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 1.0F;
    float y1 = 1.0F;
};

[[nodiscard]] SafeFraction WindowSafeFraction() noexcept;
[[nodiscard]] bool IsHostWindowVisible() noexcept;
[[nodiscard]] bool IsHostInBackground() noexcept;
/// Who reacts to a timing reset (return from background). Each consumer clears only its own bit,
/// so the frame pacer and the GPU presenter both see every reset.
enum class TimingResetConsumer : int
{
    Pacer = 1,
    GPU = 2,
};
[[nodiscard]] bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept;
void ApplyPendingHostFullscreen();
// Append supported resolutions and return the desktop bounds in pixels.
[[nodiscard]] std::pair<unsigned, unsigned>
AppendWindowModes(std::vector<std::pair<unsigned, unsigned>>& modes);
void SetHostWindowSizeInPixels(int width, int height);

void SetWindowTitle(const char* title);
void SetHeadlessMode(bool headless);
void SetFullscreen(bool fullscreen);
void ToggleFullscreen();
[[nodiscard]] bool IsFullscreen();
[[nodiscard]] bool IsWindowFocused();
[[nodiscard]] bool QuitRequested();
void RequestQuit();
void ShutdownPlatform();
[[nodiscard]] bool VibrateHostDevice(std::uint16_t low_frequency, std::uint16_t high_frequency,
                                     std::uint32_t duration_ms) noexcept;
void StopHostVibration() noexcept;

[[nodiscard]] std::filesystem::path ExecutableDir();
[[nodiscard]] std::filesystem::path BundledModsDir(const std::filesystem::path& exe_dir);
[[nodiscard]] std::filesystem::path ResolveConfigDir(std::string_view config_name,
                                                     std::string_view extra_marker = {});
[[nodiscard]] bool OpenDirectoryURL(const std::filesystem::path& dir);

[[nodiscard]] bool SaveRgb24PNG(const std::filesystem::path& path,
                                std::span<const std::uint8_t> rgb, int stride_w, int x, int y,
                                int w, int h);
[[nodiscard]] bool SaveRgba32PNG(const std::filesystem::path& path,
                                 std::span<const std::uint8_t> rgba, int w, int h);
[[nodiscard]] bool SaveCapturedFramePNG(const std::filesystem::path& path, bool composite = false);
[[nodiscard]] bool SaveVRAMPpm(const std::filesystem::path& path, int* width_out = nullptr,
                               int* height_out = nullptr);

struct PacedTickTiming
{
    float total_ms = 0.0F;
    float sim_ms = 0.0F;
    float input_step_ms = 0.0F;
    float present_wall_ms = 0.0F;
    float pace_ms = 0.0F;
    unsigned vblanks = 0U;
    bool presented = true;
};

struct PacedPlan
{
    unsigned vblanks = 0U;
    bool slept = false;
    bool present = true;
    // Whether the driver owns presentation timing for the tick this plan produced.
    bool driver_vsync = false;
    // Whether idle interpolated presents are enabled between simulation VBlanks.
    bool idle_present = false;
    core::StepPlan clock_plan{};
    std::int64_t present_interval_ns = 0;
    std::chrono::steady_clock::time_point sim_start{};
    std::chrono::steady_clock::time_point input_done{};
    bool input_polled = false;
};

[[nodiscard]] bool ShouldLockVsyncTick(bool driver_vsync, bool idle_present, unsigned speed,
                                       int frame_limit, double display_hz, double console_hz,
                                       std::int64_t dt_ns, std::int64_t vblank_ns) noexcept;

class PacedLoop
{
public:
    static constexpr unsigned kMaxBatchVBlanks = 64U;

    explicit PacedLoop(bool is_pal = false) noexcept;

    void SetPaused(bool paused) noexcept { m_clock.SetPaused(paused); }

    void SetFrameLimit(int mode) noexcept;
    void SetDecoupledRender(bool enabled) noexcept;

    [[nodiscard]] double VBlankHz() const noexcept
    {
        const std::int64_t duration_ns = m_clock.VBlankDurationNs();
        return duration_ns > 0 ? static_cast<double>(core::FrameClock::kNsPerSecond) /
                                     static_cast<double>(duration_ns)
                               : core::kDefaultDisplayRefreshHz;
    }

    void ResetClock() noexcept;
    [[nodiscard]] PacedPlan BeginTick(unsigned speed = 1U, bool uncapped = false,
                                      bool allow_idle_present = false);
    PacedTickTiming EndTick(gfx::IHostVideo& video, const PacedPlan& plan, bool uncapped,
                            bool flush);

private:
    void RefreshDisplayHzCache() noexcept;
    void PlanFollowVsync(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                         std::int64_t vblank_ns);
    void PlanUnlimited(PacedPlan& out, bool allow_idle_present,
                       std::int64_t vblank_ns) const noexcept;
    void PlanExplicitRate(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                          std::int64_t vblank_ns);
    void SleepExplicitIdle(PacedPlan& out, std::int64_t vblank_ns) noexcept;
    std::chrono::steady_clock::time_point
    PresentFrame(gfx::IHostVideo& video, const PacedPlan& plan, bool flush,
                 std::chrono::steady_clock::time_point present_start);
    [[nodiscard]] bool ShouldSleepAfterPresent(const PacedPlan& plan) const noexcept;
    void SleepAfterPresent(const PacedPlan& plan,
                           std::chrono::steady_clock::time_point present_end);
    PacedPlan PlanCappedTick(PacedPlan out, unsigned speed, unsigned mult, std::int64_t dt_ns,
                             bool allow_idle_present);

    core::FrameClock m_clock;
    bool m_first_frame = true;
    std::chrono::steady_clock::time_point m_prev_clock_tp{};
    std::chrono::steady_clock::time_point m_prev_frame_tp{};
    std::chrono::steady_clock::time_point m_next_present_tp{};
    // Display refresh cached until SDL notifies a display/mode change.
    double m_display_hz = 0.0;
    std::uint64_t m_display_hz_gen = 0U;
    int m_frame_limit = 0;
    bool m_decoupled_render = false;
    unsigned m_pending_vblanks = 0U;
    float m_pending_sim_ms = 0.0F;
    float m_pending_input_step_ms = 0.0F;
};

} // namespace platform
