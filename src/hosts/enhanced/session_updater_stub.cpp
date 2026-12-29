#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "hosts/enhanced/session_updater.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace runtime
{

namespace
{
constexpr std::string_view kLauncherExeName =
    core::kPlatformWindows ? "bof3-launcher.exe" : "bof3-launcher";
} // namespace

std::filesystem::path SelectUpdateHelperExecutable(const std::filesystem::path& install_dir,
                                                   const std::filesystem::path& fallback_exe)
{
    if (!install_dir.empty())
    {
        const std::filesystem::path launcher = install_dir / kLauncherExeName;
        if (core::fs::IsRegularFile(launcher))
        {
            return launcher;
        }
    }
    return fallback_exe;
}

struct SessionUpdater::Impl
{
};

SessionUpdater::SessionUpdater() = default;
SessionUpdater::~SessionUpdater() = default;

void SessionUpdater::Configure(SessionUpdaterConfig) {}

void SessionUpdater::StartStartupCheck() {}

void SessionUpdater::CheckAsync() {}

void SessionUpdater::StageNextLaunchAsync(bool) {}

void SessionUpdater::ApplyNowAsync(bool) {}

void SessionUpdater::ForceReinstallAsync() {}

void SessionUpdater::VerifyFilesAsync() {}

void SessionUpdater::Cancel() {}

void SessionUpdater::SkipVersion(std::string_view) {}

void SessionUpdater::ClearSkippedVersion() {}

void SessionUpdater::SetChannel(std::string_view) {}

void SessionUpdater::WaitIdle() {}

std::string SessionUpdater::StatusSummary() const
{
    return "Updates unavailable";
}

std::optional<ui::UpdatePromptInfo> SessionUpdater::PollPrompt()
{
    return std::nullopt;
}

ui::UpdateProgressInfo SessionUpdater::Progress() const
{
    return {};
}

UpdateLifecyclePhase SessionUpdater::LifecyclePhase() const noexcept
{
    return UpdateLifecyclePhase::Idle;
}

bool SessionUpdater::QuitRequested() const noexcept
{
    return false;
}

} // namespace runtime
