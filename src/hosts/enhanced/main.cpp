#include "compat/psx/spu/audio.h"
#include "compat/psx/spu/snd_snapshot.h"
#include "engine/core/build_info.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "hosts/enhanced/game_main.h"
#include "sdk/runtime/game_module.h"
#ifdef BOF3_HAS_UPDATER
  #include "engine/platform/window/host.h"
  #include "engine/platform/window/update_process.h"
  #include "engine/updater/cli.h"
  #include "engine/updater/update.h"

  #include <optional>
  #include <vector>
  #ifndef ENHANCED_SHARED_GAME_MODULE
    #include <cstdio>
    #include <filesystem>
    #include <string>
    #include <string_view>
  #endif
#endif

#ifdef ENHANCED_SHARED_GAME_MODULE
  #include "engine/platform/window/shared_library.h"
  #include "engine/runtime/game_module_loader.h"
  #include "engine/runtime/machine.h"

  #include <cstdio>
  #include <filesystem>
  #include <string>
  #include <string_view>
#else
  #include "games/bof3/hooks.h"
  #include "games/bof3/text/text_export.h"
  #include "games/bof3/title/enhanced.h"
#endif

namespace
{
runtime::FieldCameraHost MakeFieldCameraHost() noexcept
{
    return {
        .reset_field_motion = &platform::gfx::ResetFieldMotion,
        .mark_widescreen_world = &platform::gfx::MarkWidescreenWorld,
        .motion_interpolation_enabled = &platform::gfx::MotionInterpolationEnabled,
        .queue_field_motion = &platform::gfx::QueueFieldMotion,
    };
}

#ifdef ENHANCED_SHARED_GAME_MODULE
bool ConsumeGameModuleValue(std::string_view value, std::filesystem::path& out_path,
                            std::string& error_out)
{
    if (value.empty())
    {
        error_out = "--game-module requires a non-empty path";
        return false;
    }
    out_path = std::filesystem::path(value);
    return true;
}

bool ProcessGameModuleToken(int& idx, int argc, char** argv, std::filesystem::path& out_path,
                            std::string& error_out)
{
    constexpr std::string_view kFlag = "--game-module";
    constexpr std::string_view kPrefix = "--game-module=";
    const std::string_view arg = argv[idx] != nullptr ? std::string_view(argv[idx]) : "";
    if (arg == kFlag)
    {
        const std::string_view next =
            (idx + 1 < argc && argv[idx + 1] != nullptr) ? std::string_view(argv[++idx]) : "";
        return ConsumeGameModuleValue(next, out_path, error_out);
    }
    if (arg.starts_with(kPrefix))
    {
        return ConsumeGameModuleValue(arg.substr(kPrefix.size()), out_path, error_out);
    }
    return true;
}

bool ExtractGameModuleArg(int argc, char** argv, std::filesystem::path& out_path,
                          std::string& error_out)
{
    if (argv == nullptr)
    {
        return true;
    }
    for (int i = 1; i < argc; ++i)
    {
        if (!ProcessGameModuleToken(i, argc, argv, out_path, error_out))
        {
            return false;
        }
    }
    return true;
}

void ReportSharedModuleStartupError(const std::string& message)
{
    std::fprintf(stderr, "bof3-enhanced: %s\n", message.c_str());
    platform::ReportStartupError("BoF3 Enhanced", message);
}

int RunSharedGameModule(int argc, char** argv)
{
    std::filesystem::path executable = core::os::MainExecutablePath();
    if (executable.empty() && argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        executable = std::filesystem::path(argv[0]);
    }
    std::filesystem::path cli_game_module;
    std::string cli_error;
    if (!ExtractGameModuleArg(argc, argv, cli_game_module, cli_error))
    {
        ReportSharedModuleStartupError(cli_error);
        return 2;
    }
    const std::filesystem::path module_path =
        runtime::LoadedGameModule::ResolvePath(executable, cli_game_module);
    const runtime::GameModuleHost host{
        .edition = runtime::GameModuleEdition::kEnhanced,
        .field_camera = MakeFieldCameraHost(),
        .aura_host = nullptr,
        .submit_auras = &platform::gfx::SubmitTailoredAuras,
        .aura_controls = &platform::gfx::AuraControls,
    };
    const runtime::SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    const runtime::GameModuleStartupLoadResult startup =
        runtime::CreateGameModuleSlotWithRollback(module_path, host, ops);
    if (!startup.slot || startup.slot->Active() == nullptr)
    {
        ReportSharedModuleStartupError(startup.error);
        return 2;
    }
    if (startup.rolled_back)
    {
        std::fprintf(stderr,
                     "bof3-enhanced: game module failed to load (%s); automatically rolled back "
                     "to last-known-good backup\n",
                     startup.primary_error.c_str());
    }
    const auto& slot = startup.slot;
    const runtime::LoadedGameModule& module = *slot->Active();
    runtime::Machine::SetResidentImagePath(module.Path());
    auto copy_cstr = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    core::SetActiveGameModuleInfo(core::RuntimeModuleInfo{
        .id = copy_cstr(module.ModuleID()),
        .version = copy_cstr(module.ModuleVersion()),
        .git_commit = copy_cstr(module.ModuleGitCommit()),
        .git_commit_full = copy_cstr(module.ModuleGitCommitFull()),
        .decomp_git_commit = copy_cstr(module.DecompGitCommit()),
        .decomp_git_commit_full = copy_cstr(module.DecompGitCommitFull()),
        .abi_version = module.ABIVersion(),
        .edition = std::string(runtime::GameModuleEditionName(module.Edition())),
        .path = slot->SourcePath().string(),
    });
    return runtime::GameMain(argc, argv, *slot);
}
#endif
}

