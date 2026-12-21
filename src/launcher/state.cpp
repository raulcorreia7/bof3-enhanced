#include "launcher/state.h"

namespace launcher
{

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
    switch (from)
    {
    case Phase::Checking:
        return to == Phase::UpdateAvailable || to == Phase::UpToDate || to == Phase::Failed ||
               to == Phase::Launching;
    case Phase::UpdateAvailable:
        return to == Phase::Downloading || to == Phase::Launching;
    case Phase::Downloading:
        return to == Phase::Verifying || to == Phase::Failed || to == Phase::Launching;
    case Phase::Verifying:
        return to == Phase::Extracting || to == Phase::Failed || to == Phase::Launching;
    case Phase::Extracting:
        return to == Phase::Preparing || to == Phase::Failed || to == Phase::Launching;
    case Phase::Preparing:
        return to == Phase::Applying || to == Phase::Failed || to == Phase::Launching;
    case Phase::Applying:
        return to == Phase::Launching || to == Phase::Failed;
    case Phase::Failed:
        return to == Phase::Checking || to == Phase::Downloading || to == Phase::Launching;
    case Phase::UpToDate:
        return to == Phase::Launching;
    case Phase::Launching:
        return false;
    }
    return false;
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
