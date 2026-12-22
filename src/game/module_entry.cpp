#include "game/hooks.h"
#include "game/text/text_export.h"
#include "game/title/enhanced.h"

#include "base/os.h"
#include "build_commit.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
#endif

namespace
{
void OnModuleShutdown() {}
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
    game::SetFieldCameraHost(host->field_camera);
    *out = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion,
        .edition = machine::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = "bof3-enhanced-game",
        .module_version = ENHANCED_VERSION,
        .game = game::EnhancedGame(),
        .export_text = &game::ExportText,
        .module_git_commit = ENHANCED_GIT_COMMIT,
        .module_git_commit_full = ENHANCED_GIT_COMMIT_FULL,
        .decomp_git_commit = DECOMP_GIT_COMMIT,
        .decomp_git_commit_full = DECOMP_GIT_COMMIT_FULL,
        .on_shutdown = &OnModuleShutdown,
    };
    return true;
}
