#include "hosts/enhanced/game_main.h"

#include "compat/psx/cdrom/disc.h"
#include "compat/psx/kernel/psyq_ext.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/state/snapshot.h"
#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/core/log/log.h"
#include "engine/core/log/trace.h"
#include "engine/diagnostics/crash.h"
#include "engine/io/worker.h"
#include "engine/platform/os/os.h"
#include "engine/saves/save_cli.h"
#include "engine/saves/saves.h"
#include "engine/settings/cli_options.h"
#include "engine/settings/paths.h"
#include "hosts/enhanced/doctor.h"
#include "hosts/enhanced/session_mods.h"
#ifdef ENHANCED_PK4
  #include "engine/modding/mod_manager.h"
#endif
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/upscaler_module_abi.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/platform/window/shared_library.h"
#include "engine/platform/window/update_process.h"
#include "engine/runtime/dynamic_module.h"
#include "engine/runtime/game_module_loader.h"
#include "engine/runtime/machine.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/ui_module_abi.h"
#include "sdk/runtime/game.h"
#include "session.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr int kUsageExitCode = 2;

bool CaptureAndWriteSnapshot(const runtime::Machine& machine, const std::filesystem::path& path,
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
    const std::filesystem::path bt_path =
        core::fs::IsDirectory(path) ? (path / "backtrace.txt") : path;
    if (const auto bytes = core::fs::ReadFileBytes(bt_path, &status))
    {
        std::fwrite(bytes->data(), 1U, bytes->size(), stdout);
    }
    return 0;
}

int RunReplayCrashCli(const std::filesystem::path& path, const std::string& command)
{
    std::string summary;
    std::string status;
    if (!VerifyCrashBundleForReplay(path, &summary, &status))
    {
        std::fprintf(stderr, "%s: cannot verify crash bundle \"%s\": %s\n", command.c_str(),
                     path.string().c_str(), status.c_str());
        return 1;
    }
    std::fprintf(stdout, "%s\n", summary.c_str());
    return 0;
}

void ReportDiscFailure(Session& app)
{
    core::Log::Close();
    app.observer.WriteReport(kUsageExitCode, "disc unavailable");
}

std::filesystem::path SessionSettingsDir(const Session& app)
{
    if (!app.options.replay_config_dir.empty())
    {
        return app.options.replay_config_dir;
    }
    if (app.options.headless)
    {
        if (const char* path = core::os::GetEnv("BOF3_REPLAY_CONFIG_DIR");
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
        settings_dir, app.options.vanilla || !Windowed(app.options) || app.options.offscreen,
        app.options.save_dir);
    app.data_dir = IsPortableMode() ? settings_dir : app.save_dir;
    auto disc = OpenDisc(app, settings_dir);
    if (!disc)
    {
        ReportDiscFailure(app);
        return nullptr;
    }
    if (!OpenSessionMods(app, ExecutableDir(), settings_dir))
    {
        core::Log::Close();
        app.observer.WriteReport(kUsageExitCode, "invalid mod selection");
        return nullptr;
    }
    MountSessionVFS(app, ExecutableDir(), disc);
    return disc;
}

void SaveQuitSuspendState(const Session& app)
{
    if constexpr (core::kSaveStatesEnabled)
    {
        if (app.machine && !app.start_snapshot)
        {
            TrySaveSuspendState(app, *app.machine);
        }
    }
}

void FinishSession(Session& app)
{
    ShutdownSession(app, 0, "the game returned");
}

int RunSession(Session& app, std::chrono::steady_clock::time_point started)
{
    const auto disc = PrepareSessionDisc(app);
    if (!disc)
    {
        return kUsageExitCode;
    }
    if (!PrepareFeatures(app, *disc) ||
        !CreateOrResetMachine(app, *disc, platform::gfx::HostVideo()))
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
    if (app.update_relaunch_pending)
    {
        ShutdownSession(app, 0, "relaunching after pending update");
        return 0;
    }
    if (!PrepareInitialSimOptions(app))
    {
        ShutdownSession(app, kUsageExitCode, "invalid initial snapshot or simulation setup");
        return kUsageExitCode;
    }
    RunGameLoop(app, platform::gfx::HostVideo(), started);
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

void TrySaveSuspendState(const Session& app, const runtime::Machine& machine)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        return;
    }
    if (!Windowed(app.options) || !app.settings.suspend_on_quit || app.boot.SuspendRestoreFailed())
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
    if (status == 0)
    {
        app.boot.ClearBootLock();
    }
    if constexpr (core::kSaveStatesEnabled)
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
    platform::gfx::SetGPURebuildCallback(nullptr, nullptr);
    app.features.DisableAll();
    app.overlay.Close();
    app.machine.reset();
    app.input->Close();
    psx::SetMemCardStore(nullptr);
    app.disk_worker.Shutdown();
    core::jobs::DrainSharedTaskPool();
    app.Audio().Close();
    app.audio_out.Close();
    app.spu_log.Close();
    platform::ShutdownPlatform();
    core::Log::Close();
    std::fflush(nullptr);
}

