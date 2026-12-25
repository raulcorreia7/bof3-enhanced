#include "platform/video/upscaler_module_abi.h"

#include "base/os.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
#endif

namespace platform
{
namespace
{

void RegisterBuiltInUpscalers(const UpscalerModuleHost* host) noexcept
{
    if (host == nullptr || host->register_impl == nullptr)
    {
        return;
    }
    if (const ITextureUpscaler* impl = FindTextureUpscaler(TextureScaleAlgo::Mmpx))
    {
        host->register_impl(TextureScaleAlgo::Mmpx, impl);
    }
}

void UnregisterBuiltInUpscalers(const UpscalerModuleHost* host) noexcept
{
    (void)host;
}

void OnUpscalerModuleShutdown() {}

const UpscalerModuleDescriptor kUpscalerDescriptor{
    .magic = kUpscalerModuleMagic,
    .abi_version = kUpscalerModuleABIVersion,
    .struct_size = sizeof(UpscalerModuleDescriptor),
    .module_id = "tex-upscale",
    .module_version = ENHANCED_VERSION,
    .register_upscalers = &RegisterBuiltInUpscalers,
    .unregister_upscalers = &UnregisterBuiltInUpscalers,
    .on_shutdown = &OnUpscalerModuleShutdown,
};

} // namespace

const UpscalerModuleDescriptor& StaticUpscalerModuleDescriptor() noexcept
{
    return kUpscalerDescriptor;
}

} // namespace platform

extern "C" CORE_EXPORT bool EngineUpscalerModuleInit(const platform::UpscalerModuleHost* host,
                                                     platform::UpscalerModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != platform::kUpscalerModuleMagic ||
        host->abi_version != platform::kUpscalerModuleABIVersion ||
        host->struct_size != sizeof(platform::UpscalerModuleHost))
    {
        return false;
    }
    *out = platform::kUpscalerDescriptor;
    return true;
}
