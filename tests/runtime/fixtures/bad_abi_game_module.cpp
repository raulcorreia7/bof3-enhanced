#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

extern "C" CORE_EXPORT bool EngineGameModuleInit(const machine::GameModuleHost* host,
                                                 machine::GameModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    *out = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion + 99U,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
    };
    return true;
}
