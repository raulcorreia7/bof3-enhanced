#pragma once

#include "engine/platform/api/video_types.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace platform::gfx
{
class ITextureUpscaler;

inline constexpr std::uint32_t kUpscalerModuleMagic = 0x55505343U;
inline constexpr std::uint32_t kUpscalerModuleABIVersion = 1U;
inline constexpr const char* kUpscalerModuleEntrySymbol = "EngineUpscalerModuleInit";
inline constexpr std::string_view kDefaultUpscalerModuleStem = "tex_upscale";

struct UpscalerModuleHost
{
    std::uint32_t magic = kUpscalerModuleMagic;
    std::uint32_t abi_version = kUpscalerModuleABIVersion;
    std::size_t struct_size = sizeof(UpscalerModuleHost);
    void (*register_impl)(TextureScaleAlgo algo, const ITextureUpscaler* impl) noexcept = nullptr;
};

struct UpscalerModuleDescriptor
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::size_t struct_size = 0U;
    const char* module_id = nullptr;
    const char* module_version = nullptr;
    void (*register_upscalers)(const UpscalerModuleHost* host) noexcept = nullptr;
    void (*unregister_upscalers)(const UpscalerModuleHost* host) noexcept = nullptr;
    void (*on_shutdown)() = nullptr;
};

using UpscalerModuleInitFn = bool (*)(const UpscalerModuleHost* host,
                                      UpscalerModuleDescriptor* out);

[[nodiscard]] const UpscalerModuleDescriptor& StaticUpscalerModuleDescriptor() noexcept;

} // namespace platform::gfx
