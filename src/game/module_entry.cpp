#include "game/hooks.h"
#include "game/text/text_export.h"
#include "game/title/enhanced.h"

#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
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
    };
    return true;
}
