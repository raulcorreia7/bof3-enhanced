#pragma once

#include "platform/api/video_types.h"
#include "platform/video/gpu_adapter.h"
#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>

namespace platform::gfx
{

namespace detail
{
SDL_GPUSampler* CreateClampedSampler(SDL_GPUDevice* dev, SDL_GPUFilter filter, bool anisotropic);
SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers,
                                  std::uint32_t storage_textures = 0U);
SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
} // namespace detail

[[nodiscard]] SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode,
                                                   VulkanDeviceProfile* negotiated_out = nullptr);

} // namespace platform::gfx
