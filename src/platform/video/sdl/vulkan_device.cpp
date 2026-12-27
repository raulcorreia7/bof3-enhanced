#include "platform/video/sdl/vulkan_device.h"

#include "base/log/log.h"
#include "base/os/os.h"
#include "platform/api/video_types.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>

#include <array>
#include <cstddef>
#include <cstdint>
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

namespace
{
[[nodiscard]] bool EnvTruthy(const char* name) noexcept
{
    const char* value = core::GetEnv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
}
} // namespace

bool IsHandheldApuAdapter(const char* name, const char* driver) noexcept
{
    constexpr std::array<const char*, 10> kHandheldKeys = {
        "vangogh", "0405",       "aerith", "sepia", "rembrandt",
        "phoenix", "hawk point", "780m",   "680m",  "z1 extreme",
    };
    for (const char* key : kHandheldKeys)
    {
        if ((name != nullptr && SDL_strcasestr(name, key) != nullptr) ||
            (driver != nullptr && SDL_strcasestr(driver, key) != nullptr))
        {
            return true;
        }
    }
    return false;
}

bool IsLowPowerIgpuAdapter(const char* name, const char* driver) noexcept
{
    const auto has = [&](const char* key)
    {
        return (name != nullptr && SDL_strcasestr(name, key) != nullptr) ||
               (driver != nullptr && SDL_strcasestr(driver, key) != nullptr);
    };
    constexpr std::array<const char*, 5> kDiscreteExclusions = {
        "rtx", "gtx", "rx ", "arc(tm) a", "arc(tm) b",
    };
    for (const char* ex : kDiscreteExclusions)
    {
        if (has(ex))
        {
            return false;
        }
    }
    constexpr std::array<const char*, 32> kLowPowerKeys = {
        "hd graphics",
        "uhd graphics",
        "iris",
        "xe graphics",
        "jasper lake",
        "alder lake",
        "celeron",
        "pentium",
        "raphael",
        "mendocino",
        "granite",
        "vega 3",
        "vega 6",
        "vega 8",
        "610m",
        "660m",
        "740m",
        "760m",
        "picasso",
        "dali",
        "renoir",
        "lucienne",
        "cezanne",
        "barcelo",
        "radeon(tm) graphics",
        "radeon graphics",
        "geforce gt ",
        "geforce mx",
        "mali",
        "adreno",
        "powervr",
        "videocore",
    };
    for (const char* key : kLowPowerKeys)
    {
        if (has(key))
        {
            return true;
        }
    }
    return has("v3d") || has("panfrost") || has("lima") || has("etnaviv");
}

bool IsHandheldGpuHost(const char* name, const char* driver) noexcept
{
    return IsHandheldApuAdapter(name, driver) || EnvTruthy("SteamDeck");
}

bool IsGamescopeOrHandheldSession() noexcept
{
    return EnvTruthy("GAMESCOPE_WAYLAND_DISPLAY") || EnvTruthy("STEAM_GAMEPADUI") ||
           EnvTruthy("SteamDeck") || EnvTruthy("SteamOS");
}

} // namespace platform::gfx
