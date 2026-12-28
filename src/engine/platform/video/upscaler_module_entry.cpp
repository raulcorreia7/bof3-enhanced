#include "engine/platform/os/os.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/upscaler_module_abi.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
#endif

namespace platform::gfx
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
    if (host == nullptr || host->register_impl == nullptr)
    {
        return;
    }
    host->register_impl(TextureScaleAlgo::Mmpx, nullptr);
}

const UpscalerModuleDescriptor kUpscalerDescriptor{
    .magic = kUpscalerModuleMagic,
    .abi_version = kUpscalerModuleABIVersion,
    .struct_size = sizeof(UpscalerModuleDescriptor),
    .module_id = "tex-upscale",
    .module_version = ENHANCED_VERSION,
    .register_upscalers = &RegisterBuiltInUpscalers,
    .unregister_upscalers = &UnregisterBuiltInUpscalers,
    .on_shutdown = nullptr,
};

} // namespace

const UpscalerModuleDescriptor& StaticUpscalerModuleDescriptor() noexcept
{
    return kUpscalerDescriptor;
}

} // namespace platform::gfx

extern "C" CORE_EXPORT bool EngineUpscalerModuleInit(const platform::gfx::UpscalerModuleHost* host,
                                                     platform::gfx::UpscalerModuleDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != platform::gfx::kUpscalerModuleMagic ||
        host->abi_version != platform::gfx::kUpscalerModuleABIVersion ||
        host->struct_size != sizeof(platform::gfx::UpscalerModuleHost))
    {
        return false;
    }
    *out = platform::gfx::kUpscalerDescriptor;
    return true;
}
