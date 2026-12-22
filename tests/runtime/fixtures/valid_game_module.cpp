#include "console/cdrom/disc.h"

#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

namespace
{
bool StubBoot([[maybe_unused]] psx::IDiscSource& disc,
              [[maybe_unused]] machine::OverlayRegistry& overlays)
{
    return true;
}

void StubMain() {}

void StubShutdown() {}
}

extern "C" CORE_EXPORT bool EngineGameModuleInit(const machine::GameModuleHost* host,
                                                 machine::GameModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != machine::kGameModuleMagic ||
        host->abi_version != machine::kGameModuleAbiVersion ||
        host->edition != machine::GameModuleEdition::kEnhanced ||
        host->struct_size != sizeof(machine::GameModuleHost) ||
        host->game_struct_size != sizeof(machine::Game))
    {
        return false;
    }
    if (host->field_camera.reset_field_motion != nullptr)
    {
        host->field_camera.reset_field_motion();
    }
    *out = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion,
        .edition = machine::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = "bof3-fixture-game",
        .module_version = "1.0.0",
        .game =
            machine::Game{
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