namespace
{
int RunTextExport(const Options& options, const runtime::Game& game, TextExporter export_text)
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
    const std::string output_dir_utf8 = core::fs::PathUTF8(options.export_text);
    const bool success =
        export_text != nullptr && export_text(disc.get(), &game.catalog, output_dir_utf8.c_str(),
                                              runtime::MakeStringSink(report));
    if (export_text == nullptr && report.empty())
    {
        report = "Game module does not provide a text exporter";
    }
    std::fprintf(success ? stdout : stderr, "%s\n", report.c_str());
    return success ? 0 : 1;
}

int PrintVersion(const std::string& command)
{
    const std::string text = core::VersionText(command);
    std::fputs(text.c_str(), stdout);
    return 0;
}

int PrintBuildInfo(const std::string& command)
{
    const std::string text = core::BuildInfoText(command);
    std::fputs(text.c_str(), stdout);
    return 0;
}

std::optional<int> RunInformationalCli(Session& app, const std::string& command,
                                       const runtime::Game& game, TextExporter export_text)
{
    if (app.options.version)
    {
        return PrintVersion(command);
    }
    if (app.options.build_info)
    {
        return PrintBuildInfo(command);
    }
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
    if (!app.options.replay_crash.empty())
    {
        return RunReplayCrashCli(app.options.replay_crash, command);
    }
    if (app.options.doctor)
    {
        return RunDoctor(app.options, game);
    }
    return std::nullopt;
}

#ifdef BOF3_DYNAMIC_UI_MODULE
std::filesystem::path ResolveModuleDir(const std::filesystem::path& fallback_exe)
{
    const std::filesystem::path main_exe = core::os::MainExecutablePath();
    std::error_code exe_ec;
    const std::filesystem::path resolved_exe =
        !main_exe.empty() ? std::filesystem::canonical(main_exe, exe_ec) : std::filesystem::path{};
    const std::filesystem::path exe_base =
        (!exe_ec && !resolved_exe.empty()) ? resolved_exe : fallback_exe;
    return exe_base.parent_path();
}

std::expected<void, ModuleError> ValidateUIModuleDescriptor(const std::filesystem::path& path,
                                                            const ui::UIModuleHost&,
                                                            const ui::UIModuleDescriptor& desc)
{
    if (desc.magic != ui::kUIModuleMagic)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::MagicMismatch,
            .message = "ui module magic mismatch: " + path.string(),
        });
    }
    if (desc.abi_version != ui::kUIModuleABIVersion)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::ABIVersionMismatch,
            .message = "ui module ABI mismatch: " + path.string(),
        });
    }
    if (desc.struct_size != sizeof(ui::UIModuleDescriptor) || desc.create_overlay == nullptr ||
        desc.destroy_overlay == nullptr)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::InvalidDescriptor,
            .message = "ui module descriptor incomplete: " + path.string(),
        });
    }
    return {};
}

std::expected<void, ModuleError>
ValidateUpscalerModuleDescriptor(const std::filesystem::path& path,
                                 const platform::gfx::UpscalerModuleHost&,
                                 const platform::gfx::UpscalerModuleDescriptor& desc)
{
    if (desc.magic != platform::gfx::kUpscalerModuleMagic ||
        desc.abi_version != platform::gfx::kUpscalerModuleABIVersion ||
        desc.struct_size != sizeof(platform::gfx::UpscalerModuleDescriptor) ||
        desc.register_upscalers == nullptr)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::InvalidDescriptor,
            .message = "upscaler module descriptor invalid: " + path.string(),
        });
    }
    return {};
}
#endif

bool InitEngineModules(const std::filesystem::path& executable,
                       std::unique_ptr<UIModuleSlot>& owned_ui_slot,
                       std::unique_ptr<UpscalerModuleSlot>& owned_upscaler_slot)
{
#ifdef BOF3_DYNAMIC_UI_MODULE
    const std::filesystem::path exe_dir = ResolveModuleDir(executable);
    const SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    std::string load_err;
    owned_ui_slot = UIModuleSlot::Create(
        exe_dir / core::os::SharedLibraryFilename(ui::kDefaultUIModuleStem), "ui-reload",
        ui::kUIModuleEntrySymbol, ui::UIModuleHost{}, ops, ValidateUIModuleDescriptor, load_err);
    if (!owned_ui_slot)
    {
        std::fprintf(stderr, "bof3-enhanced: %s\n", load_err.c_str());
        return false;
    }
    const platform::gfx::UpscalerModuleHost up_host{
        .register_impl = &platform::gfx::RegisterTextureUpscalerImpl,
    };
    owned_upscaler_slot = UpscalerModuleSlot::Create(
        exe_dir / core::os::SharedLibraryFilename(platform::gfx::kDefaultUpscalerModuleStem),
        "upscaler-reload", platform::gfx::kUpscalerModuleEntrySymbol, up_host, ops,
        ValidateUpscalerModuleDescriptor, load_err);
    if (!owned_upscaler_slot)
    {
        std::fprintf(stderr, "bof3-enhanced: %s\n", load_err.c_str());
        return false;
    }
    owned_upscaler_slot->Active().register_upscalers(&up_host);
#else
    (void)executable;
    owned_ui_slot = UIModuleSlot::CreateStatic(ui::StaticUIModuleDescriptor());
    owned_upscaler_slot =
        UpscalerModuleSlot::CreateStatic(platform::gfx::StaticUpscalerModuleDescriptor());
#endif
    return true;
}

