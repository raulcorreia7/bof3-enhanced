#include "engine/platform/video/sdl/vulkan_device.h"

#include "engine/core/log/log.h"
#include "engine/platform/api/video_types.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/sdl/gpu_policy.h"
#include "engine/platform/window/host.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace platform::gfx
{
namespace
{
// Embedded shaders target SPIR-V 1.3 (Vulkan 1.1 minimum). Hosts without Vulkan 1.1 fall back
// cleanly to the software renderer rather than failing SDL_CreateGPUShader.
constexpr std::array<VulkanDeviceProfile, 3> kDesktopVulkanProfiles{{
    {.api_major = 1U, .api_minor = 3U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 1U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 1U, .features = {}},
}};

constexpr std::array<VulkanDeviceProfile, 2> kAndroidVulkanProfiles{{
    {.api_major = 1U, .api_minor = 1U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 1U, .features = {}},
}};

SDL_GPUDevice* TryCreateVulkanDeviceWithProfile(bool debug_mode, const VulkanDeviceProfile& profile)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0)
    {
        return nullptr;
    }
    SDL_GPUVulkanOptions vk_opts{};
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
    if (profile.use_vulkan_options)
    {
        vk_opts.vulkan_api_version = MakeVulkanApiVersion(profile.api_major, profile.api_minor);
        SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vk_opts);
    }
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN,
                           profile.features.anisotropy);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN,
                           profile.features.depth_clamping);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN,
                           profile.features.clip_distance);
    SDL_SetBooleanProperty(props,
                           SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN,
                           profile.features.indirect_draw_first_instance);
    SDL_GPUDevice* dev = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return dev;
}

SDL_GPUDevice* TryCreateGenericSpirvDevice(bool debug_mode)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0)
    {
        return nullptr;
    }
    SDL_GPUVulkanOptions vk_opts{};
    vk_opts.vulkan_api_version = MakeVulkanApiVersion(1U, 1U);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
    SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vk_opts);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(
        props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_GPUDevice* dev = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return dev;
}
} // namespace

namespace detail
{
SDL_GPUSampler* CreateClampedSampler(SDL_GPUDevice* dev, SDL_GPUFilter filter, bool anisotropic)
{
    const SamplerAnisotropyState aniso =
        ResolveSamplerAnisotropy(filter == SDL_GPU_FILTER_LINEAR, anisotropic);
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.enable_anisotropy = aniso.enabled;
    info.max_anisotropy = aniso.max_anisotropy;
    return SDL_CreateGPUSampler(dev, &info);
}

SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers, std::uint32_t storage_textures)
{
    if ((SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("psyz", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return nullptr;
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = stage;
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.code = code;
    info.code_size = len;
    info.entrypoint = "main";
    info.num_samplers = samplers;
    info.num_storage_textures = storage_textures;
    info.num_uniform_buffers = uniform_buffers;
    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
    }
    return shader;
}

SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(dev, &info);
}

std::span<const VulkanDeviceProfile> VulkanFallbackProfiles(bool is_android) noexcept
{
    return is_android ? std::span<const VulkanDeviceProfile>(kAndroidVulkanProfiles)
                      : std::span<const VulkanDeviceProfile>(kDesktopVulkanProfiles);
}
} // namespace detail

SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode, VulkanDeviceProfile* negotiated_out)
{
    for (const VulkanDeviceProfile& profile :
         gfx::detail::VulkanFallbackProfiles(kCurrentGpuPlatformPolicy.is_android))
    {
        if (SDL_GPUDevice* dev = TryCreateVulkanDeviceWithProfile(debug_mode, profile))
        {
            if (negotiated_out != nullptr)
            {
                *negotiated_out = profile;
            }
            return dev;
        }
    }
    if (SDL_GPUDevice* dev = TryCreateGenericSpirvDevice(debug_mode))
    {
        if (negotiated_out != nullptr)
        {
            *negotiated_out = {
                .api_major = 1U, .api_minor = 1U, .features = {}, .use_vulkan_options = true};
        }
        return dev;
    }
    if (negotiated_out != nullptr)
    {
        *negotiated_out = {};
    }
    return nullptr;
}

