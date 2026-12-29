#include "engine/platform/os/os.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"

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
        .min_engine_abi = runtime::kGameModuleABIVersion + 99U,
        .max_engine_abi = runtime::kGameModuleABIVersion + 99U,
        .edition = runtime::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
    };
    return true;
}
