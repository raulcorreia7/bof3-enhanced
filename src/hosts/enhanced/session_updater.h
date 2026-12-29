#pragma once

#include "engine/ui/screens/overlay.h"
#include "engine/updater/update.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

enum class UpdateLifecyclePhase : std::uint8_t
{
    Idle = 0,
    Checking,
    Downloading,
    Verifying,
    Extracting,
    Staging,
    Applying,
    ReadyToRestart,
    Failed,
    Stopping,
};

[[nodiscard]] constexpr bool CanTransitionUpdateLifecycle(UpdateLifecyclePhase from,
                                                          UpdateLifecyclePhase to) noexcept
{
    if (from == UpdateLifecyclePhase::Stopping)
    {
        return to == UpdateLifecyclePhase::Stopping;
    }
    if (to == UpdateLifecyclePhase::Stopping)
    {
        return true;
    }
    switch (from)
    {
    case UpdateLifecyclePhase::Idle:
        return to == UpdateLifecyclePhase::Idle || to == UpdateLifecyclePhase::Checking ||
               to == UpdateLifecyclePhase::Verifying || to == UpdateLifecyclePhase::ReadyToRestart;
    case UpdateLifecyclePhase::Checking:
        return to == UpdateLifecyclePhase::Downloading || to == UpdateLifecyclePhase::Applying ||
               to == UpdateLifecyclePhase::Idle || to == UpdateLifecyclePhase::Failed;
    case UpdateLifecyclePhase::Downloading:
        return to == UpdateLifecyclePhase::Verifying || to == UpdateLifecyclePhase::Idle ||
               to == UpdateLifecyclePhase::Failed;
    case UpdateLifecyclePhase::Verifying:
        return to == UpdateLifecyclePhase::Extracting || to == UpdateLifecyclePhase::Idle ||
               to == UpdateLifecyclePhase::ReadyToRestart || to == UpdateLifecyclePhase::Failed;
    case UpdateLifecyclePhase::Extracting:
        return to == UpdateLifecyclePhase::Staging || to == UpdateLifecyclePhase::Idle ||
               to == UpdateLifecyclePhase::Failed;
    case UpdateLifecyclePhase::Staging:
        return to == UpdateLifecyclePhase::Applying || to == UpdateLifecyclePhase::ReadyToRestart ||
               to == UpdateLifecyclePhase::Idle || to == UpdateLifecyclePhase::Failed;
    case UpdateLifecyclePhase::Applying:
        return to == UpdateLifecyclePhase::ReadyToRestart || to == UpdateLifecyclePhase::Failed;
    case UpdateLifecyclePhase::ReadyToRestart:
        return to == UpdateLifecyclePhase::Idle || to == UpdateLifecyclePhase::Checking ||
               to == UpdateLifecyclePhase::Verifying || to == UpdateLifecyclePhase::ReadyToRestart;
    case UpdateLifecyclePhase::Failed:
        return to == UpdateLifecyclePhase::Checking || to == UpdateLifecyclePhase::Verifying ||
               to == UpdateLifecyclePhase::Idle;
    case UpdateLifecyclePhase::Stopping:
        return false;
    }
    return false;
}

struct SessionUpdaterConfig
{
    std::filesystem::path data_dir;
    std::filesystem::path install_dir;
    std::filesystem::path executable;
    std::filesystem::path module_path;
    std::vector<std::string> launch_args;
    std::string current_version;
    bool auto_check = true;
    bool prompt_enabled = true;
    bool auto_apply = false;
    std::string skip_version;
    std::function<void(std::string_view)> on_skip_version;
    std::function<void(UpdateLifecyclePhase)> on_phase_change;
    UpdateSourceConfig source{};
    UpdateFetchFn fetch_fn;
    PendingScheduleFn schedule_fn;
};

/// Serialized background updater service owned by a running Session.
/// Uses a single worker thread and mutex-guarded state so shutdown never leaks or races.
class SessionUpdater
{
public:
    SessionUpdater();
    ~SessionUpdater();

    SessionUpdater(const SessionUpdater&) = delete;
    SessionUpdater& operator=(const SessionUpdater&) = delete;

    void Configure(SessionUpdaterConfig config);
    void StartStartupCheck();
    void CheckAsync();
    void StageNextLaunchAsync(bool force = false);
    void ApplyNowAsync(bool force = false);
    void ForceReinstallAsync();
    void VerifyFilesAsync();
    void Cancel();
    void SkipVersion(std::string_view version);
    void ClearSkippedVersion();
    void SetChannel(std::string_view channel);
    void WaitIdle();

    [[nodiscard]] std::string StatusSummary() const;
    [[nodiscard]] std::optional<ui::UpdatePromptInfo> PollPrompt();
    [[nodiscard]] ui::UpdateProgressInfo Progress() const;
    [[nodiscard]] UpdateLifecyclePhase LifecyclePhase() const noexcept;
    [[nodiscard]] bool QuitRequested() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::atomic<bool> m_quit_requested{false};
};

/// Prefer a sibling bof3-launcher executable as the detached update helper; fall back to `exe`.
[[nodiscard]] std::filesystem::path
SelectUpdateHelperExecutable(const std::filesystem::path& install_dir,
                             const std::filesystem::path& fallback_exe);

} // namespace runtime
