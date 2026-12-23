#pragma once

#include <cstdint>
#include <filesystem>

namespace runtime
{

enum class Phase : std::uint8_t
{
    Checking = 0,
    UpdateAvailable,
    UpToDate,
    Downloading,
    Verifying,
    Extracting,
    Preparing,
    Applying,
    Launching,
    Failed,
};

enum class Page : std::uint8_t
{
    None = 0,
    Checking,
    Available,
    Progress,
    Failed,
};

enum class CardAction : std::uint8_t
{
    None = 0,
    UpdateNow,
    ApplyOnNextLaunch,
    SkipVersion,
    TryAgain,
    Later,
};

[[nodiscard]] Page PageForPhase(Phase phase) noexcept;
[[nodiscard]] bool IsProgressPhase(Phase phase) noexcept;
[[nodiscard]] bool CanTransition(Phase from, Phase to) noexcept;
[[nodiscard]] bool EnterPhase(Phase& current, Phase next) noexcept;

enum class WindowAction : std::uint8_t
{
    Wait,
    Open,
    FallbackPlay,
};

[[nodiscard]] WindowAction NextWindowAction(Phase phase, bool window_open, bool window_attempted,
                                            bool delay_elapsed) noexcept;

enum class StartupDecision : std::uint8_t
{
    Prompt = 0,
    AutoUpdate,
    Skip,
};

[[nodiscard]] StartupDecision DecideStartupUpdate(bool prompt_enabled, bool auto_apply,
                                                  bool content_auto_update, bool self_update,
                                                  bool content_update) noexcept;
[[nodiscard]] bool AutoContinueElapsed(int timeout_seconds, std::int64_t elapsed_ms) noexcept;
[[nodiscard]] int CountdownSeconds(int timeout_seconds, std::int64_t elapsed_ms) noexcept;
[[nodiscard]] bool AutomaticCheckDue(const std::filesystem::path& data_dir, int frequency_hours,
                                     std::int64_t now_unix);
void RecordAutomaticCheck(const std::filesystem::path& data_dir, std::int64_t now_unix);

} // namespace launcher
