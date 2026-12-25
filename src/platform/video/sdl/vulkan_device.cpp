#include "platform/video/sdl/vulkan_device.h"

#include "base/log/log.h"
#include "platform/api/video_types.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace platform::gfx
{
namespace
{
// Upgrade rule: bump profile/options (including SDL_GPUVulkanOptions::feature_list for Vulkan
// 1.1/1.2/1.3 features) only when adding rendering passes that consume them, and gate samplers
// and passes on GpuFeatureCapabilities.
constexpr std::array<VulkanDeviceProfile, 5> kDesktopVulkanProfiles{{
    {.api_major = 1U, .api_minor = 3U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 1U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 0U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 0U, .features = {}},
    {.api_major = 1U, .api_minor = 0U, .features = {}, .use_vulkan_options = false},
}};

constexpr std::array<VulkanDeviceProfile, 5> kAndroidVulkanProfiles{{
    {.api_major = 1U, .api_minor = 1U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 1U, .features = {}},
    {.api_major = 1U, .api_minor = 0U, .features = {.anisotropy = true}},
    {.api_major = 1U, .api_minor = 0U, .features = {}},
    {.api_major = 1U, .api_minor = 0U, .features = {}, .use_vulkan_options = false},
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
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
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
SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers)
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
#ifdef __ANDROID__
    constexpr bool kIsAndroid = true;
#else
    constexpr bool kIsAndroid = false;
#endif
    for (const VulkanDeviceProfile& profile : gfx::detail::VulkanFallbackProfiles(kIsAndroid))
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
                .api_major = 1U, .api_minor = 0U, .features = {}, .use_vulkan_options = false};
        }
        return dev;
    }
    if (negotiated_out != nullptr)
    {
        *negotiated_out = {};
    }
    return nullptr;
}

} // namespace platform::gfx
