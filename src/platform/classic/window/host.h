#pragma once

#include "base/clock.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string_view>

struct SDL_Window;

namespace classic_host
{

class IHostVideo;

void PollHostEvents();

[[nodiscard]] bool InitHostVideo(bool headless);
[[nodiscard]] bool InitHostPlatform();
[[nodiscard]] std::string_view LastHostInitError() noexcept;
void ShowHostErrorDialog(std::string_view title, std::string_view message);
void ShutdownHostPlatform();

[[nodiscard]] bool IsHeadlessMode() noexcept;
[[nodiscard]] SDL_Window* HostWindow() noexcept;
[[nodiscard]] bool IsHostWindowVisible() noexcept;
[[nodiscard]] bool IsHostInBackground() noexcept;
enum class TimingResetConsumer : std::uint8_t
{
    Pacer = 1,
    Gpu = 2,
};
[[nodiscard]] bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept;
void ApplyPendingHostFullscreen();
void SetHostWindowSizeInPixels(int width, int height);

void SetWindowTitle(const char* title);
void SetPreferredRenderer(std::string_view renderer);
[[nodiscard]] std::string_view PreferredRenderer() noexcept;
void SetHeadlessMode(bool headless);
void SetFullscreen(bool fullscreen);
void ToggleFullscreen();
[[nodiscard]] bool IsFullscreen();
[[nodiscard]] bool IsWindowFocused();
[[nodiscard]] bool QuitRequested();
void RequestQuit();
void ShutdownPlatform();

[[nodiscard]] std::filesystem::path ExecutableDir();
[[nodiscard]] std::filesystem::path ResolveConfigDir(std::string_view config_name,
                                                     std::string_view extra_marker = {});

struct PacedTickTiming
{
    float total_ms = 0.0F;
    float sim_ms = 0.0F;
    float input_step_ms = 0.0F;
    float present_wall_ms = 0.0F;
    float pace_ms = 0.0F;
    unsigned vblanks = 0U;
};

struct PacedPlan
{
    unsigned vblanks = 0U;
    bool slept = false;
    core::StepPlan clock_plan{};
    std::chrono::steady_clock::time_point sim_start{};
    std::chrono::steady_clock::time_point input_done{};
    bool input_polled = false;
};

class PacedLoop
{
public:
    static constexpr unsigned kMaxBatchVBlanks = 32U;

    explicit PacedLoop(bool is_pal = false) noexcept;

    void SetPaused(bool paused) noexcept { m_clock.SetPaused(paused); }

    void ResetClock() noexcept;
    [[nodiscard]] PacedPlan BeginTick(unsigned speed = 1U, bool uncapped = false);
    PacedTickTiming EndTick(IHostVideo& video, const PacedPlan& plan, bool uncapped, bool flush);

private:
    core::FrameClock m_clock;
    bool m_first_frame = true;
    std::chrono::steady_clock::time_point m_prev_clock_tp{};
    std::chrono::steady_clock::time_point m_prev_frame_tp{};
};

}
