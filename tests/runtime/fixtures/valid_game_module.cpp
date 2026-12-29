#include "compat/psx/cdrom/disc.h"
#include "engine/platform/os/os.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"

namespace
{
bool StubBoot([[maybe_unused]] psx::IDiscSource& disc,
              [[maybe_unused]] runtime::OverlayRegistry& overlays)
{
    return true;
}

void StubMain() {}

void StubShutdown() {}
}

extern "C" CORE_EXPORT bool EngineGameModuleInit(const runtime::GameModuleHost* host,
                                                 runtime::GameModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (!runtime::IsGameModuleHostCompatible(*host, runtime::GameModuleEdition::kEnhanced,
                                             runtime::kGameModuleMinABIVersion,
                                             runtime::kGameModuleABIVersion))
    {
        return false;
    }
    if (host->field_camera.reset_field_motion != nullptr)
    {
        host->field_camera.reset_field_motion();
    }
    *out = runtime::GameModuleDescriptor{
        .magic = runtime::kGameModuleMagic,
        .abi_version = runtime::kGameModuleABIVersion,
        .min_engine_abi = runtime::kGameModuleMinABIVersion,
        .max_engine_abi = runtime::kGameModuleABIVersion,
        .edition = runtime::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
        .module_id = "bof3-fixture-game",
        .module_version = "1.0.0",
        .game =
            runtime::Game{
                .title = "Fixture Game",
                .short_name = "FIXTURE",
                .serial = "TEST-00001",
                .region = "USA",
                .boot_exe = "TEST.EXE",
                .config_name = "fixture",
                .on_boot = &StubBoot,
                .main = &StubMain,
            },
        .export_text = nullptr,
        .module_git_commit = "testmod",
        .module_git_commit_full = "testmodfull",
        .decomp_git_commit = "testdec",
        .decomp_git_commit_full = "testdecfull",
        .on_shutdown = &StubShutdown,
    };
    return true;
}
