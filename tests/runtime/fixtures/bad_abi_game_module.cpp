#include "base/os/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

extern "C" CORE_EXPORT bool EngineGameModuleInit(const runtime::GameModuleHost* host,
                                                 runtime::GameModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    *out = runtime::GameModuleDescriptor{
        .magic = runtime::kGameModuleMagic,
        .abi_version = runtime::kGameModuleABIVersion + 99U,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
    };
    return true;
}