#ifdef BOF3_HAS_UPDATER
std::filesystem::path ResolveExecutableInstallDir(int argc, char** argv)
{
    std::filesystem::path exe = core::os::MainExecutablePath();
    if (exe.empty() && argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        exe = std::filesystem::path(argv[0]);
    }
    return exe.parent_path();
}

int ExecuteUpdateCli(const runtime::UpdateCliFlags& cli, int argc, char** argv)
{
    const std::string channel = cli.channel_override.empty()
                                    ? std::string(runtime::kDefaultUpdateChannel)
                                    : cli.channel_override;
    runtime::UpdateSourceConfig cfg;
    cfg.channel = channel;
    const runtime::UpdateFetchFn fetch = runtime::MakeUpdateFetcher(false);
    const runtime::UpdateCheck check =
        runtime::CheckForUpdateWithSourceAndFetcher(cfg, fetch, core::GetBuildInfo().version);
    if (!check.ok)
    {
        std::fprintf(stderr, "bof3-enhanced: update check failed: %s\n", check.error.c_str());
        return 1;
    }
    if (!cli.update_on_next_launch)
    {
        const char* status = check.update_available ? "update available" : "up to date";
        std::printf("bof3-enhanced %s (latest %s, channel %s): %s\n", check.current_version.c_str(),
                    check.latest_version.c_str(), channel.c_str(), status);
        return 0;
    }
    const std::filesystem::path data_dir = platform::ResolveConfigDir("bof3-enhanced");
    const runtime::StageNextLaunchRequest req{
        .install_dir = ResolveExecutableInstallDir(argc, argv),
        .data_root = data_dir,
        .temp_root = platform::ResolveWritableUpdateTempRoot(data_dir),
        .channel = channel,
        .force_update = cli.force_update,
        .command = "bof3-enhanced",
    };
    const runtime::StageNextLaunchResult staged =
        runtime::StageUpdateForNextLaunch(req, check, fetch);
    if (!staged.message.empty())
    {
        std::fprintf(staged.exit_code == 0 ? stdout : stderr, "%s\n", staged.message.c_str());
    }
    return staged.exit_code;
}

std::optional<int> MaybeRunUpdateCli(int argc, char** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc && argv != nullptr; ++i)
    {
        args.emplace_back(argv[i] != nullptr ? argv[i] : "");
    }
    runtime::UpdateCliFlags cli;
    runtime::ParseUpdateFlags(args, cli);
    if (!cli.error.empty())
    {
        std::fprintf(stderr, "bof3-enhanced: %s\n", cli.error.c_str());
        return 2;
    }
    if (!cli.update_dir_override.empty())
    {
        platform::SetUpdateDirOverride(cli.update_dir_override);
    }
    if (!cli.check_update && !cli.update_on_next_launch)
    {
        return std::nullopt;
    }
    return ExecuteUpdateCli(cli, argc, argv);
}
#endif

#ifdef ENHANCED_ANDROID_APP
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
#ifdef BOF3_HAS_UPDATER
    if (core::os::IsUpdateHelperInvocation(argc, argv))
    {
        return core::os::RunUpdateHelper(argc, argv);
    }
    if (const auto cli_exit = MaybeRunUpdateCli(argc, argv))
    {
        return *cli_exit;
    }
#endif
    Psx_SndRegisterEventCallbacks();
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndValidateSnapshot, &Psx_SndRestoreSnapshot);
#ifdef ENHANCED_SHARED_GAME_MODULE
    return RunSharedGameModule(argc, argv);
#else
    const core::BuildInfo& build = core::GetBuildInfo();
    core::SetActiveGameModuleInfo(core::RuntimeModuleInfo{
        .id = "bof3-enhanced-game",
        .version = build.version,
        .git_commit = build.git_commit,
        .git_commit_full = build.git_commit_full,
        .decomp_git_commit = build.decomp_git_commit,
        .decomp_git_commit_full = build.decomp_git_commit_full,
        .abi_version = runtime::kGameModuleABIVersion,
        .edition = "enhanced",
        .path = "static",
    });
    bof3::HookSystem::SetFieldCameraHost(MakeFieldCameraHost());
    bof3::HookSystem::SetAuraHost(nullptr, &platform::gfx::SubmitTailoredAuras,
                                  &platform::gfx::AuraControls);
    const runtime::Game game = bof3::EnhancedGame();
    return runtime::GameMain(argc, argv, game, &bof3::ExportTextAbi);
#endif
}
