#include "engine/core/build_info.h"
#include "engine/core/clock.h"
#include "engine/core/feature_flags.h"
#include "engine/core/math/math.h"
#include "engine/platform/os/os.h"
#include "engine/platform/window/update_process.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/updater/cli.h"
#include "engine/updater/update.h"
#include "hosts/launcher/config.h"
#include "hosts/launcher/flow.h"
#include "hosts/launcher/state.h"
#include "hosts/launcher/ui/card.h"
#include "hosts/launcher/ui/window.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace runtime
{
namespace
{

constexpr std::int64_t kWindowDelayMs = 250;
constexpr std::int64_t kPollDelayNs = 10'000'000;

int LaunchGame(const Invocation& invocation)
{
    std::string error;
    if (!core::os::LaunchProcessDetached(invocation.game_executable, invocation.game_args, &error))
    {
        std::fprintf(stderr, "bof3-launcher: could not start the game: %s\n",
                     error.empty() ? "unknown error" : error.c_str());
        return 1;
    }
    return 0;
}

const char* UpdateStatusText(const runtime::UpdateCheck& check)
{
    if (check.update_available)
    {
        return "update available";
    }
    if (runtime::CompareVersions(check.latest_version, check.current_version) < 0)
    {
        return "ahead of latest release";
    }
    return "up to date";
}

int PrintUpdateStatus(std::string_view command, const runtime::UpdateCheck& check)
{
    std::printf("%.*s %s (latest %s): %s\n", static_cast<int>(command.size()), command.data(),
                check.current_version.c_str(), check.latest_version.c_str(),
                UpdateStatusText(check));
    if (check.update_available)
    {
        std::printf("asset: %s\n%s\n", check.asset_name.c_str(), check.asset_url.c_str());
    }
    return 0;
}

int RunUpdateDownload(const Invocation& invocation, std::string_view command,
                      const runtime::UpdateCheck& check, const runtime::UpdateFetchFn& fetch)
{
    std::error_code ec;
    const std::filesystem::path out =
        invocation.out_dir.empty() ? std::filesystem::current_path(ec) : invocation.out_dir;
    const runtime::UpdateDownload download =
        runtime::DownloadUpdateWithFetcher(check, out, true, fetch);
    if (!download.ok)
    {
        if (runtime::CompareVersions(check.latest_version, check.current_version) < 0)
        {
            std::printf("%.*s: %s\n", static_cast<int>(command.size()), command.data(),
                        download.message.c_str());
            return 0;
        }
        std::fprintf(stderr, "%.*s: %s\n", static_cast<int>(command.size()), command.data(),
                     download.message.c_str());
        return 1;
    }
    std::printf("%.*s: %s\n", static_cast<int>(command.size()), command.data(),
                download.message.c_str());
    std::printf("saved: %s\n", download.path.string().c_str());
    return 0;
}

int RunStageNextLaunch(const Invocation& invocation, std::string_view command,
                       const runtime::UpdateCheck& check, const runtime::UpdateFetchFn& fetch)
{
    const std::filesystem::path data_root = invocation.settings_file.parent_path();
    std::string temp_error;
    const std::filesystem::path temp_root =
        platform::ResolveWritableUpdateTempRoot(data_root, &temp_error);
    if (temp_root.empty() && ShouldStageUpdate(check, invocation.settings.force_update))
    {
        std::fprintf(stderr, "%.*s: %s\n", static_cast<int>(command.size()), command.data(),
                     temp_error.c_str());
        return 1;
    }
    const StageNextLaunchResult result = StageUpdateForNextLaunch(
        StageNextLaunchRequest{
            .install_dir = invocation.install_dir,
            .data_root = data_root,
            .temp_root = temp_root,
            .channel = invocation.settings.channel,
            .force_update = invocation.settings.force_update,
            .command = command,
        },
        check, fetch);
    if (result.exit_code != 0)
    {
        std::fprintf(stderr, "%.*s: %s\n", static_cast<int>(command.size()), command.data(),
                     result.message.c_str());
    }
    else
    {
        std::printf("%.*s: %s\n", static_cast<int>(command.size()), command.data(),
                    result.message.c_str());
    }
    return result.exit_code;
}

int RunUpdateCli(const Invocation& invocation, std::string_view command)
{
    const runtime::UpdateSourceConfig config = invocation.settings.SourceConfig();
    runtime::ResolvedUpdateSource resolved;
    std::string error;
    if (!runtime::ResolveUpdateSource(config, resolved, error))
    {
        std::fprintf(stderr, "%.*s: update source is invalid: %s\n",
                     static_cast<int>(command.size()), command.data(), error.c_str());
        return 1;
    }
    const runtime::UpdateFetchFn fetch = runtime::MakeUpdateFetcher(resolved.custom);
    const runtime::UpdateCheck check =
        runtime::CheckForUpdateWithSourceAndFetcher(config, fetch, core::GetBuildInfo().version);
    if (!check.ok)
    {
        std::fprintf(stderr, "%.*s: update check failed: %s\n", static_cast<int>(command.size()),
                     command.data(), check.error.c_str());
        return 1;
    }
    if (invocation.update_on_next_launch_cli)
    {
        return RunStageNextLaunch(invocation, command, check, fetch);
    }
    if (!invocation.download_update_cli)
    {
        return PrintUpdateStatus(command, check);
    }
    return RunUpdateDownload(invocation, command, check, fetch);
}

bool ExecuteAction(CardAction action, UpdateSession& session)
{
    switch (action)
    {
    case CardAction::UpdateNow:
        session.StartUpdate();
        return false;
    case CardAction::ApplyOnNextLaunch:
        session.ApplyOnNextLaunch();
        return false;
    case CardAction::SkipVersion:
        session.SkipVersion();
        return true;
    case CardAction::TryAgain:
        session.Retry();
        return false;
    case CardAction::Later:
        session.Later();
        return true;
    case CardAction::None:
        break;
    }
    return false;
}

class LauncherRuntime final
{
public:
    explicit LauncherRuntime(const Invocation& invocation)
        : m_invocation(invocation), m_session(invocation)
    {
    }

    int Run()
    {
        m_session.StartCheck();
        m_decision_started_ms = core::clock::NowMs();
        m_started_ms = m_decision_started_ms;
        for (;;)
        {
            if (const std::optional<int> result = Step())
            {
                return *result;
            }
        }
    }

private:
    std::optional<int> Step()
    {
        const SessionSnapshot snapshot = m_session.Snapshot();
        if (const std::optional<int> result = HandleTerminalPhase(snapshot))
        {
            return result;
        }
        const std::int64_t now_ms = core::clock::NowMs();
        AdvancePhase(snapshot.phase, now_ms);
        if (HandleStartupDecision(snapshot) || HandleCountdown(snapshot, now_ms))
        {
            return std::nullopt;
        }
        if (const std::optional<int> result = AdvanceWindow(snapshot, now_ms))
        {
            return result;
        }
        if (!m_window_open)
        {
            core::os::SleepPreciseNs(kPollDelayNs);
            return std::nullopt;
        }
        return HandleCard(snapshot);
    }

    std::optional<int> HandleTerminalPhase(const SessionSnapshot& snapshot)
    {
        if (snapshot.phase == Phase::UpToDate)
        {
            if (m_window_open)
            {
                m_window.Close();
            }
            return LaunchGame(m_invocation);
        }
        if (snapshot.phase != Phase::Launching)
        {
            return std::nullopt;
        }
        if (snapshot.helper_started)
        {
            if (m_window_open)
            {
                m_window.Close();
            }
            return 0;
        }
        return FinishLaunch();
    }

    int FinishLaunch()
    {
        const bool busy = m_session.Busy();
        if (m_window_open && !busy)
        {
            m_window.Close();
        }
        const int result = LaunchGame(m_invocation);
        if (busy)
        {
            std::_Exit(result);
        }
        return result;
    }

    void AdvancePhase(Phase phase, std::int64_t now_ms)
    {
        if (!m_phase_initialized || phase != m_last_phase)
        {
            m_phase_initialized = true;
            m_last_phase = phase;
            m_update_choice_made = false;
            m_decision_started_ms = now_ms;
        }
    }

    bool HandleStartupDecision(const SessionSnapshot& snapshot)
    {
        if (snapshot.phase != Phase::UpdateAvailable || m_update_choice_made)
        {
            return false;
        }
        m_update_choice_made = true;
        const StartupDecision decision = DecideStartupUpdate(
            m_invocation.settings.prompt_enabled, m_invocation.settings.auto_apply,
            m_invocation.settings.content.auto_update, snapshot.self_update_available,
            snapshot.content_update_available);
        if (decision == StartupDecision::AutoUpdate)
        {
            m_session.StartUpdate();
            return true;
        }
        if (decision == StartupDecision::Skip)
        {
            m_session.Later();
            return true;
        }
        return false;
    }

    bool HandleCountdown(const SessionSnapshot& snapshot, std::int64_t now_ms)
    {
        m_countdown_seconds = 0;
        if (snapshot.phase != Phase::UpdateAvailable && snapshot.phase != Phase::Failed)
        {
            return false;
        }
        const int timeout = m_invocation.settings.prompt_timeout_seconds;
        if (timeout <= 0)
        {
            return false;
        }
        const std::int64_t elapsed_ms = now_ms - m_decision_started_ms;
        if (AutoContinueElapsed(timeout, elapsed_ms))
        {
            m_session.Later();
            return true;
        }
        m_countdown_seconds = CountdownSeconds(timeout, elapsed_ms);
        return false;
    }

    std::optional<int> AdvanceWindow(const SessionSnapshot& snapshot, std::int64_t now_ms)
    {
        const bool delay_elapsed = (now_ms - m_started_ms) >= kWindowDelayMs;
        const WindowAction action =
            NextWindowAction(snapshot.phase, m_window_open, m_window_attempted, delay_elapsed);
        if (action == WindowAction::Open)
        {
            return OpenWindow(snapshot);
        }
        if (action == WindowAction::FallbackPlay)
        {
            return LaunchGame(m_invocation);
        }
        return std::nullopt;
    }

    std::optional<int> OpenWindow(const SessionSnapshot& snapshot)
    {
        m_window_attempted = true;
        std::string error;
        if (m_window.Open("Breath of Fire III Enhanced", &error))
        {
            m_window_open = true;
            return std::nullopt;
        }
        std::fprintf(stderr, "bof3-launcher: %s\n", error.c_str());
        if (snapshot.phase == Phase::UpdateAvailable || snapshot.phase == Phase::Failed)
        {
            return LaunchGame(m_invocation);
        }
        return std::nullopt;
    }

    std::optional<int> HandleCard(const SessionSnapshot& snapshot)
    {
        const CardModel model = BuildCard(snapshot, m_strings, m_invocation.settings.show_changelog,
                                          m_countdown_seconds, m_notes_expanded);
        if (model.page != m_last_page)
        {
            m_last_page = model.page;
            m_focus = 0;
            m_notes_expanded = false;
        }
        const WindowInput input = m_window.PollEvents();
        if (input.quit)
        {
            m_session.Later();
            return std::nullopt;
        }
        UpdateFocusForInput(model, input);
        std::optional<CardAction> queued = QueuedAction(model, input);
        DrawCardFrame(model, input, queued);
        return HandleQueuedAction(queued);
    }

    void UpdateFocusForInput(const CardModel& model, const WindowInput& input)
    {
        if (model.actions.empty())
        {
            return;
        }
        const int count = static_cast<int>(model.actions.size());
        m_focus = core::math::Clamp(m_focus, 0, count - 1);
        if (input.focus_prev)
        {
            m_focus = m_focus > 0 ? m_focus - 1 : count - 1;
        }
        if (input.focus_next)
        {
            m_focus = m_focus + 1 < count ? m_focus + 1 : 0;
        }
    }

    [[nodiscard]] std::optional<CardAction> QueuedAction(const CardModel& model,
                                                         const WindowInput& input) const
    {
        if (model.actions.empty())
        {
            return std::nullopt;
        }
        if (input.back)
        {
            return CardAction::Later;
        }
        if (input.confirm)
        {
            return model.actions[static_cast<std::size_t>(m_focus)];
        }
        return std::nullopt;
    }

    void DrawCardFrame(const CardModel& model, const WindowInput& input,
                       std::optional<CardAction>& queued)
    {
        m_window.Draw(
            [&](const ui::Canvas& canvas, const ui::UIFrame& frame)
            {
                const CardLayout layout = LayoutCard(canvas, frame, model, m_strings, m_ui_theme);
                ApplyMouseInput(model, input, layout, queued);
                DrawCard(canvas, frame, model, m_strings, m_focus, input.mouse, m_ui_theme);
            });
    }

    void ApplyMouseInput(const CardModel& model, const WindowInput& input, const CardLayout& layout,
                         std::optional<CardAction>& queued)
    {
        if (input.mouse_moved)
        {
            const int hit = ActionAt(layout, input.mouse);
            if (hit >= 0)
            {
                m_focus = hit;
            }
        }
        if (input.clicked)
        {
            if (!layout.notes_toggle.Empty() && layout.notes_toggle.Contains(input.mouse))
            {
                m_notes_expanded = !m_notes_expanded;
                return;
            }
            const int hit = ActionAt(layout, input.mouse);
            if (hit >= 0 && static_cast<std::size_t>(hit) < model.actions.size())
            {
                queued = model.actions[static_cast<std::size_t>(hit)];
            }
        }
    }

    std::optional<int> HandleQueuedAction(const std::optional<CardAction>& queued)
    {
        if (!queued || !ExecuteAction(*queued, m_session))
        {
            return std::nullopt;
        }
        const SessionSnapshot snapshot = m_session.Snapshot();
        if (snapshot.phase != Phase::Launching)
        {
            return std::nullopt;
        }
        return FinishLaunch();
    }

    const Invocation& m_invocation;
    UpdateSession m_session;
    const Strings m_strings;
    const ui::UITheme m_ui_theme = ui::MakeNeutralTheme();
    Window m_window;
    bool m_window_open = false;
    bool m_window_attempted = false;
    int m_focus = 0;
    Page m_last_page = Page::None;
    bool m_notes_expanded = false;
    Phase m_last_phase = Phase::Checking;
    bool m_phase_initialized = false;
    bool m_update_choice_made = false;
    int m_countdown_seconds = 0;
    std::int64_t m_decision_started_ms = 0;
    std::int64_t m_started_ms = 0;
};

bool ApplyPendingStartupUpdate(const Invocation& invocation)
{
    const std::filesystem::path data_root = invocation.settings_file.parent_path();
    runtime::PendingScheduleFn schedule_fn;
    if constexpr (core::kRequiresDeferredSelfUpdate)
    {
        schedule_fn = [&invocation, &data_root](const runtime::PendingUpdateManifest& manifest,
                                                std::string& error_out)
        {
            return platform::ScheduleSelfUpdate(invocation.install_dir, manifest.staging_dir,
                                                manifest.backup_dir, invocation.game_executable,
                                                invocation.launcher_executable, {}, data_root,
                                                invocation.game_args, &error_out);
        };
    }
    const runtime::PendingApplyResult result =
        runtime::ApplyPendingUpdateIfPresent(data_root, invocation.install_dir, schedule_fn);
    if (result.status != runtime::PendingApplyStatus::None && !result.message.empty())
    {
        std::fprintf(stderr, "bof3-launcher: %s\n", result.message.c_str());
    }
    return result.status == runtime::PendingApplyStatus::Scheduled;
}

int RunLauncher(const Invocation& invocation)
{
    if (ShouldBypassUpdateCheck(invocation))
    {
        return LaunchGame(invocation);
    }
    if (ApplyPendingStartupUpdate(invocation))
    {
        return 0;
    }
    if (!invocation.settings.check_automatically && !invocation.settings.force_update)
    {
        return LaunchGame(invocation);
    }
    LauncherRuntime runtime(invocation);
    return runtime.Run();
}
} // namespace

int Main(int argc, char** argv)
{
    if (core::os::IsUpdateHelperInvocation(argc, argv))
    {
        return core::os::RunUpdateHelper(argc, argv);
    }
    const Invocation invocation = ParseInvocation(argc, argv);
    if (!invocation.cli_error.empty())
    {
        std::fprintf(stderr, "bof3-launcher: %s\n", invocation.cli_error.c_str());
        return 2;
    }
    const std::string command = argc > 0 && argv != nullptr && argv[0] != nullptr
                                    ? std::filesystem::path(argv[0]).stem().string()
                                    : std::string("bof3-launcher");
    if (invocation.check_update_cli || invocation.download_update_cli ||
        invocation.update_on_next_launch_cli)
    {
        return RunUpdateCli(invocation, command);
    }
    return RunLauncher(invocation);
}

} // namespace runtime

int main(int argc, char** argv)
{
    return runtime::Main(argc, argv);
}
