#include "app/enhanced/game_main.h"

#include "app/enhanced/doctor.h"
#include "console/cdrom/disc.h"
#include "console/kernel/psyq_ext.h"
#include "console/memcard.h"
#include "console/snapshot.h"

#include "base/fs.h"
#include "base/log.h"
#include "base/os.h"
#include "engine/diagnostics/build_info.h"
#include "engine/diagnostics/crash.h"
#include "engine/feature_flags.h"
#include "engine/saves/save_cli.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"

#include <optional>
#ifdef ENGINE_MOD_STORE_HTTP
  #include "engine/update.h"
#endif
#include "engine/worker.h"
#include "platform/video/video.h"
#include "platform/window/bundled_packs.h"
#include "platform/window/host.h"
#include "platform/window/update_process.h"
#include "runtime/game.h"
#include "runtime/machine.h"
#include "session.h"
#include "ui/screens/overlay.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr int kUsageExitCode = 2;

bool CaptureAndWriteSnapshot(const machine::Machine& machine, const std::filesystem::path& path,
                             std::string* error_out = nullptr)
{
    if (path.empty() || !machine.CanSnapshot())
    {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    if (const psx::SnapshotError err = machine.Snapshot(bytes); err != psx::SnapshotError::Ok)
    {
        if (error_out != nullptr)
        {
            *error_out = std::string(SnapshotErrorString(err));
        }
        return false;
    }
    return WriteSnapshotBytes(path, std::move(bytes), nullptr, error_out);
}

int RunDecodeCrashCli(const std::filesystem::path& path, const std::string& command)
{
    std::string status;
    if (!SymbolizeCrashBundle(path, {}, &status))
    {
        std::fprintf(stderr, "%s: cannot decode crash bundle \"%s\": %s\n", command.c_str(),
                     path.string().c_str(), status.c_str());
        return 1;
    }
    std::error_code ec;
    const std::filesystem::path bt_path =
        std::filesystem::is_directory(path, ec) ? (path / "backtrace.txt") : path;
    if (const auto bytes = core::ReadFileBytes(bt_path, &status))
    {
        std::fwrite(bytes->data(), 1U, bytes->size(), stdout);
    }
    return 0;
}

void ReportDiscFailure(Session& app)
{
    core::Log::Close();
    app.observer.WriteReport(kUsageExitCode, "disc unavailable");
}

std::filesystem::path SessionSettingsDir(const Session& app)
{
    if (app.options.headless)
    {
        if (const char* path = core::GetEnv("BOF3_REPLAY_CONFIG_DIR");
            path != nullptr && path[0] != '\0')
        {
            return {path};
        }
    }
    return SettingsDir(app.game->config_name);
}

std::unique_ptr<psx::IDiscSource> PrepareSessionDisc(Session& app)
{
    const auto settings_dir = SessionSettingsDir(app);
    app.save_dir = psx::ResolveSaveDir(
        settings_dir, app.options.vanilla || !Windowed(app.options) || app.options.offscreen);
    app.data_dir = IsPortableMode() ? settings_dir : app.save_dir;
    auto disc = OpenDisc(app, settings_dir);
    if (!disc)
    {
        ReportDiscFailure(app);
        return nullptr;
    }
#ifdef ENGINE_MOD_MANAGER
    if (!app.options.vanilla)
    {
        frontend::SyncAndroidBundledPacks(ExecutableDir());
    }
    app.mods.SetLocalization(app.localization.Layers());
    app.mods.SetNativeHooks(app.game != nullptr ? app.game->native_hooks : nullptr);
    app.mods.SetHardcore(app.achievements.Hardcore());
    const auto& cache_base = app.data_dir.empty() ? settings_dir : app.data_dir;
    if (!cache_base.empty())
    {
        app.mods.SetNativeCacheDir(cache_base / "cache" / "native-mods");
    }
    if (!app.mods.Open(app.options, ExecutableDir(), settings_dir, app.settings,
                       app.launch_overrides))
    {
        core::Log::Close();
        app.observer.WriteReport(kUsageExitCode, "invalid mod selection");
        return nullptr;
    }
#endif
    MountSessionVfs(app, ExecutableDir(), *app.game, disc);
    return disc;
}

void SaveQuitSuspendState(const Session& app)
{
    if constexpr (engine::kSaveStatesEnabled)
    {
        if (app.machine && !app.start_snapshot)
        {
            TrySaveSuspendState(app, *app.machine);
        }
    }
}

void FinishSession(Session& app)
{
    const bool restart = app.restart_requested;
    const bool update_applied = app.update_ui_status.applied;
    const std::filesystem::path relaunch_exe =
        !app.update_install_dir.empty() && !app.executable.filename().empty()
            ? (app.update_install_dir / app.executable.filename())
            : app.executable;
    ShutdownSession(app, 0, "the game returned");
    if (!restart || !update_applied)
    {
        return;
    }
    std::string error;
    if (!frontend::RelaunchDetached(relaunch_exe, app.launch_args, &error))
    {
        std::fprintf(stderr, "bof3-enhanced: could not relaunch updated game: %s\n", error.c_str());
    }
}

int RunSession(Session& app, std::chrono::steady_clock::time_point started)
{
    const auto disc = PrepareSessionDisc(app);
    if (!disc)
    {
        return kUsageExitCode;
    }
    if (!PrepareFeatures(app, *disc) || !CreateOrResetMachine(app, *disc, frontend::HostVideo()))
    {
        FatalSessionError(app, "The game could not start. Check the preceding log messages for "
                               "details about the session setup.");
        ShutdownSession(app, 1, "machine setup failed");
        return 1;
    }
    ReportMissingBodies(app.machine->Images(), app.options.list_missing);
    if (app.options.load_only || app.options.list_missing)
    {
        app.machine.reset();
        return 0;
    }
    if (!PrepareToRun(app, *disc))
    {
        FatalSessionError(app, SetupFailureMessage(app.CommandName()));
        ShutdownSession(app, 1, "runtime setup failed");
        return 1;
    }
    if (!PrepareInitialSimOptions(app))
    {
        ShutdownSession(app, kUsageExitCode, "invalid initial snapshot or simulation setup");
        return kUsageExitCode;
    }
    RunGameLoop(app, frontend::HostVideo(), started);
    if (app.RequiredSnapshotPending())
    {
        ShutdownSession(app, 1, "game ended before snapshot restore");
        return 1;
    }
    SaveQuitSuspendState(app);
    FinishSession(app);
    return 0;
}

} // namespace

