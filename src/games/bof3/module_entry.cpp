#include "build_commit.h"
#include "engine/platform/os/os.h"
#include "games/bof3/hooks.h"
#include "games/bof3/text/text_export.h"
#include "games/bof3/title/enhanced.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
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
        host->edition != runtime::GameModuleEdition::kEnhanced ||
        host->struct_size != sizeof(runtime::GameModuleHost) ||
        host->game_struct_size != sizeof(runtime::Game))
    {
        return false;
    }
    bof3::HookSystem::SetFieldCameraHost(host->field_camera);
    *out = runtime::GameModuleDescriptor{
        .magic = runtime::kGameModuleMagic,
        .abi_version = runtime::kGameModuleABIVersion,
        .edition = runtime::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
        .module_id = "bof3-enhanced-game",
        .module_version = ENHANCED_VERSION,
        .game = bof3::EnhancedGame(),
        .export_text = &bof3::ExportText,
        .module_git_commit = ENHANCED_GIT_COMMIT,
        .module_git_commit_full = ENHANCED_GIT_COMMIT_FULL,
        .decomp_git_commit = DECOMP_GIT_COMMIT,
        .decomp_git_commit_full = DECOMP_GIT_COMMIT_FULL,
        .on_shutdown = &OnModuleShutdown,
    };
    return true;
}
