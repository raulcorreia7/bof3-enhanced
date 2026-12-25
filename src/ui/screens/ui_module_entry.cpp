#include "base/os/os.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"
#include "ui/screens/ui_module_abi.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
#endif

namespace ui
{
namespace
{

IOverlayRuntime* CreateOverlayInstance()
{
    return new OverlayController();
}

void DestroyOverlayInstance(IOverlayRuntime* instance)
{
    delete instance;
}

void OnUIModuleShutdown() {}

const UIModuleDescriptor kUIDescriptor{
    .magic = kUIModuleMagic,
    .abi_version = kUIModuleABIVersion,
    .struct_size = sizeof(UIModuleDescriptor),
    .module_id = "ui-overlay",
    .module_version = ENHANCED_VERSION,
    .create_overlay = &CreateOverlayInstance,
    .destroy_overlay = &DestroyOverlayInstance,
    .apply_runtime_settings = &ApplyRuntimeSettings,
    .sync_restored_rng = &SyncRestoredRng,
    .wrong_disc_sentence = &WrongDiscSentence,
    .ask_for_disc = &AskForDisc,
    .show_fatal = &ShowFatal,
    .run_boot_fatal = &RunBootFatal,
    .on_shutdown = &OnUIModuleShutdown,
};

} // namespace

const UIModuleDescriptor& StaticUIModuleDescriptor() noexcept
{
    return kUIDescriptor;
}

} // namespace ui

extern "C" CORE_EXPORT bool EngineUIModuleInit(const ui::UIModuleHost* host,
                                               ui::UIModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != ui::kUIModuleMagic || host->abi_version != ui::kUIModuleABIVersion ||
        host->struct_size != sizeof(ui::UIModuleHost))
    {
        return false;
    }
    *out = ui::kUIDescriptor;
    return true;
}
