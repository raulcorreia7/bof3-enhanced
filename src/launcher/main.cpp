#include "base/build_info.h"
#include "base/os.h"
#include "launcher/config.h"
#include "launcher/flow.h"
#include "launcher/state.h"
#include "launcher/ui/card.h"
#include "launcher/ui/window.h"
#include "updater/update.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace launcher
{
namespace
{

constexpr auto kWindowDelay = std::chrono::milliseconds(250);
constexpr auto kPollDelay = std::chrono::milliseconds(10);

CardModel BuildCard(const SessionSnapshot& snapshot, const Strings& strings)
{
    CardModel model;
    model.page = PageForPhase(snapshot.phase);
    model.progress = snapshot.progress;
    switch (snapshot.phase)
    {
    case Phase::Checking:
        model.badge = strings.checking_badge;
        model.heading = strings.checking_title;
        model.message = strings.checking_detail;
        model.indeterminate = true;
        model.actions = {CardAction::Later};
        break;
    case Phase::UpdateAvailable:
    {
        model.badge = strings.available_badge;
        model.heading = strings.available_title;
        model.versions = std::format(
            "{}  ->  {}",
            snapshot.check.current_version.empty() ? "installed" : snapshot.check.current_version,
            snapshot.check.latest_version.empty() ? "new" : snapshot.check.latest_version);
        model.title = snapshot.check.release_title;
        model.message = strings.available_detail;
        model.notes = snapshot.check.release_notes;
        model.actions = {CardAction::UpdateNow, CardAction::Later};
        break;
    }
    case Phase::Downloading:
        model.badge = strings.progress_badge;
        model.heading = strings.downloading;
        model.message = snapshot.check.release_title;
        model.notes = snapshot.check.release_notes;
        model.actions = {CardAction::Later};
        break;
    case Phase::Verifying:
        model.badge = strings.progress_badge;
        model.heading = strings.verifying;
        model.message = snapshot.check.release_title;
        model.actions = {CardAction::Later};
        break;
    case Phase::Extracting:
        model.badge = strings.progress_badge;
        model.heading = strings.extracting;
        model.message = snapshot.check.release_title;
        model.actions = {CardAction::Later};
        break;
    case Phase::Preparing:
        model.badge = strings.progress_badge;
        model.heading = strings.preparing;
        model.message = snapshot.check.release_title;
        model.actions = {CardAction::Later};
        break;
    case Phase::Applying:
        model.badge = strings.progress_badge;
        model.heading = strings.applying;
        model.message = snapshot.check.release_title;
        model.actions = {CardAction::Later};
        break;
    case Phase::Failed:
        model.badge = strings.failed_badge;
        model.heading = strings.failed_title;
        model.message = snapshot.error.empty() ? strings.failed_title : snapshot.error;
        if (!snapshot.technical_detail.empty())
        {
            model.notes = std::format("Details: {}", snapshot.technical_detail);
        }
        model.actions = {CardAction::TryAgain, CardAction::Later};
        break;
    case Phase::UpToDate:
    case Phase::Launching:
        break;
    }
    return model;
}

int LaunchGame(const Invocation& invocation)
{
    std::string error;
    if (!core::LaunchProcessDetached(invocation.game_executable, invocation.game_args, &error))
    {
        std::fprintf(stderr, "bof3-launcher: could not start the game: %s\n",
                     error.empty() ? "unknown error" : error.c_str());
        return 1;
    }
    return 0;
}

const char* UpdateStatusText(const engine::UpdateCheck& check)
{
    if (check.update_available)
    {
        return "update available";
    }
    if (engine::CompareVersions(check.latest_version, check.current_version) < 0)
    {
        return "ahead of latest release";
    }
    return "up to date";
}

int RunUpdateCli(const Invocation& invocation, std::string_view command)
{
    const engine::UpdateSourceConfig config = invocation.settings.SourceConfig();
    engine::ResolvedUpdateSource resolved;
    std::string error;
    if (!engine::ResolveUpdateSource(config, resolved, error))
    {
        std::fprintf(stderr, "%.*s: update source is invalid: %s\n",
                     static_cast<int>(command.size()), command.data(), error.c_str());
        return 1;
    }
    const engine::UpdateFetchFn fetch = engine::MakeUpdateFetcher(resolved.custom);
    const engine::UpdateCheck check =
        engine::CheckForUpdateWithSourceAndFetcher(config, fetch, engine::GetBuildInfo().version);
    if (!check.ok)
    {
        std::fprintf(stderr, "%.*s: update check failed: %s\n", static_cast<int>(command.size()),
                     command.data(), check.error.c_str());
        return 1;
    }
    if (!invocation.download_update_cli)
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
    std::error_code ec;
    const std::filesystem::path out =
        invocation.out_dir.empty() ? std::filesystem::current_path(ec) : invocation.out_dir;
    const engine::UpdateDownload download =
        engine::DownloadUpdateWithFetcher(check, out, true, fetch);
    if (!download.ok)
    {
        if (!check.update_available)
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

bool ExecuteAction(CardAction action, UpdateSession& session)
{
    switch (action)
    {
    case CardAction::UpdateNow:
        session.StartUpdate();
        return false;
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

int RunLauncher(const Invocation& invocation)
{
    if (!invocation.settings.check_automatically)
    {
        return LaunchGame(invocation);
    }
    UpdateSession session(invocation);
    session.StartCheck();
    const Strings strings;
    const theme::UITheme ui_theme = theme::MakeNeutralTheme();
    Window window;
    bool window_open = false;
    bool window_attempted = false;
    int focus = 0;
    Page last_page = Page::None;
    const auto started = std::chrono::steady_clock::now();

    for (;;)
    {
        SessionSnapshot snapshot = session.Snapshot();
        if (snapshot.phase == Phase::UpToDate)
        {
            if (window_open)
            {
                window.Close();
            }
            return LaunchGame(invocation);
        }
        if (snapshot.phase == Phase::Launching)
        {
            if (snapshot.helper_started)
            {
                if (window_open)
                {
                    window.Close();
                }
                return 0;
            }
            const bool busy = session.Busy();
            if (window_open && !busy)
            {
                window.Close();
            }
            const int result = LaunchGame(invocation);
            if (busy)
            {
                std::_Exit(result);
            }
            return result;
        }
        const bool delay_elapsed = std::chrono::steady_clock::now() - started >= kWindowDelay;
        const WindowAction window_action =
            NextWindowAction(snapshot.phase, window_open, window_attempted, delay_elapsed);
        if (window_action == WindowAction::Open)
        {
            window_attempted = true;
            std::string error;
            if (window.Open("Breath of Fire III Enhanced", &error))
            {
                window_open = true;
            }
            else
            {
                std::fprintf(stderr, "bof3-launcher: %s\n", error.c_str());
                if (snapshot.phase == Phase::UpdateAvailable || snapshot.phase == Phase::Failed)
                {
                    return LaunchGame(invocation);
                }
            }
        }
        else if (window_action == WindowAction::FallbackPlay)
        {
            return LaunchGame(invocation);
        }
        if (!window_open)
        {
            std::this_thread::sleep_for(kPollDelay);
            continue;
        }

        CardModel model = BuildCard(snapshot, strings);
        if (model.page != last_page)
        {
            last_page = model.page;
            focus = 0;
        }
        const WindowInput input = window.PollEvents();
        if (input.quit)
        {
            session.Later();
            continue;
        }
        if (!model.actions.empty())
        {
            focus = std::clamp(focus, 0, static_cast<int>(model.actions.size()) - 1);
            if (input.focus_prev)
            {
                focus = focus > 0 ? focus - 1 : static_cast<int>(model.actions.size()) - 1;
            }
            if (input.focus_next)
            {
                focus = focus + 1 < static_cast<int>(model.actions.size()) ? focus + 1 : 0;
            }
        }
        std::optional<CardAction> queued;
        if (input.back && !model.actions.empty())
        {
            queued = CardAction::Later;
        }
        if (input.confirm && !model.actions.empty())
        {
            queued = model.actions[static_cast<std::size_t>(focus)];
        }
        window.Draw(
            [&](const ui::Canvas& canvas, const ui::UIFrame& frame)
            {
                const CardLayout layout = LayoutCard(canvas, frame, model, strings, ui_theme);
                if (input.mouse_moved)
                {
                    const int hit = ActionAt(layout, input.mouse);
                    if (hit >= 0)
                    {
                        focus = hit;
                    }
                }
                if (input.clicked)
                {
                    const int hit = ActionAt(layout, input.mouse);
                    if (hit >= 0 && hit < static_cast<int>(model.actions.size()))
                    {
                        queued = model.actions[static_cast<std::size_t>(hit)];
                    }
                }
                DrawCard(canvas, frame, model, strings, focus, input.mouse, ui_theme);
            });
        if (queued)
        {
            if (ExecuteAction(*queued, session))
            {
                snapshot = session.Snapshot();
                if (snapshot.phase == Phase::Launching)
                {
                    const bool busy = session.Busy();
                    if (!busy)
                    {
                        window.Close();
                    }
                    const int result = LaunchGame(invocation);
                    if (busy)
                    {
                        std::_Exit(result);
                    }
                    return result;
                }
            }
        }
    }
}

} // namespace

int Main(int argc, char** argv)
{
    if (core::IsUpdateHelperInvocation(argc, argv))
    {
        return core::RunUpdateHelper(argc, argv);
    }
    const Invocation invocation = ParseInvocation(argc, argv);
    const std::string command = argc > 0 && argv != nullptr && argv[0] != nullptr
                                    ? std::filesystem::path(argv[0]).stem().string()
                                    : std::string("bof3-launcher");
    if (invocation.check_update_cli || invocation.download_update_cli)
    {
        return RunUpdateCli(invocation, command);
    }
    return RunLauncher(invocation);
}

} // namespace launcher

int main(int argc, char** argv)
{
    return launcher::Main(argc, argv);
}