void TrySaveSuspendState(const Session& app, const machine::Machine& machine)
{
    if constexpr (!engine::kSaveStatesEnabled)
    {
        return;
    }
    if (!Windowed(app.options) || !app.settings.suspend_on_quit || app.suspend_restore_failed)
    {
        return;
    }
    const std::filesystem::path path = SuspendStatePath(app.data_dir);
    // A manual load or a late settings change can leave an existing suspend file.
    const auto status = InspectSuspendState(path);
    if (status == SuspendStateStatus::Present)
    {
        core::Log::Warn("state", "preserved existing suspend state \"{}\"", path.string());
        return;
    }
    if (status == SuspendStateStatus::Failed)
    {
        return;
    }
    std::string error;
    if (CaptureAndWriteSnapshot(machine, path, &error))
    {
        core::Log::Info("state", "saved suspend state to \"{}\"", path.string());
    }
    else
    {
        core::Log::Warn("state", "could not save suspend state \"{}\": {}", path.string(), error);
    }
}

bool TryWriteSaveSnapshot(const Session& app, int status)
{
    if (status != 0 || app.options.save_snapshot.empty() || app.machine == nullptr ||
        !app.machine->CanSnapshot())
    {
        return true;
    }
    std::string error;
    if (!CaptureAndWriteSnapshot(*app.machine, app.options.save_snapshot, &error))
    {
        core::Log::Warn("snapshot", "cannot write \"{}\": {}", app.options.save_snapshot.string(),
                        error);
        return false;
    }
    return true;
}

void ShutdownSession(Session& app, int status, const char* why)
{
    TryWriteSaveSnapshot(app, status);
    if constexpr (engine::kSaveStatesEnabled)
    {
        if (status == 0)
        {
            app.crash_backup.EndSession();
        }
    }
    psx::ReportStubs();
    app.observer.WriteReport(status, why);
    app.logo_skip.BindMachine(nullptr);
    app.observer.SetDigestLogger(nullptr);
    app.observer.SetCrashReporter({});
    frontend::SetGpuRebuildCallback(nullptr, nullptr);
    app.features.DisableAll();
    app.overlay.Close();
#ifdef ENGINE_MOD_STORE_HTTP
    app.update_worker.reset();
#endif
    app.machine.reset();
    app.input.Close();
    psx::SetMemCardStore(nullptr);
    app.disk_worker.Shutdown();
    app.live_audio.Close();
    app.audio_out.Close();
    app.spu_log.Close();
    frontend::ShutdownPlatform();
    core::Log::Close();
    std::fflush(nullptr);
}

