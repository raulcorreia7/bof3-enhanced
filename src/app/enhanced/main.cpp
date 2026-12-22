#include "app/enhanced/game_main.h"
#include "console/spu/audio.h"
#include "console/spu/snd_snapshot.h"

#include "base/build_info.h"
#include "base/os.h"
#include "platform/video/video.h"
#include "runtime/game_module.h"

#ifdef ENHANCED_SHARED_GAME_MODULE
  #include "platform/window/shared_library.h"
  #include "runtime/game_module_loader.h"
  #include "runtime/machine.h"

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
        std::fprintf(stderr, "bof3-enhanced: %s\n", cli_error.c_str());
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
        std::fprintf(stderr, "bof3-enhanced: %s\n", error.c_str());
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

#ifdef ENHANCED_ANDROID_APP
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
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
    bof3::SetFieldCameraHost(MakeFieldCameraHost());
    const runtime::Game game = bof3::EnhancedGame();
    return runtime::GameMain(argc, argv, game, &bof3::ExportText);
#endif
}
