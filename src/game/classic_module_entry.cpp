#include "game/descriptor.h"

#include "base/os.h"
#include "build_commit.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#ifndef BOF3_CLASSIC_VERSION
  #define BOF3_CLASSIC_VERSION "0.0.0"
#endif

namespace
{
void OnModuleShutdown() {}
}

extern "C" CORE_EXPORT bool EngineGameModuleInit(const runtime::GameModuleHost* host,
                                                 runtime::GameModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != runtime::kGameModuleMagic ||
        host->abi_version != runtime::kGameModuleABIVersion ||
        host->edition != runtime::GameModuleEdition::kClassic ||
        host->struct_size != sizeof(runtime::GameModuleHost) ||
        host->game_struct_size != sizeof(runtime::Game))
    {
        return false;
    }
    *out = runtime::GameModuleDescriptor{
        .magic = runtime::kGameModuleMagic,
        .abi_version = runtime::kGameModuleABIVersion,
        .edition = runtime::GameModuleEdition::kClassic,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
        .module_id = "bof3-classic-game",
        .module_version = BOF3_CLASSIC_VERSION,
        .game = bof3::GameDescriptor(),
        .module_git_commit = ENHANCED_GIT_COMMIT,
        .module_git_commit_full = ENHANCED_GIT_COMMIT_FULL,
        .decomp_git_commit = DECOMP_GIT_COMMIT,
        .decomp_git_commit_full = DECOMP_GIT_COMMIT_FULL,
        .on_shutdown = &OnModuleShutdown,
    };
    return true;
}
