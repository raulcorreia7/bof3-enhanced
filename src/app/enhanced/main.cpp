#include "app/enhanced/game_main.h"
#include "console/spu/audio.h"
#include "console/spu/snd_snapshot.h"

#include "base/build_info.h"
#include "base/os.h"
#include "platform/video/video.h"
#include "runtime/game_module.h"
#ifdef BOF3_HAS_UPDATER
  #include "base/strings.h"
  #include "platform/window/host.h"
  #include "platform/window/update_process.h"
  #include "updater/update.h"

  #include <optional>
  #ifndef ENHANCED_SHARED_GAME_MODULE
    #include <cstdio>
    #include <filesystem>
    #include <string>
    #include <string_view>
  #endif
#endif

#ifdef ENHANCED_SHARED_GAME_MODULE
  #include "platform/window/shared_library.h"
  #include "runtime/game_module_loader.h"
  #include "runtime/machine.h"
  #include <SDL3/SDL_log.h>
  #ifdef ENHANCED_ANDROID_APP
    #include <SDL3/SDL_messagebox.h>
  #endif

  #include <cstdio>
  #include <filesystem>
  #include <string>
  #include <string_view>
#else
  #include "game/hooks.h"
  #include "game/text/text_export.h"
  #include "game/title/enhanced.h"
#endif

namespace
{
runtime::FieldCameraHost MakeFieldCameraHost() noexcept
{
    return {
        .reset_field_motion = &platform::ResetFieldMotion,
        .mark_widescreen_world = &platform::MarkWidescreenWorld,
        .motion_interpolation_enabled = &platform::MotionInterpolationEnabled,
        .queue_field_motion = &platform::QueueFieldMotion,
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
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "bof3-enhanced: %s", message.c_str());
  #ifdef ENHANCED_ANDROID_APP
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "BoF3 Enhanced", message.c_str(), nullptr);
  #endif
}

