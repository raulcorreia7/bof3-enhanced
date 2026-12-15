#include "app/enhanced/game_main.h"
#include "console/spu/audio.h"
#include "console/spu/snd_snapshot.h"

#include "platform/video/video.h"
#include "runtime/game_module.h"

#ifdef BOF3_SHARED_GAME_MODULE
#include "base/os.h"
#include "platform/window/shared_library.h"
#include "runtime/game_module_loader.h"
#include "runtime/machine.h"

#include <cstdio>
#include <filesystem>
#include <string>
#else
#include "game/hooks.h"
#include "game/text/text_export.h"
#include "game/title/enhanced.h"
#endif

namespace
{
machine::FieldCameraHost MakeFieldCameraHost() noexcept
{
    return {
        .reset_field_motion = &frontend::ResetFieldMotion,
        .mark_widescreen_world = &frontend::MarkWidescreenWorld,
        .motion_interpolation_enabled = &frontend::MotionInterpolationEnabled,
        .queue_field_motion = &frontend::QueueFieldMotion,
    };
}
}

#ifdef BOF3_ANDROID_APP
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
    Psx_SndRegisterEventCallbacks();
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndValidateSnapshot, &Psx_SndRestoreSnapshot);
#ifdef BOF3_SHARED_GAME_MODULE
    std::filesystem::path executable = core::MainExecutablePath();
    if (executable.empty() && argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        executable = std::filesystem::path(argv[0]);
    }
    const std::filesystem::path module_path = machine::LoadedGameModule::ResolvePath(executable);
    const machine::GameModuleHost host{
        .edition = machine::GameModuleEdition::kEnhanced,
        .field_camera = MakeFieldCameraHost(),
    };
    const machine::SharedLibraryOps ops{
        .open = &frontend::OpenSharedLibrary,
        .find_function = &frontend::FindSharedLibraryFunction,
        .close = &frontend::CloseSharedLibrary,
    };
    std::string error;
    const auto module = machine::LoadedGameModule::Load(module_path, host, ops, error);
    if (!module)
    {
        std::fprintf(stderr, "bof3-enhanced: %s\n", error.c_str());
        return 2;
    }
    machine::Machine::SetResidentImagePath(module->Path());
    return engine::GameMain(argc, argv, module->GameDescriptor(), module->TextExporter());
#else
    game::SetFieldCameraHost(MakeFieldCameraHost());
    const machine::Game game = game::EnhancedGame();
    return engine::GameMain(argc, argv, game, &game::ExportText);
#endif
}
