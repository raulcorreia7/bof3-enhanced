#include "ui/screens/ui_module_abi.h"

#include "base/os.h"
#include "ui/screens/internal.h"
#include "ui/screens/overlay.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
#endif

namespace runtime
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

void OnUiModuleShutdown() {}

const UiModuleDescriptor kUiDescriptor{
    .magic = kUiModuleMagic,
    .abi_version = kUiModuleABIVersion,
    .struct_size = sizeof(UiModuleDescriptor),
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
    .on_shutdown = &OnUiModuleShutdown,
};

} // namespace

const UiModuleDescriptor& StaticUiModuleDescriptor() noexcept
{
    return kUiDescriptor;
}

} // namespace runtime

extern "C" CORE_EXPORT bool EngineUiModuleInit(const runtime::UiModuleHost* host,
                                               runtime::UiModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != runtime::kUiModuleMagic ||
        host->abi_version != runtime::kUiModuleABIVersion ||
        host->struct_size != sizeof(runtime::UiModuleHost))
    {
        return false;
    }
    *out = runtime::kUiDescriptor;
    return true;
}
