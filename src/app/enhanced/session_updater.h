#pragma once

#include "ui/screens/overlay.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef BOF3_HAS_UPDATER
  #include "updater/update.h"
#endif

namespace runtime
{

enum class UpdateLifecyclePhase : std::uint8_t
{
    Idle = 0,
    Checking,
    Staging,
    Verifying,
    Applying,
    ReadyToRestart,
    Failed,
    Stopping,
};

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
#ifdef BOF3_HAS_UPDATER
    UpdateSourceConfig source{};
    UpdateFetchFn fetch_fn;
    PendingScheduleFn schedule_fn;
#endif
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
    void SkipVersion(std::string_view version);
    void WaitIdle();

    [[nodiscard]] std::string StatusSummary() const;
    [[nodiscard]] std::optional<ui::UpdatePromptInfo> PollPrompt();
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
