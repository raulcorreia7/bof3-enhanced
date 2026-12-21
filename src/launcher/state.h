#pragma once

#include <cstdint>

namespace launcher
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

} // namespace launcher
