#include "engine/core/log/log.h"
#include "engine/platform/video/gpu_adapter.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "internal.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>

#include <cstddef>
#include <cstdint>

namespace platform::gfx::detail
{

GpuFeatureCapabilities ProbeGpuFeatureCapabilities(SDL_GPUDevice* dev, bool headless) noexcept
{
    GpuFeatureCapabilities caps{};
    if (dev == nullptr)
    {
        caps.tier = GpuFeatureTier::Basic;
        caps.is_constrained_driver = true;
        return caps;
    }
    const char* raw_driver = SDL_GetGPUDeviceDriver(dev);
    caps.driver = (raw_driver != nullptr && raw_driver[0] != '\0') ? raw_driver : "unknown";
    const auto backend = [&](const char* key)
    { return SDL_strcasestr(caps.driver.data(), key) != nullptr; };
    caps.is_constrained_driver =
        backend("gles") || backend("opengl") || backend("webgl") || backend("emscripten");
    // SDL_GetGPUDeviceDriver reports the backend ("vulkan"), even for CPU adapters.
    const auto props = SDL_GetGPUDeviceProperties(dev);
    const char* name = SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    const char* driver = SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "");
    const auto adapter = [&](const char* key)
    { return SDL_strcasestr(name, key) || SDL_strcasestr(driver, key) || backend(key); };
    ActiveGPU().res.swiftshader = adapter("swiftshader");
    caps.is_software = ActiveGPU().res.swiftshader || adapter("llvmpipe") || adapter("lavapipe");
    caps.adapter = ClassifyGpuAdapter(name, driver);
    if (caps.adapter == GpuAdapterClass::Desktop && EnvFlagTruthy("SteamDeck"))
    {
        caps.adapter = GpuAdapterClass::SteamDeck;
    }
    caps.is_handheld_apu = caps.adapter == GpuAdapterClass::SteamDeck ||
                           caps.adapter == GpuAdapterClass::PerformanceApu;
    caps.is_low_power_igpu = !caps.is_handheld_apu && caps.UsesSharedMemoryPolicy();
    core::Log::Info("psyz", "GPU adapter={} driver={} target_limit={}", name, driver,
                    EffectiveMaxTextureDim());
    constexpr SDL_GPUTextureUsageFlags kColorSampler =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    constexpr SDL_GPUTextureUsageFlags kComputeSampler =
        SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    caps.supports_rg8_target = SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R8G8_UNORM,
                                                            SDL_GPU_TEXTURETYPE_2D, kColorSampler);
    caps.supports_hdr_float = SDL_GPUTextureSupportsFormat(
        dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTURETYPE_2D, kColorSampler);
    caps.supports_r11g11b10_float = SDL_GPUTextureSupportsFormat(
        dev, SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT, SDL_GPU_TEXTURETYPE_2D, kColorSampler);
    caps.supports_scene_depth_mrt =
        SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R16_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                     kColorSampler) ||
        SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
                                     SDL_GPU_TEXTURETYPE_2D, kColorSampler) ||
        SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                     kColorSampler);
    caps.supports_compute = SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                         SDL_GPU_TEXTURETYPE_2D, kComputeSampler);
    caps.supports_msaa_4x = SDL_GPUTextureSupportsSampleCount(
        dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_SAMPLECOUNT_4);
    caps.tier = ClassifyGpuTier(caps, headless);
    return caps;
}

