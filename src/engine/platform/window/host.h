#pragma once

#include "engine/platform/api/handles.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

[[nodiscard]] bool EnvFlagTruthy(const char* name) noexcept;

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
void WaitHostEventsTimeoutMs(int timeout_ms) noexcept;

namespace detail
{
[[nodiscard]] const char* HostExecutableBasePath() noexcept;

struct AdaptiveSleepMargin
{
    static constexpr std::int64_t kLowPowerCapNs = 150'000;
    std::int64_t min_ns = 80'000;
    std::int64_t max_ns = 500'000;
    std::int64_t margin_ns = 180'000;

    [[nodiscard]] constexpr std::int64_t EffectiveMarginNs(bool low_power) const noexcept
    {
        const std::int64_t cap = (low_power && kLowPowerCapNs < max_ns) ? kLowPowerCapNs : max_ns;
        const std::int64_t lo = min_ns < cap ? min_ns : cap;
        return margin_ns < lo ? lo : (margin_ns > cap ? cap : margin_ns);
    }

    constexpr void ObserveOversleep(std::int64_t oversleep_ns) noexcept
    {
        const auto clamp_margin = [this](std::int64_t v) constexpr noexcept
        { return v < min_ns ? min_ns : (v > max_ns ? max_ns : v); };
        if (oversleep_ns > margin_ns)
        {
            const std::int64_t boost = (oversleep_ns - margin_ns) / 4;
            margin_ns = clamp_margin(oversleep_ns + boost);
        }
        else if (oversleep_ns >= 0)
        {
            constexpr std::int64_t kCushionNs = 25'000;
            const std::int64_t target = clamp_margin(oversleep_ns + kCushionNs);
            margin_ns = clamp_margin(margin_ns - ((margin_ns - target) / 16));
        }
    }
};
} // namespace detail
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

} // namespace platform