GpuAdapterClass ClassifyGpuAdapter(const char* name, const char* driver) noexcept
{
    const auto has = [&](const char* key)
    { return (name && SDL_strcasestr(name, key)) || (driver && SDL_strcasestr(driver, key)); };
    const auto matches = [&](std::initializer_list<const char*> keys)
    { return std::ranges::any_of(keys, has); };
    if (matches({"rtx", "gtx", "rx ", "arc(tm) a", "arc(tm) b", "arc a", "arc b", "arc pro"}))
    {
        return GpuAdapterClass::Desktop;
    }
    if (matches({"vangogh", "van gogh", "0405", "0932", "aerith", "sephiroth"}))
    {
        return GpuAdapterClass::SteamDeck;
    }
    if (matches({"mendocino", "610m", "v3d", "panfrost", "panvk", "lima", "etnaviv", "videocore"}))
    {
        return GpuAdapterClass::Basic;
    }
    if (matches({"780m", "680m", "880m", "890m", "z1 extreme"}))
    {
        return GpuAdapterClass::PerformanceApu;
    }
    if (matches({"hd graphics",
                 "uhd graphics",
                 "iris",
                 "xe graphics",
                 "jasper lake",
                 "alder lake",
                 "meteor lake",
                 "meteorlake",
                 "lunar lake",
                 "lunarlake",
                 "arrow lake",
                 "arrowlake",
                 "arc(tm) graphics",
                 "arc(tm) integrated",
                 "arc integrated",
                 "graphics (mtl",
                 "graphics (lnl",
                 "graphics (arl",
                 "arc graphics",
                 "140v",
                 "130v",
                 "140t",
                 "130t",
                 "celeron",
                 "pentium",
                 "raphael",
                 "granite ridge",
                 "vega 3",
                 "vega 6",
                 "vega 8",
                 "660m",
                 "740m",
                 "760m",
                 "picasso",
                 "dali",
                 "renoir",
                 "lucienne",
                 "cezanne",
                 "barcelo",
                 "geforce gt ",
                 "geforce mx",
                 "mali",
                 "adreno",
                 "powervr",
                 "apple m",
                 "apple a",
                 "apple gpu",
                 "agx"}))
    {
        return GpuAdapterClass::Integrated;
    }
    if (matches({"rembrandt", "phoenix", "hawk point"}))
    {
        return GpuAdapterClass::PerformanceApu;
    }
    return matches({"radeon(tm) graphics", "radeon graphics"}) ? GpuAdapterClass::Integrated
                                                               : GpuAdapterClass::Desktop;
}

bool IsHandheldApuAdapter(const char* name, const char* driver) noexcept
{
    const auto adapter = ClassifyGpuAdapter(name, driver);
    return adapter == GpuAdapterClass::SteamDeck || adapter == GpuAdapterClass::PerformanceApu;
}

bool IsLowPowerIgpuAdapter(const char* name, const char* driver) noexcept
{
    const auto adapter = ClassifyGpuAdapter(name, driver);
    return adapter == GpuAdapterClass::Integrated || adapter == GpuAdapterClass::Basic;
}

bool IsHandheldGpuHost(const char* name, const char* driver) noexcept
{
    return IsHandheldApuAdapter(name, driver) || core::os::EnvFlagTruthy("SteamDeck");
}

bool IsGamescopeOrHandheldSession() noexcept
{
    return core::os::EnvFlagTruthy("GAMESCOPE_WAYLAND_DISPLAY") ||
           core::os::EnvFlagTruthy("STEAM_GAMEPADUI") || core::os::EnvFlagTruthy("SteamDeck") ||
           core::os::EnvFlagTruthy("SteamOS");
}

} // namespace platform::gfx