std::uint64_t ComputeGPUMemoryBytes() noexcept
{
    const auto& gpu = ActiveGPU();
    const auto& t = gpu.targets;
    const auto& m = gpu.motion_state.motion;
    const auto& r = gpu.res;
    const auto& cache = gpu.tex_cache;
    std::uint64_t bytes = psx::kCanonicalVRAMBytes + cache.tex_scale_cache_bytes;
    const auto add = [&](const GPUTextureHandle& tex, unsigned w, unsigned h,
                         SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                         SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1)
    {
        if (tex)
        {
            bytes += static_cast<std::uint64_t>(w) * h *
                     SDL_GPUTextureFormatTexelBlockSize(format) * SampleCountMultiplier(samples);
        }
    };
    const auto add_pair = [&](const GPUTextureHandle& target, const GPUTextureHandle& dst,
                              unsigned w, unsigned h,
                              SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1)
    {
        add(target, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples);
        add(dst, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples);
    };
    add_pair(t.vram_1x, t.vram_sample, kVRAMWidth, kVRAMHeight);
    const unsigned w = kVRAMWidth * t.display_nx_scale;
    const unsigned h = kVRAMHeight * t.display_nx_scale;
    add_pair(t.display_nx, t.dst_nx, w, h);
    add_pair(t.msaa_target, t.msaa_dst, w, h, t.msaa_samples);
    add_pair(t.wide_target, t.wide_dst, t.wide_target_w, t.wide_target_h);
    add_pair(t.wide_msaa_target, t.wide_msaa_dst, t.wide_target_w, t.wide_target_h,
             t.wide_requested_samples);
    add_pair(m.target, m.dst, m.width * m.scale, kWideBaseHeight * m.scale);
    add_pair(m.msaa_target, m.msaa_dst, m.width * m.scale, kWideBaseHeight * m.scale, m.samples);
    add(t.light_mask_dst, t.light_mask_dst_w, kWideBaseHeight);
    add(t.material_normal_dst, t.material_normal_dst_w, kWideBaseHeight);
    add(t.battle_actor_dst, t.battle_actor_dst_w, kWideBaseHeight);
    add(t.scene_depth_dst, t.scene_depth_dst_w, kWideBaseHeight, t.scene_depth_format);
    add(t.depth_fallback_tex, 1U, 1U);
    add(t.normal_fallback_tex, 1U, 1U);
    add(t.white_fallback_tex, 1U, 1U);
    add(t.present_tex, t.present_tex_w, t.present_tex_h);
    add(t.rgb24_tex, t.rgb24_tex_w, t.rgb24_tex_h);
    add(t.composite_tex, t.composite_tex_w, t.composite_tex_h, t.composite_tex_format);
    add(t.paused_scene_tex, t.paused_scene_w, t.paused_scene_h, t.paused_scene_fmt);
    for (const auto& slot : r.post_passes)
    {
        add(slot.target, slot.target_w, slot.target_h, slot.target_format);
    }
    add(cache.tex_scale_compute_src, cache.tex_scale_compute_src_w, cache.tex_scale_compute_src_h);
    add(cache.tex_scale_compute_out, cache.tex_scale_compute_out_w, cache.tex_scale_compute_out_h);
    for (std::size_t i = 0; i < cache.tex_scale_compute_mid.size(); ++i)
    {
        add(cache.tex_scale_compute_mid[i], cache.tex_scale_compute_mid_w[i],
            cache.tex_scale_compute_mid_h[i]);
    }
    constexpr auto kWeatherBytes =
        kMaxWeatherParticles * kVerticesPerWeatherParticle * sizeof(WeatherParticleVertex);
    bytes += r.weather_vbuf ? kWeatherBytes : 0U;
    bytes += r.weather_vtx_transfer ? kWeatherBytes : 0U;
    bytes += r.weather_ibuf
                 ? kMaxWeatherParticles * kIndicesPerWeatherParticle * sizeof(std::uint16_t)
                 : 0U;
    bytes += r.vbuf ? kVbufRingBytes : 0U;
    bytes += r.ibuf ? kIbufRingBytes : 0U;
    bytes += r.clear_vbuf ? kQuadVertices * sizeof(ClearVertex) : 0U;
    bytes += r.vtx_transfer ? kVtxTransferRingBytes : 0U;
    bytes += r.upload_transfer ? kVRAMBytes : 0U;
    bytes += r.download_transfer ? kVRAMBytes : 0U;
    bytes += cache.tex_scale_transfer ? cache.tex_scale_transfer_bytes : 0U;
    return bytes;
}

GpuFeatureTier ClassifyGpuTier(const GpuFeatureCapabilities& caps, bool headless) noexcept
{
    if (caps.is_constrained_driver || (caps.adapter == GpuAdapterClass::Basic &&
                                       !caps.supports_hdr_float && !caps.supports_scene_depth_mrt))
    {
        return GpuFeatureTier::Basic;
    }
    if (headless || caps.is_software || caps.UsesSharedMemoryPolicy())
    {
        return GpuFeatureTier::Standard;
    }
    if (caps.supports_scene_depth_mrt && caps.supports_hdr_float && caps.supports_compute)
    {
        return caps.supports_msaa_4x ? GpuFeatureTier::Ultra : GpuFeatureTier::High;
    }
    return GpuFeatureTier::Standard;
}

SDL_GPUTextureFormat SelectLinearLightFormat(bool supports_hdr_float) noexcept
{
    return supports_hdr_float ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
                              : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

SDL_GPUTextureFormat LinearLightFormat() noexcept
{
    const auto cached = ActiveGPU().res.linear_light_format;
    return cached != SDL_GPU_TEXTUREFORMAT_INVALID
               ? cached
               : SelectLinearLightFormat(ActiveGPU().present.feature_caps.supports_hdr_float);
}

SDL_GPUTextureFormat CascadeFormat() noexcept
{
    const auto& caps = ActiveGPU().present.feature_caps;
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    if (caps.UsesSharedMemoryPolicy() && caps.supports_r11g11b10_float &&
        light_fmt == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
    {
        return SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
    }
    return light_fmt;
}

std::uint32_t DioramaFragFlagBits() noexcept
{
    const auto& present = ActiveGPU().present;
    if (!present.light_controls.diorama_details)
    {
        return 0U;
    }
    constexpr std::uint32_t kDioramaDetailsFlagBit = 1U << 20U;
    constexpr std::uint32_t kLowPowerTerrainFlagBit = 1U << 21U;
    const bool low_power = ActiveGPU().res.policy.low_power_terrain;
    return kDioramaDetailsFlagBit | (low_power ? kLowPowerTerrainFlagBit : 0U);
}

SDL_GPUTextureFormat LightAoFormat() noexcept
{
    const auto& p = ActiveGPU().present;
    // Keep the target stable as individual emitters enter and leave view.
    const bool shafts = p.light_controls.diorama_details && !p.flash_reduction &&
                        p.light_controls.experimental_shadow_mode >= 2 &&
                        (p.radiance_cascades != 0 || p.render_overrides_scene);
    return shafts ? LinearLightFormat() : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

} // namespace platform::gfx::detail