std::vector<std::string> CollectLaunchArgs(int argc, char** argv)
{
    std::vector<std::string> args;
    if (argc <= 0 || argv == nullptr)
    {
        return args;
    }
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc && argv[i] != nullptr; ++i)
    {
        args.emplace_back(argv[i]);
    }
    return args;
}

std::filesystem::path ResolveLaunchExecutable(int argc, char** argv)
{
    if (argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        return std::filesystem::path(argv[0]);
    }
    return std::filesystem::path(core::kEnhancedCommand);
}

bool AttachSessionModules(Session& app, std::unique_ptr<UIModuleSlot>& owned_ui_slot,
                          std::unique_ptr<UpscalerModuleSlot>& owned_upscaler_slot)
{
    if (!InitEngineModules(app.executable, owned_ui_slot, owned_upscaler_slot))
    {
        return false;
    }
    app.ui_module_slot = owned_ui_slot.get();
    app.upscaler_module_slot = owned_upscaler_slot.get();
    (void)app.overlay.Bind(&app.ui_module_slot->Active());
    return true;
}

std::optional<int> PrepareLaunchOptions(Session& app, int argc, char** argv,
                                        const runtime::Game& game, TextExporter export_text)
{
    const std::string command = app.CommandName();
#ifdef ENHANCED_PK4
    modding::RegisterPackLoader();
#endif
    app.options = ParseOptions(argc, argv);
    if (!app.options.parse_error.empty())
    {
        const std::string msg = std::format("{}: {}\n", command, app.options.parse_error);
        std::fputs(msg.c_str(), stderr);
        return kUsageExitCode;
    }
    return RunInformationalCli(app, command, game, export_text);
}

void ApplyLaunchEnvironment(Session& app, int argc, char** argv)
{
    if (!app.options.update_dir.empty())
    {
        platform::SetUpdateDirOverride(app.options.update_dir);
    }
    if (!app.options.trace_file.empty())
    {
        (void)core::Trace::Get().Open(app.options.trace_file);
    }
    if (app.options.gpu_debug)
    {
        platform::gfx::SetGpuDebugEnabled(true);
    }
    app.launch_args = CollectLaunchArgs(argc, argv);
    app.soak_state = static_cast<std::uint32_t>(app.options.soak_seed);
}

int RunGameMainImpl(int argc, char** argv, const runtime::Game& game, TextExporter export_text,
                    runtime::GameModuleSlot* slot)
{
    const auto started = std::chrono::steady_clock::now();
    // Module slots must outlive Session so OverlayHost::Destroy() runs before unloading
    // UI/upscaler.
    std::unique_ptr<UIModuleSlot> owned_ui_slot;
    std::unique_ptr<UpscalerModuleSlot> owned_upscaler_slot;
    auto app = std::make_unique<Session>();
    app->game = &game;
    app->game_module_slot = slot;
    app->executable = ResolveLaunchExecutable(argc, argv);
    if (!AttachSessionModules(*app, owned_ui_slot, owned_upscaler_slot))
    {
        return kUsageExitCode;
    }
    if (const auto early = PrepareLaunchOptions(*app, argc, argv, game, export_text))
    {
        return *early;
    }
    ApplyLaunchEnvironment(*app, argc, argv);
    if (!LoadInputScript(*app))
    {
        return kUsageExitCode;
    }
    platform::InstallHostLog();
    app->observer.Start(app->options, game.overlays, &app->audio_out, nullptr);
    app->observer.SetCrashReporter([ptr = app.get()]() -> CrashReporter*
                                   { return ptr->flight.Reporter(); });
    return RunSession(*app, started);
}
}

int GameMain(int argc, char** argv, const runtime::Game& game, TextExporter export_text)
{
    return RunGameMainImpl(argc, argv, game, export_text, nullptr);
}

int GameMain(int argc, char** argv, runtime::GameModuleSlot& module_slot)
{
    return RunGameMainImpl(argc, argv, module_slot.GameDescriptor(), module_slot.TextExporter(),
                           &module_slot);
}

} // namespace runtime
