#pragma once

#include "platform/api/video_types.h"
#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace platform::gfx
{

namespace detail
{
[[nodiscard]] std::span<const VulkanDeviceProfile> VulkanFallbackProfiles(bool is_android) noexcept;
SDL_GPUSampler* CreateClampedSampler(SDL_GPUDevice* dev, SDL_GPUFilter filter, bool anisotropic);
SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers,
                                  std::uint32_t storage_textures = 0U);
SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
} // namespace detail

[[nodiscard]] GpuAdapterClass ClassifyGpuAdapter(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsHandheldApuAdapter(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsLowPowerIgpuAdapter(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsHandheldGpuHost(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsGamescopeOrHandheldSession() noexcept;
[[nodiscard]] SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode,
                                                   VulkanDeviceProfile* negotiated_out = nullptr);

} // namespace platform::gfx
