#include "hosts/launcher/state.h"

#include "engine/core/fs/fs.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace runtime
{
namespace
{

constexpr std::int64_t kMillisecondsPerSecond = 1000;
constexpr std::int64_t kCountdownRoundingMs = kMillisecondsPerSecond - 1;

constexpr std::size_t PhaseIndex(Phase phase) noexcept
{
    return static_cast<std::size_t>(phase);
}

constexpr std::size_t kPhaseCount = PhaseIndex(Phase::Failed) + 1U;
static_assert(kPhaseCount <= std::numeric_limits<std::uint16_t>::digits,
              "PhaseMask uses std::uint16_t");

constexpr std::uint16_t PhaseBit(Phase phase) noexcept
{
    return static_cast<std::uint16_t>(1U << PhaseIndex(phase));
}

template <typename... Phases> constexpr std::uint16_t PhaseMask(Phases... phases) noexcept
{
    return static_cast<std::uint16_t>((PhaseBit(phases) | ...));
}

constexpr std::array<std::uint16_t, kPhaseCount> MakeTransitionTable() noexcept
{
    std::array<std::uint16_t, kPhaseCount> table{};
    table[PhaseIndex(Phase::Checking)] =
        PhaseMask(Phase::UpdateAvailable, Phase::UpToDate, Phase::Failed, Phase::Launching);
    table[PhaseIndex(Phase::UpdateAvailable)] = PhaseMask(Phase::Downloading, Phase::Launching);
    table[PhaseIndex(Phase::UpToDate)] = PhaseMask(Phase::Launching);
    table[PhaseIndex(Phase::Downloading)] =
        PhaseMask(Phase::Verifying, Phase::Failed, Phase::Launching);
    table[PhaseIndex(Phase::Verifying)] =
        PhaseMask(Phase::Extracting, Phase::Failed, Phase::Launching);
    table[PhaseIndex(Phase::Extracting)] =
        PhaseMask(Phase::Preparing, Phase::Failed, Phase::Launching);
    table[PhaseIndex(Phase::Preparing)] =
        PhaseMask(Phase::Applying, Phase::Failed, Phase::Launching);
    table[PhaseIndex(Phase::Applying)] = PhaseMask(Phase::Launching, Phase::Failed);
    table[PhaseIndex(Phase::Launching)] = 0U;
    table[PhaseIndex(Phase::Failed)] =
        PhaseMask(Phase::Checking, Phase::Downloading, Phase::Launching);
    return table;
}

constexpr auto kTransitionTable = MakeTransitionTable();

} // namespace

Page PageForPhase(Phase phase) noexcept
{
    switch (phase)
    {
    case Phase::Checking:
        return Page::Checking;
    case Phase::UpdateAvailable:
        return Page::Available;
    case Phase::Downloading:
    case Phase::Verifying:
    case Phase::Extracting:
    case Phase::Preparing:
    case Phase::Applying:
        return Page::Progress;
    case Phase::Failed:
        return Page::Failed;
    case Phase::UpToDate:
    case Phase::Launching:
        return Page::None;
    }
    return Page::None;
}

bool IsProgressPhase(Phase phase) noexcept
{
    return PageForPhase(phase) == Page::Progress;
}

bool CanTransition(Phase from, Phase to) noexcept
{
    if (from == to)
    {
        return true;
    }
    const std::size_t from_idx = PhaseIndex(from);
    const std::size_t to_idx = PhaseIndex(to);
    if (from_idx >= kPhaseCount || to_idx >= kPhaseCount)
    {
        return false;
    }
    return (kTransitionTable[from_idx] & PhaseBit(to)) != 0U;
}

bool EnterPhase(Phase& current, Phase next) noexcept
{
    if (!CanTransition(current, next))
    {
        return false;
    }
    current = next;
    return true;
}

StartupDecision DecideStartupUpdate(bool prompt_enabled, bool auto_apply, bool content_auto_update,
                                    bool self_update, bool content_update) noexcept
{
    if (auto_apply && (self_update || content_update))
    {
        return StartupDecision::AutoUpdate;
    }
    if (content_update && !self_update && content_auto_update)
    {
        return StartupDecision::AutoUpdate;
    }
    if (!prompt_enabled)
    {
        return StartupDecision::Skip;
    }
    return StartupDecision::Prompt;
}

bool AutoContinueElapsed(int timeout_seconds, std::int64_t elapsed_ms) noexcept
{
    if (timeout_seconds <= 0)
    {
        return false;
    }
    return elapsed_ms >= static_cast<std::int64_t>(timeout_seconds) * kMillisecondsPerSecond;
}

int CountdownSeconds(int timeout_seconds, std::int64_t elapsed_ms) noexcept
{
    if (timeout_seconds <= 0)
    {
        return 0;
    }
    const std::int64_t total_ms =
        static_cast<std::int64_t>(timeout_seconds) * kMillisecondsPerSecond;
    const std::int64_t remaining_ms = total_ms - elapsed_ms;
    if (remaining_ms <= 0)
    {
        return 0;
    }
    return static_cast<int>((remaining_ms + kCountdownRoundingMs) / kMillisecondsPerSecond);
}

namespace
{
std::filesystem::path CheckTimestampFile(const std::filesystem::path& data_dir)
{
    return data_dir / "update-check.txt";
}

} // namespace

bool AutomaticCheckDue(const std::filesystem::path& data_dir, int frequency_hours,
                       std::int64_t now_unix)
{
    if (frequency_hours <= 0 || data_dir.empty())
    {
        return true;
    }
    std::string error;
    const auto bytes = core::fs::ReadFileBytes(CheckTimestampFile(data_dir), &error, 64U);
    if (!bytes || bytes->empty())
    {
        return true;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    std::int64_t last = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), last);
    if (ec != std::errc{} || ptr == text.data() || last <= 0 || last > now_unix)
    {
        return true;
    }
    const std::int64_t interval = static_cast<std::int64_t>(frequency_hours) * 3600;
    return now_unix - last >= interval;
}

void RecordAutomaticCheck(const std::filesystem::path& data_dir, std::int64_t now_unix)
{
    if (data_dir.empty() || now_unix <= 0)
    {
        return;
    }
    const std::string text = std::to_string(now_unix);
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    std::string error;
    (void)core::fs::WriteFileAtomic(CheckTimestampFile(data_dir), bytes, &error);
}

WindowAction NextWindowAction(Phase phase, bool window_open, bool window_attempted,
                              bool delay_elapsed) noexcept
{
    if (window_open)
    {
        return WindowAction::Wait;
    }
    const bool result_visible = phase == Phase::UpdateAvailable || phase == Phase::Failed;
    if (result_visible)
    {
        return window_attempted ? WindowAction::FallbackPlay : WindowAction::Open;
    }
    if (!window_attempted && phase == Phase::Checking && delay_elapsed)
    {
        return WindowAction::Open;
    }
    return WindowAction::Wait;
}

} // namespace launcher
