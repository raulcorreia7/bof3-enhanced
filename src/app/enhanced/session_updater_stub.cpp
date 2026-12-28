#include "app/enhanced/session_updater.h"

#include "base/feature_flags.h"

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
        std::error_code ec;
        const std::filesystem::path launcher = install_dir / kLauncherExeName;
        if (std::filesystem::is_regular_file(launcher, ec) && !ec)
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

void SessionUpdater::SkipVersion(std::string_view) {}

void SessionUpdater::WaitIdle() {}

std::string SessionUpdater::StatusSummary() const
{
    return "Updates unavailable";
}

std::optional<ui::UpdatePromptInfo> SessionUpdater::PollPrompt()
{
    return std::nullopt;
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