int RunSharedGameModule(int argc, char** argv)
{
    std::filesystem::path executable = core::MainExecutablePath();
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
    };
    const runtime::SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    std::string error;
    auto slot = runtime::GameModuleSlot::Create(module_path, host, ops, error);
    if (!slot || slot->Active() == nullptr)
    {
        ReportSharedModuleStartupError(error);
        return 2;
    }
    const runtime::LoadedGameModule& module = *slot->Active();
    runtime::Machine::SetResidentImagePath(module.Path());
    auto copy_cstr = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    runtime::SetActiveGameModuleInfo(runtime::RuntimeModuleInfo{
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
struct UpdateCliArgs
{
    bool check_update = false;
    bool stage_next_launch = false;
    bool force_update = false;
    std::string channel = std::string(runtime::kDefaultUpdateChannel);
    std::string error;
};

void ApplyChannelCliValue(std::string_view raw, UpdateCliArgs& out)
{
    const std::string ch = core::LowerAscii(core::TrimAscii(raw));
    if (ch != "stable" && ch != "beta" && ch != "dev")
    {
        out.error = "--update-channel must be one of: stable, beta, dev";
        return;
    }
    out.channel = ch;
}

void ParseUpdateCliToken(int& idx, int argc, char** argv, UpdateCliArgs& out)
{
    constexpr std::string_view kChannelPrefix = "--update-channel=";
    const std::string_view arg = argv[idx] != nullptr ? std::string_view(argv[idx]) : "";
    if (arg == "--check-update")
    {
        out.check_update = true;
    }
    else if (arg == "--update-on-next-launch")
    {
        out.stage_next_launch = true;
    }
    else if (arg == "--force-update")
    {
        out.force_update = true;
    }
    else if (arg.starts_with(kChannelPrefix))
    {
        ApplyChannelCliValue(arg.substr(kChannelPrefix.size()), out);
    }
    else if (arg == "--update-channel" && idx + 1 < argc)
    {
        const char* next = argv[++idx];
        ApplyChannelCliValue(next != nullptr ? std::string_view(next) : "", out);
    }
}

std::filesystem::path ResolveExecutableInstallDir(int argc, char** argv)
{
    std::filesystem::path exe = core::MainExecutablePath();
    if (exe.empty() && argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        exe = std::filesystem::path(argv[0]);
    }
    return exe.parent_path();
}

int WriteStagedManifestOrFail(const UpdateCliArgs& cli, const runtime::UpdateCheck& check,
                              const runtime::UpdateDirectories& layout,
                              const std::filesystem::path& data_dir,
                              const std::string& archive_sha256)
{
    const runtime::PendingUpdateManifest manifest{
        .version = check.latest_version,
        .tag = check.tag,
        .staging_dir = layout.staging_dir,
        .backup_dir = layout.backup_dir,
        .archive_sha256 = archive_sha256,
        .apply_on_next_launch = true,
        .forced = cli.force_update,
        .channel = cli.channel,
    };
    std::string write_err;
    if (!runtime::WritePendingUpdate(data_dir, manifest, write_err))
    {
        core::RemoveDirectoryQuietly(layout.staging_dir);
        std::fprintf(stderr, "bof3-enhanced: %s\n", write_err.c_str());
        return 1;
    }
    std::printf("bof3-enhanced: staged %s for next launch\n", check.latest_version.c_str());
    return 0;
}

int StageUpdateForNextLaunch(const UpdateCliArgs& cli, const runtime::UpdateCheck& check,
                             const runtime::UpdateFetchFn& fetch, int argc, char** argv)
{
    const bool allow_current =
        cli.force_update &&
        runtime::CompareVersions(check.latest_version, check.current_version) == 0;
    if (!check.update_available && !allow_current)
    {
        std::printf("bof3-enhanced: already up to date (%s)\n", check.current_version.c_str());
        return 0;
    }
    const std::filesystem::path install_dir = ResolveExecutableInstallDir(argc, argv);
    const std::filesystem::path data_dir = platform::ResolveConfigDir("bof3-enhanced");
    const std::filesystem::path temp_root = platform::ResolveWritableUpdateTempRoot(data_dir);
    const runtime::UpdateStaged staged =
        runtime::StageUpdate(check, temp_root, fetch, {}, cli.force_update);
    if (!staged.ok)
    {
        std::fprintf(stderr, "bof3-enhanced: %s\n", staged.message.c_str());
        return 1;
    }
    const runtime::UpdateDirectories layout = runtime::ResolveUpdateDirectories(install_dir);
    const runtime::UpdateApplyResult prepared = runtime::PrepareStagedUpdate(
        layout.install_dir, staged.payload_dir, layout.staging_dir, layout.backup_dir);
    if (!staged.work_dir.empty())
    {
        core::RemoveDirectoryQuietly(staged.work_dir);
    }
    if (!prepared.ok)
    {
        std::fprintf(stderr, "bof3-enhanced: %s\n", prepared.message.c_str());
        return 1;
    }
    return WriteStagedManifestOrFail(cli, check, layout, data_dir, staged.archive_sha256);
}

int ExecuteUpdateCli(const UpdateCliArgs& cli, int argc, char** argv)
{
    runtime::UpdateSourceConfig cfg;
    cfg.channel = cli.channel;
    const runtime::UpdateFetchFn fetch = runtime::MakeUpdateFetcher(false);
    const runtime::UpdateCheck check =
        runtime::CheckForUpdateWithSourceAndFetcher(cfg, fetch, runtime::GetBuildInfo().version);
    if (!check.ok)
    {
        std::fprintf(stderr, "bof3-enhanced: update check failed: %s\n", check.error.c_str());
        return 1;
    }
    if (!cli.stage_next_launch)
    {
        const char* status = check.update_available ? "update available" : "up to date";
        std::printf("bof3-enhanced %s (latest %s, channel %s): %s\n", check.current_version.c_str(),
                    check.latest_version.c_str(), cli.channel.c_str(), status);
        return 0;
    }
    return StageUpdateForNextLaunch(cli, check, fetch, argc, argv);
}

std::optional<int> MaybeRunUpdateCli(int argc, char** argv)
{
    UpdateCliArgs cli;
    for (int i = 1; i < argc && argv != nullptr; ++i)
    {
        ParseUpdateCliToken(i, argc, argv, cli);
        if (!cli.error.empty())
        {
            std::fprintf(stderr, "bof3-enhanced: %s\n", cli.error.c_str());
            return 2;
        }
    }
    if (!cli.check_update && !cli.stage_next_launch)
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
    if (core::IsUpdateHelperInvocation(argc, argv))
    {
        return core::RunUpdateHelper(argc, argv);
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
    const runtime::BuildInfo& build = runtime::GetBuildInfo();
    runtime::SetActiveGameModuleInfo(runtime::RuntimeModuleInfo{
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
    const runtime::Game game = bof3::EnhancedGame();
    return runtime::GameMain(argc, argv, game, &bof3::ExportText);
#endif
}