namespace
{
int RunTextExport(const Options& options, const machine::Game& game, TextExporter export_text)
{
    if (options.disc.empty())
    {
        std::fputs("--export-text requires --disc PATH\n", stderr);
        return kUsageExitCode;
    }
    const auto disc = psx::LocateDisc(options.disc, {}, game.boot_exe, game.catalog);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fputs("Could not verify the selected disc\n", stderr);
        return kUsageExitCode;
    }
    std::string report;
    const bool success = export_text(*disc, game.catalog, options.export_text, report);
    std::fprintf(success ? stdout : stderr, "%s\n", report.c_str());
    return success ? 0 : 1;
}

int PrintVersion(const std::string& command)
{
    const std::string text = VersionText(command);
    std::fputs(text.c_str(), stdout);
    return 0;
}

int PrintBuildInfo(const std::string& command)
{
    const std::string text = BuildInfoText(command);
    std::fputs(text.c_str(), stdout);
    return 0;
}

#ifdef ENGINE_MOD_STORE_HTTP
const char* UpdateStatusText(const UpdateCheck& check)
{
    if (check.update_available)
    {
        return "update available";
    }
    if (CompareVersions(check.latest_version, check.current_version) < 0)
    {
        return "ahead of latest release";
    }
    return "up to date";
}

int RunUpdateCli(const Options& options, std::string_view command)
{
    const UpdateCheck check = CheckForUpdate();
    if (!check.ok)
    {
        std::fprintf(stderr, "%.*s: update check failed: %s\n", static_cast<int>(command.size()),
                     command.data(), check.error.c_str());
        return 1;
    }
    if (!options.download_update)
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
    const std::filesystem::path dir =
        options.out_dir.empty() ? std::filesystem::current_path() : options.out_dir;
    const UpdateDownload download = DownloadUpdate(check, dir, true);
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
#endif

std::optional<int> RunInformationalCli(Session& app, const std::string& command,
                                       const machine::Game& game, TextExporter export_text)
{
    if (app.options.version)
    {
        return PrintVersion(command);
    }
    if (app.options.build_info)
    {
        return PrintBuildInfo(command);
    }
#ifdef ENGINE_MOD_STORE_HTTP
    if (app.options.check_update || app.options.download_update)
    {
        return RunUpdateCli(app.options, command);
    }
#endif
    if (app.options.help || app.options.help_all)
    {
        std::fputs(HelpText(app.options.help_all, game, command).c_str(), stdout);
        return 0;
    }
    if (!app.options.export_text.empty())
    {
        return RunTextExport(app.options, game, export_text);
    }
    if (!app.options.save_cmd.empty())
    {
        return RunSaveCli(app.options, game.save_codec, command);
    }
    if (!app.options.decode_crash.empty())
    {
        return RunDecodeCrashCli(app.options.decode_crash, command);
    }
    if (app.options.doctor)
    {
        return RunDoctor(app.options, game);
    }
    return std::nullopt;
}
}

int GameMain(int argc, char** argv, const machine::Game& game, TextExporter export_text)
{
    const auto started = std::chrono::steady_clock::now();
    auto app = std::make_unique<Session>();
    app->game = &game;
    app->executable = (argc > 0 && argv != nullptr && argv[0] != nullptr)
                          ? std::filesystem::path(argv[0])
                          : std::filesystem::path(kEnhancedCommand);
    const std::string command = app->CommandName();
    app->options = ParseOptions(argc, argv);
    if (!app->options.parse_error.empty())
    {
        const std::string msg = std::format("{}: {}\n", command, app->options.parse_error);
        std::fputs(msg.c_str(), stderr);
        return kUsageExitCode;
    }
    if (const auto early = RunInformationalCli(*app, command, game, export_text))
    {
        return *early;
    }
    app->launch_args.reserve(argc > 0 && argv != nullptr ? static_cast<std::size_t>(argc) : 0U);
    for (int i = 0; i < argc && argv != nullptr && argv[i] != nullptr; ++i)
    {
        app->launch_args.emplace_back(argv[i]);
    }
    app->soak_state = static_cast<std::uint32_t>(app->options.soak_seed);
    if (!LoadInputScript(*app))
    {
        return kUsageExitCode;
    }
    frontend::InstallHostLog();
    app->observer.Start(app->options, game.overlays, &app->audio_out, nullptr);
    app->observer.SetCrashReporter([ptr = app.get()]() -> CCrashReporter*
                                   { return ptr->flight.Reporter(); });
    return RunSession(*app, started);
}

} // namespace engine
