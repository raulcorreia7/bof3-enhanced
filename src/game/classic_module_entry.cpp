#include "game/descriptor.h"

#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#ifndef BOF3_VERSION
#define BOF3_VERSION "0.0.0"
#endif

extern "C" CORE_EXPORT bool EngineGameModuleInit(const machine::GameModuleHost* host,
                                                 machine::GameModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != machine::kGameModuleMagic ||
        host->abi_version != machine::kGameModuleAbiVersion ||
        host->edition != machine::GameModuleEdition::kClassic ||
        host->struct_size != sizeof(machine::GameModuleHost) ||
        host->game_struct_size != sizeof(machine::Game))
    {
        return false;
    }
    *out = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion,
        .edition = machine::GameModuleEdition::kClassic,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = "bof3-classic-game",
        .module_version = BOF3_VERSION,
        .game = game::GameDescriptor(),
        .export_text = nullptr,
    };
    return true;
}
