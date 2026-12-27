#include "console/backend.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "base/log/log.h"
#include "base/math/math.h"
#include "base/os/os.h"
#include "internal.h"
#include "platform/api/handles.h"
#include "platform/api/video_types.h"
#include "platform/input/pad_input.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/hdr_color.h"
#include "platform/video/quad_geometry.h"
#include "platform/video/sdl/vulkan_device.h"
#include "platform/video/shader_hot_reload.h"
#include "platform/video/shaders/psx_spv.h"
#include "platform/video/texture_source.h"
#include "platform/video/touch_overlay.h"
#include "platform/video/video.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"
#include "platform/video/widescreen.h"
#include "platform/window/host.h"
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx
{
namespace detail
{

namespace
{
GPUContext s_active_gpu;

struct SpvShaderDesc
{
    const std::uint8_t* spv = nullptr;
    std::size_t spv_len = 0;
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    std::uint32_t samplers = 0;
    std::uint32_t uniform_buffers = 0;
    std::uint32_t storage_textures = 0;
};

GPUShaderHandle CreateSpvShader(const SpvShaderDesc& desc)
{
    auto* dev = ActiveGPU().res.device.get();
    auto* s = CreateSpvShaderRaw(dev, desc.spv, desc.spv_len, desc.stage, desc.samplers,
                                 desc.uniform_buffers, desc.storage_textures);
    return s != nullptr ? GPUShaderHandle{dev, s} : GPUShaderHandle{};
}

SDL_GPUColorTargetBlendState PsxBlendStateFor(PsxBlendMode mode) noexcept
{
    SDL_GPUColorTargetBlendState state{};
    if (mode == PsxBlendMode::Opaque || mode == PsxBlendMode::Software)
    {
        return state;
    }
    state.enable_blend = true;
    const bool mix50 = mode == PsxBlendMode::HwMix50;
    state.src_color_blendfactor =
        mix50 ? SDL_GPU_BLENDFACTOR_CONSTANT_COLOR : SDL_GPU_BLENDFACTOR_ONE;
    state.dst_color_blendfactor =
        mix50 ? SDL_GPU_BLENDFACTOR_CONSTANT_COLOR
              : (mode == PsxBlendMode::HwAddTex ? SDL_GPU_BLENDFACTOR_SRC_ALPHA
                                                : SDL_GPU_BLENDFACTOR_ONE);
    state.color_blend_op =
        (mode == PsxBlendMode::HwSub) ? SDL_GPU_BLENDOP_REVERSE_SUBTRACT : SDL_GPU_BLENDOP_ADD;
    state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    return state;
}

GPUPipelineHandle
CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs, SDL_GPUTextureFormat format,
                       SDL_GPUPrimitiveType prim, Uint32 pitch,
                       std::span<const SDL_GPUVertexAttribute> attribs,
                       SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                       SDL_GPUColorTargetBlendState blend = {},
                       SDL_GPUTextureFormat extra_color_format = SDL_GPU_TEXTUREFORMAT_INVALID)
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    const SDL_GPUVertexBufferDescription vb_desc{.slot = 0,
                                                 .pitch = pitch,
                                                 .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                 .instance_step_rate = 0};
    std::array<SDL_GPUColorTargetDescription, 2> targets{};
    targets[0].format = format;
    targets[0].blend_state = blend;
    Uint32 num_targets = 1U;
    if (extra_color_format != SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        targets[1].format = extra_color_format;
        num_targets = 2U;
    }
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    if (!attribs.empty())
    {
        info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attribs.data();
        info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    }
    info.primitive_type = prim;
    info.multisample_state.sample_count = sample_count;
    info.target_info.color_target_descriptions = targets.data();
    info.target_info.num_color_targets = num_targets;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

GPUPipelineHandle
CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                  SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                  PsxBlendMode blend = PsxBlendMode::Opaque,
                  SDL_GPUTextureFormat extra_color_format = SDL_GPU_TEXTUREFORMAT_INVALID)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 7> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GPUVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GPUVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GPUVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GPUVertex, u_min))},
        {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
         static_cast<Uint32>(offsetof(GPUVertex, projected))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex), kAttribs,
                                  sample_count, PsxBlendStateFor(blend), extra_color_format);
}

bool CreatePsxPipelineSet(SDL_GPUShader* vs, SDL_GPUShader* fs, SDL_GPUSampleCount sample_count,
                          std::array<GPUPipelineHandle, kPsxBlendPipeCount>& out)
{
    for (std::size_t i = 0; i < kPsxBlendPipeCount; ++i)
    {
        out[i] = CreatePsxPipeline(vs, fs, sample_count, static_cast<PsxBlendMode>(i));
        if (!out[i])
        {
            return false;
        }
    }
    return true;
}

GPUPipelineHandle
CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 2> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(ClearVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(ClearVertex, r))},
    }};
    return CreateGraphicsPipeline(vs, fs, format, SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP,
                                  sizeof(ClearVertex), kAttribs);
}

constexpr std::size_t kCoreShaderCount = 4U;

struct CorePipelinesCandidate
{
    std::array<GPUPipelineHandle, kPsxBlendPipeCount> psx_pipes{};
    GPUPipelineHandle clear_pipe;
    std::size_t override_count = 0U;
};

struct ResolvedShaderSpec
{
    std::string_view stem;
    const std::uint8_t* fallback = nullptr;
    std::size_t fallback_len = 0U;
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    std::uint32_t samplers = 0U;
    std::uint32_t uniform_buffers = 0U;
};

GPUShaderHandle CreateResolvedShader(const ResolvedShaderSpec& spec,
                                     const CompiledShaderCache* cache, std::size_t& override_count,
                                     std::string& error_out)
{
    std::vector<std::uint8_t> override_bytes;
    ShaderSpvView view{};
    if (!ResolveShaderSpv(spec.stem, spec.fallback, spec.fallback_len, override_bytes, view,
                          error_out, cache))
    {
        return {};
    }
    if (view.from_override)
    {
        ++override_count;
    }
    GPUShaderHandle shader =
        CreateSpvShader({view.data, view.size, spec.stage, spec.samplers, spec.uniform_buffers});
    if (!shader)
    {
        error_out = std::format(R"(failed to create shader "{}": {})", spec.stem, SDL_GetError());
    }
    return shader;
}

bool BuildCorePipelines(CorePipelinesCandidate& out, const CompiledShaderCache* cache,
                        std::string& error_out)
{
    constexpr std::uint32_t kPsxFragSamplers = 3U;
    std::size_t overrides = 0U;
    const GPUShaderHandle psx_vs =
        CreateResolvedShader({"psx.vert", platform::gfx::kPsxVertSpv, platform::gfx::kPsxVertSpvLen,
                              SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             cache, overrides, error_out);
    const GPUShaderHandle psx_fs =
        CreateResolvedShader({"psx.frag", platform::gfx::kPsxFragSpv, platform::gfx::kPsxFragSpvLen,
                              SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U},
                             cache, overrides, error_out);
    const GPUShaderHandle clr_vs =
        CreateResolvedShader({"clear.vert", platform::gfx::kClearVertSpv,
                              platform::gfx::kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             cache, overrides, error_out);
    const GPUShaderHandle clr_fs = CreateResolvedShader({"clear.frag", platform::gfx::kClearFragSpv,
                                                         platform::gfx::kClearFragSpvLen,
                                                         SDL_GPU_SHADERSTAGE_FRAGMENT, 0U, 0U},
                                                        cache, overrides, error_out);
    if (!psx_vs || !psx_fs || !clr_vs || !clr_fs)
    {
        return false;
    }
    if (!CreatePsxPipelineSet(psx_vs.Get(), psx_fs.Get(), SDL_GPU_SAMPLECOUNT_1, out.psx_pipes))
    {
        error_out = std::format("failed to create PSX graphics pipelines: {}", SDL_GetError());
        return false;
    }
    out.clear_pipe = CreateClearPipeline(clr_vs.Get(), clr_fs.Get());
    if (!out.clear_pipe)
    {
        error_out = std::format("failed to create clear graphics pipeline: {}", SDL_GetError());
        return false;
    }
    out.override_count = overrides;
    return true;
}

void ResetLazyPipelinesAfterReload()
{
    auto& res = ActiveGPU().res;
    ReleaseMsaaPipelines();
    for (std::size_t i = 0U; i < kPresentPipelineCacheCount; ++i)
    {
        res.present_pipes[i].Reset();
        res.present_pipe_formats[i] = SDL_GPU_TEXTUREFORMAT_INVALID;
    }
    for (PostPassResource& slot : res.post_passes)
    {
        slot.pipe.Reset();
        slot.pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        slot.pipe_spv = nullptr;
    }
    for (GPUComputePipelineHandle& pipe : ActiveGPU().tex_cache.upscale_compute_pipes)
    {
        pipe.Reset();
    }
    ActiveGPU().tex_cache.upscale_compute_pipe_failed.fill(false);
}

bool CreatePipelines()
{
    CorePipelinesCandidate candidate;
    std::string error;
    if (!BuildCorePipelines(candidate, nullptr, error))
    {
        core::Log::Error("psyz", "{}", error);
        return false;
    }
    ActiveGPU().res.psx_pipes = std::move(candidate.psx_pipes);
    ActiveGPU().res.clear_pipe = std::move(candidate.clear_pipe);
    return true;
}

SDL_GPUPresentMode SelectPresentMode(SDL_GPUDevice* dev, SDL_Window* window, bool enable,
                                     bool allow_immediate)
{
#ifdef __ANDROID__
    (void)dev;
    (void)window;
    (void)enable;
    (void)allow_immediate;
    return SDL_GPU_PRESENTMODE_VSYNC;
#else
    if (enable)
    {
        return SDL_GPU_PRESENTMODE_VSYNC;
    }
    if (SDL_WindowSupportsGPUPresentMode(dev, window, SDL_GPU_PRESENTMODE_MAILBOX))
    {
        return SDL_GPU_PRESENTMODE_MAILBOX;
    }
    if (allow_immediate &&
        SDL_WindowSupportsGPUPresentMode(dev, window, SDL_GPU_PRESENTMODE_IMMEDIATE))
    {
        return SDL_GPU_PRESENTMODE_IMMEDIATE;
    }
    return SDL_GPU_PRESENTMODE_VSYNC;
#endif
}

SDL_GPUSwapchainComposition SelectSwapchainComposition(SDL_GPUDevice* dev, SDL_Window* window,
                                                       const HdrConfig& hdr_cfg,
                                                       HdrSwapchainMode& hdr_mode)
{
    hdr_mode = HdrSwapchainMode::Sdr;
#ifdef __ANDROID__
    const bool allow_hdr = hdr_cfg.mode == HdrMode::On;
#else
    const bool allow_hdr = hdr_cfg.mode != HdrMode::Off;
#endif
    if (!allow_hdr)
    {
        return SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    }
    if (SDL_WindowSupportsGPUSwapchainComposition(dev, window,
                                                  SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR))
    {
        hdr_mode = HdrSwapchainMode::ScRgbLinear;
        return SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR;
    }
    if (SDL_WindowSupportsGPUSwapchainComposition(dev, window,
                                                  SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084))
    {
        hdr_mode = HdrSwapchainMode::Hdr10Pq;
        return SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084;
    }
    return SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
}

bool SetDriverVsync(bool enable, bool allow_immediate)
{
    auto& gpu = ActiveGPU();
    SDL_GPUDevice* dev = gpu.res.device.get();
    if (dev == nullptr || !gpu.res.window_claim || gpu.res.window == nullptr)
    {
        return false;
    }
    const SDL_GPUPresentMode mode = SelectPresentMode(dev, gpu.res.window, enable, allow_immediate);
    HdrSwapchainMode hdr_mode = HdrSwapchainMode::Sdr;
    SDL_GPUSwapchainComposition composition =
        SelectSwapchainComposition(dev, gpu.res.window, gpu.present.hdr, hdr_mode);
    if (static_cast<int>(mode) == gpu.present.applied_present_mode &&
        static_cast<int>(composition) == gpu.present.applied_swapchain_composition)
    {
        return mode == SDL_GPU_PRESENTMODE_VSYNC;
    }
    if (!SDL_SetGPUSwapchainParameters(dev, gpu.res.window, composition, mode))
    {
        if (composition != SDL_GPU_SWAPCHAINCOMPOSITION_SDR &&
            SDL_SetGPUSwapchainParameters(dev, gpu.res.window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                          mode))
        {
            composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
            hdr_mode = HdrSwapchainMode::Sdr;
        }
        else
        {
            return false;
        }
    }
    gpu.present.applied_present_mode = static_cast<int>(mode);
    gpu.present.applied_swapchain_composition = static_cast<int>(composition);
    gpu.present.active_hdr_mode = hdr_mode;
    return mode == SDL_GPU_PRESENTMODE_VSYNC;
}

void ReleasePostAndPresentTargets()
{
    for (PostPassResource& slot : ActiveGPU().res.post_passes)
    {
        slot.Reset();
    }
    ActiveGPU().targets.light_mask_dst.Reset();
    ActiveGPU().targets.light_mask_dst_w = 0U;
    ActiveGPU().targets.material_normal_dst.Reset();
    ActiveGPU().targets.material_normal_dst_w = 0U;
    ActiveGPU().targets.battle_actor_dst.Reset();
    ActiveGPU().targets.battle_actor_dst_w = 0U;
    ActiveGPU().targets.scene_depth_dst.Reset();
    ActiveGPU().targets.scene_depth_dst_w = 0U;
    ActiveGPU().targets.depth_fallback_tex.Reset();
    ActiveGPU().res.clear_depth_pipe.Reset();
    ActiveGPU().targets.normal_fallback_tex.Reset();
    ActiveGPU().targets.white_fallback_tex.Reset();
    for (GPUComputePipelineHandle& pipe : ActiveGPU().tex_cache.upscale_compute_pipes)
    {
        pipe.Reset();
    }
    ActiveGPU().tex_cache.upscale_compute_pipe_failed.fill(false);
    ActiveGPU().targets.present_tex.Reset();
    ActiveGPU().targets.present_tex_w = 0;
    ActiveGPU().targets.present_tex_h = 0;
    ActiveGPU().targets.rgb24_tex.Reset();
    ActiveGPU().targets.rgb24_tex_w = 0;
    ActiveGPU().targets.rgb24_tex_h = 0;
    ActiveGPU().targets.composite_tex.Reset();
    ActiveGPU().targets.composite_tex_w = 0;
    ActiveGPU().targets.composite_tex_h = 0;
    ActiveGPU().targets.paused_scene_tex.Reset();
    ActiveGPU().targets.paused_scene_w = 0U;
    ActiveGPU().targets.paused_scene_h = 0U;
    ActiveGPU().targets.paused_scene_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    ActiveGPU().targets.paused_scene_cached_gen = 0U;
    InvalidatePausedSceneCache();
    ActiveGPU().targets.composite_tex_format = SDL_GPU_TEXTUREFORMAT_INVALID;
}

void ReleaseGPUResources()
{
    WaitGPUIdle();
    for (GPUFenceHandle& fence : ActiveGPU().res.frame_fences)
    {
        fence.Reset();
    }
    ActiveGPU().res.readback_fence.Reset();
    ActiveGPU().res.readback_count = 0;
    ActiveGPU().res.readback_used = 0;
    for (GPUPipelineHandle& pipe : ActiveGPU().res.psx_pipes)
    {
        pipe.Reset();
    }
    for (GPUPipelineHandle& pipe : ActiveGPU().res.psx_layer_pipes)
    {
        pipe.Reset();
    }
    ActiveGPU().res.weather_pipe.Reset();
    ActiveGPU().res.weather_vbuf.Reset();
    ActiveGPU().res.weather_ibuf.Reset();
    ActiveGPU().res.weather_vtx_transfer.Reset();
    ReleaseMsaaPipelines();
    ActiveGPU().res.clear_pipe.Reset();
    for (std::size_t i = 0U; i < kPresentPipelineCacheCount; ++i)
    {
        ActiveGPU().res.present_pipes[i].Reset();
        ActiveGPU().res.present_pipe_formats[i] = SDL_GPU_TEXTUREFORMAT_INVALID;
    }
    ReleasePostAndPresentTargets();
    ResetFieldMotion();
    ActiveGPU().targets.vram_1x.Reset();
    ActiveGPU().targets.vram_sample.Reset();
    ReleaseScaledTargets();
    ReleaseTexScaleCache(true);
    ActiveGPU().res.sampler.Reset();
    ActiveGPU().res.linear_sampler.Reset();
    ActiveGPU().res.vbuf.Reset();
    ActiveGPU().res.ibuf.Reset();
    ActiveGPU().res.clear_vbuf.Reset();
    ActiveGPU().res.vtx_transfer.Reset();
    ActiveGPU().res.upload_transfer.Reset();
    ActiveGPU().res.download_transfer.Reset();
    ActiveGPU().res.upload_used = 0;
    ActiveGPU().res.upload_needs_cycle = true;
    ResetGeometryRingCursors();
    ClearAllHwBlendDepth();
    ReleaseRgb24Shadow();
}

} // namespace

namespace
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
    caps.is_handheld_apu = IsHandheldGpuHost(name, driver);
    caps.is_low_power_igpu = !caps.is_handheld_apu && IsLowPowerIgpuAdapter(name, driver);
    core::Log::Info("psyz", "GPU adapter={} driver={} target_limit={}", name, driver,
                    EffectiveMaxTextureDim());
    constexpr SDL_GPUTextureUsageFlags kColorSampler =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    constexpr SDL_GPUTextureUsageFlags kComputeSampler =
        SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER;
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

void ConfigureFramesInFlight(SDL_GPUDevice* dev) noexcept
{
#ifdef __ANDROID__
    constexpr Uint32 kTargetFramesInFlight = 1U;
#else
    constexpr Uint32 kTargetFramesInFlight = 2U;
#endif
    constexpr Uint32 kFallbackFramesInFlight = 1U;
    if (!SDL_SetGPUAllowedFramesInFlight(dev, kTargetFramesInFlight) &&
        kTargetFramesInFlight != kFallbackFramesInFlight)
    {
        (void)SDL_SetGPUAllowedFramesInFlight(dev, kFallbackFramesInFlight);
    }
}

bool ClaimWindowSurface()
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    SDL_Window* win = ActiveGPU().res.window;
    if (SDL_ClaimWindowForGPUDevice(dev, win))
    {
        ActiveGPU().res.window_claim.Reset(dev, win);
        ConfigureFramesInFlight(dev);
        return true;
    }
    if (!IsWindowlessVideoDriver())
    {
        SetHostInitError(std::format("Vulkan presentation failed ({}).", SDL_GetError()));
        return false;
    }
    core::Log::Warn("psyz", "no swapchain, presentation disabled: {}", SDL_GetError());
    return true;
}

} // namespace

std::atomic<int> s_gpu_debug_override{-1};

namespace
{
bool ResolveGpuDebugMode() noexcept
{
    const int cli = s_gpu_debug_override.load(std::memory_order_relaxed);
    if (cli >= 0)
    {
        return cli != 0;
    }
    const char* debug_env = core::GetEnv("PLATFORM_GPU_DEBUG");
    return debug_env != nullptr && debug_env[0] == '1';
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const bool debug_mode = ResolveGpuDebugMode();
    VulkanDeviceProfile negotiated{};
    ActiveGPU().res.device.reset(platform::gfx::CreateVulkanGpuDevice(debug_mode, &negotiated));
    if (!ActiveGPU().res.device)
    {
        const char* sdl_err = SDL_GetError();
        SetHostInitError(std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            sdl_err));
        return false;
    }
    auto caps = ProbeGpuFeatureCapabilities(ActiveGPU().res.device.get(), headless);
    caps.vulkan_api_major = negotiated.api_major;
    caps.vulkan_api_minor = negotiated.api_minor;
    caps.device_features = negotiated.features;
    ActiveGPU().present.feature_caps = caps;
    ActiveGPU().present.render_overrides_any = HasAnyRenderOverrides();
    ActiveGPU().res.linear_light_format = detail::SelectLinearLightFormat(caps.supports_hdr_float);
    if (caps.is_handheld_apu &&
        ActiveGPU().tex_cache.tex_scale_budget_bytes == kDefaultTexScaleCacheBudgetBytes)
    {
        ActiveGPU().tex_cache.tex_scale_budget_bytes = 32ULL * 1024ULL * 1024ULL;
    }
    ActiveGPU().res.clear_vbuf_rgb = std::numeric_limits<std::uint32_t>::max();
    const SamplerAnisotropyState linear_aniso =
        ResolveSamplerAnisotropy(true, caps.device_features.anisotropy);
    core::Log::Info(
        "psyz",
        "GPU driver={} api={}.{} tier={} depth_mrt={} hdr_float={} compute={} msaa4x={} "
        "sw={} aniso={} linear_aniso={}x depth_clamp={} clip_dist={} indirect_fi={}",
        caps.driver, caps.vulkan_api_major, caps.vulkan_api_minor, GpuFeatureTierName(caps.tier),
        caps.supports_scene_depth_mrt, caps.supports_hdr_float, caps.supports_compute,
        caps.supports_msaa_4x, caps.is_software, caps.device_features.anisotropy,
        linear_aniso.max_anisotropy, caps.device_features.depth_clamping,
        caps.device_features.clip_distance, caps.device_features.indirect_draw_first_instance);

    ActiveGPU().res.headless_mode = headless;
    ActiveGPU().res.window = headless ? nullptr : window;
    ActiveGPU().res.window_claim.Reset();
    if (ActiveGPU().res.window == nullptr)
    {
        return true;
    }

    return ClaimWindowSurface();
}

}

GPUContext& ActiveGPU()
{
    return s_active_gpu;
}

FrameCommands AcquireCmd()
{
    if (ActiveGPU().res.cmd == nullptr && ActiveGPU().res.device)
    {
        ActiveGPU().res.cmd = SDL_AcquireGPUCommandBuffer(ActiveGPU().res.device.get());
        if (ActiveGPU().res.cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return FrameCommands{ActiveGPU().res.cmd};
}

namespace
{
void ResetSubmittedCmd()
{
    ActiveGPU().res.cmd = nullptr;
    ActiveGPU().res.upload_used = 0;
    ActiveGPU().res.upload_needs_cycle = true;
    ResetGeometryRingCursors();
    ResetTexScaleTransferCursor();
}

void WaitFence(SDL_GPUDevice* dev, const GPUFenceHandle& fence)
{
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1);
    }
}
} // namespace

void SubmitCmd()
{
    if (ActiveGPU().res.cmd != nullptr)
    {
        FlushTextureUploadBatch(ActiveGPU().res.cmd);
        SDL_SubmitGPUCommandBuffer(ActiveGPU().res.cmd);
        ResetSubmittedCmd();
    }
}

void SubmitCmdAndWait()
{
    if (ActiveGPU().res.cmd == nullptr)
    {
        return;
    }
    FlushTextureUploadBatch(ActiveGPU().res.cmd);
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    const GPUFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().res.cmd));
    ResetSubmittedCmd();
    WaitFence(dev, fence);
}

void WaitGPUIdle()
{
    SubmitCmd();
    if (ActiveGPU().res.device)
    {
        SDL_WaitForGPUIdle(ActiveGPU().res.device.get());
    }
}

void NotifyGPURebuild() noexcept
{
    const auto& gpu = ActiveGPU();
    if (gpu.gpu_rebuild_fn != nullptr)
    {
        gpu.gpu_rebuild_fn(gpu.gpu_rebuild_user);
    }
}

void SubmitFrame()
{
    if (ActiveGPU().res.cmd == nullptr)
    {
        return;
    }
    if (ActiveGPU().res.window_claim)
    {
        SubmitCmd();
        return;
    }
    FlushTextureUploadBatch(ActiveGPU().res.cmd);
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    GPUFenceHandle& fence = ActiveGPU().res.frame_fences[ActiveGPU().res.frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().res.cmd));
    ResetSubmittedCmd();
    ActiveGPU().res.frame_fence_idx = (ActiveGPU().res.frame_fence_idx + 1) % kMaxFramesInFlight;
}

namespace
{
SDL_GPUGraphicsPipeline* EnsureCachedFullscreenPipeline(
    GPUPipelineHandle& pipe, SDL_GPUTextureFormat& cached_fmt, const std::uint8_t** cached_spv,
    const std::uint8_t* frag_spv, std::size_t frag_spv_len, SDL_GPUTextureFormat format,
    std::uint32_t samplers, std::uint32_t ubos = 1U, SDL_GPUTextureFormat* cached_extra = nullptr,
    SDL_GPUTextureFormat extra_fmt = SDL_GPU_TEXTUREFORMAT_INVALID)
{
    if (!ActiveGPU().res.device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    const bool same_spv = cached_spv == nullptr || *cached_spv == frag_spv;
    const bool same_extra = cached_extra == nullptr || *cached_extra == extra_fmt;
    if (pipe && cached_fmt == format && same_spv && same_extra)
    {
        return pipe.Get();
    }
    const GPUShaderHandle vs =
        CreateSpvShader({platform::gfx::kPresentVertSpv, platform::gfx::kPresentVertSpvLen,
                         SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GPUShaderHandle fs =
        CreateSpvShader({frag_spv, frag_spv_len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, ubos});
    pipe = (vs && fs) ? CreateGraphicsPipeline(vs.Get(), fs.Get(), format,
                                               SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {},
                                               SDL_GPU_SAMPLECOUNT_1, {}, extra_fmt)
                      : GPUPipelineHandle{};
    cached_fmt = pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    if (cached_extra != nullptr)
    {
        *cached_extra = pipe ? extra_fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    }
    if (cached_spv != nullptr)
    {
        *cached_spv = pipe ? frag_spv : nullptr;
    }
    return pipe.Get();
}

void FillWantedLightSlots(std::array<bool, kPostSlotCount>& want, const GPUContext& g) noexcept
{
    const bool battle_reveal_active =
        g.present.BattleRevealActiveFor(g.present.pages[0].environment.region) ||
        g.present.BattleRevealActiveFor(g.present.pages[1].environment.region);
    const bool want_light = g.LightingEnabled() || battle_reveal_active;
    const bool interp = g.motion_state.motion_interpolation_mode > 0;
    const bool want_depth = want_light && g.targets.scene_depth_mrt_supported;
    const bool want_mat = g.LightingEnabled() && (g.present.pages[0].material_normal ||
                                                  g.present.pages[1].material_normal);
    want[static_cast<std::size_t>(PostSlot::LightMask)] = want_light;
    want[static_cast<std::size_t>(PostSlot::LightMidpoint)] = want_light && interp;
    want[static_cast<std::size_t>(PostSlot::SceneDepth)] = want_depth;
    want[static_cast<std::size_t>(PostSlot::SceneDepthMidpoint)] = want_depth && interp;
    want[static_cast<std::size_t>(PostSlot::MaterialNormal)] = want_mat;
    want[static_cast<std::size_t>(PostSlot::MaterialNormalMidpoint)] = want_mat && interp;
    want[static_cast<std::size_t>(PostSlot::BattleActor)] = battle_reveal_active;
    want[static_cast<std::size_t>(PostSlot::BattleActorMidpoint)] = battle_reveal_active && interp;
    want[static_cast<std::size_t>(PostSlot::BattleReveal)] = battle_reveal_active;
    const bool keep_dedicated = g.res.headless_mode;
    want[static_cast<std::size_t>(PostSlot::LightAo)] = g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::LightVis)] = g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::LightComposite)] =
        keep_dedicated && g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::FieldEffects)] =
        keep_dedicated && (g.present.field_effects.Enabled() || g.present.render_overrides_scene);
    const bool want_cascade = g.present.radiance_cascades != 0 || g.present.render_overrides_scene;
    for (auto slot : {PostSlot::LightScene, PostSlot::LightEven, PostSlot::LightOdd})
    {
        want[static_cast<std::size_t>(slot)] = want_cascade;
    }
}

std::array<bool, kPostSlotCount> ComputeWantedPostSlots() noexcept
{
    const GPUContext& g = ActiveGPU();
    const bool want_smaa = (g.present.post_aa_mode == PostAaMode::Smaa);
    const bool want_cmaa2 = (g.present.post_aa_mode == PostAaMode::Cmaa2);
    const bool want_fsr = (g.present.present_shader == static_cast<int>(OutputFilter::Fsr1));
    const bool keep_dedicated = g.res.headless_mode;
    std::array<bool, kPostSlotCount> want{};
    want[static_cast<std::size_t>(PostSlot::Downsample)] =
        keep_dedicated && (g.present.aa_mode == AntiAliasMode::Ssaa2x);
    want[static_cast<std::size_t>(PostSlot::Chroma)] = g.present.chroma_smooth;
    want[static_cast<std::size_t>(PostSlot::Deband)] =
        keep_dedicated && (g.present.dither_setting == static_cast<int>(DitherMode::Deband));
    want[static_cast<std::size_t>(PostSlot::Fxaa)] =
        keep_dedicated && (g.present.post_aa_mode == PostAaMode::Fxaa);
    want[static_cast<std::size_t>(PostSlot::SmaaEdge)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaWeight)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaBlend)] = keep_dedicated && want_smaa;
    want[static_cast<std::size_t>(PostSlot::Cmaa2Edge)] = want_cmaa2;
    want[static_cast<std::size_t>(PostSlot::Cmaa2Blend)] = keep_dedicated && want_cmaa2;
    for (auto slot :
         {PostSlot::BloomDown0, PostSlot::BloomDown1, PostSlot::BloomDown2, PostSlot::BloomDown3,
          PostSlot::BloomUp2, PostSlot::BloomUp1, PostSlot::BloomUp0})
    {
        want[static_cast<std::size_t>(slot)] = g.present.post_effects.bloom != 0;
    }
    want[static_cast<std::size_t>(PostSlot::BloomUp)] =
        keep_dedicated && (g.present.post_effects.bloom != 0);
    want[static_cast<std::size_t>(PostSlot::Dof)] =
        keep_dedicated && (g.present.post_effects.depth_of_field != 0);
    want[static_cast<std::size_t>(PostSlot::FsrEasu)] = want_fsr;
    const auto effect = g.present.display_effect;
    const bool screen = effect != DisplayEffect::None && !IsWorldStylisticDisplayEffect(effect);
    want[static_cast<std::size_t>(PostSlot::DisplayPre)] = screen;
    want[static_cast<std::size_t>(PostSlot::DisplayCoolShadows)] =
        keep_dedicated && (effect == DisplayEffect::CoolShadows);
    want[static_cast<std::size_t>(PostSlot::DisplaySelectiveGlow)] =
        keep_dedicated && (effect == DisplayEffect::SelectiveGlow);
    want[static_cast<std::size_t>(PostSlot::DisplayMid)] =
        effect == DisplayEffect::NtscCrt || effect == DisplayEffect::NtscCrtHeavy;
    // A settings change can be presented while the game's ordering tables are paused.
    want[static_cast<std::size_t>(PostSlot::GameUIPage0)] = g.present.pages[0].HasGameUI();
    want[static_cast<std::size_t>(PostSlot::GameUIPage1)] = g.present.pages[1].HasGameUI();
    want[static_cast<std::size_t>(PostSlot::TopFadePage0)] = g.present.pages[0].HasTopFade();
    want[static_cast<std::size_t>(PostSlot::TopFadePage1)] = g.present.pages[1].HasTopFade();
    want[static_cast<std::size_t>(PostSlot::LayerComposite)] =
        g.present.pages[0].HasOverlayLayers() || g.present.pages[1].HasOverlayLayers() ||
        g.present.LayerIsolationEligible(g.display_rgb24, true);
    want[static_cast<std::size_t>(PostSlot::WeatherParticle)] =
        !g.present.light_controls.reduced_motion && HasActiveWeatherParticles();
    want[static_cast<std::size_t>(PostSlot::DisplayHdrOut)] =
        (g.present.HdrActive() || g.present.hdr.tonemap != TonemapMode::None) &&
        (want_fsr || screen);
    FillWantedLightSlots(want, g);
    const bool want_live_pool =
        !g.res.headless_mode &&
        (g.SceneEffectsEnabled() || g.present.post_effects.bloom != 0 ||
         g.present.post_effects.depth_of_field != 0 || g.present.post_aa_mode != PostAaMode::None ||
         g.present.dither_setting == static_cast<int>(DitherMode::Deband));
    want[static_cast<std::size_t>(PostSlot::PingPongA)] = want_live_pool;
    want[static_cast<std::size_t>(PostSlot::PingPongB)] = want_live_pool;
    return want;
}
}

PostPassResource& PostPass(PostSlot slot) noexcept
{
    return ActiveGPU().res.post_passes[static_cast<std::size_t>(slot)];
}

SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    auto& res = ActiveGPU().res;
    for (std::size_t i = 0U; i < kPresentPipelineCacheCount; ++i)
    {
        if (res.present_pipes[i] && res.present_pipe_formats[i] == format)
        {
            return res.present_pipes[i].Get();
        }
    }
    std::size_t slot = 0U;
    for (std::size_t i = 0U; i < kPresentPipelineCacheCount; ++i)
    {
        if (!res.present_pipes[i])
        {
            slot = i;
            break;
        }
    }
    SDL_GPUGraphicsPipeline* pipe = EnsureCachedFullscreenPipeline(
        res.present_pipes[slot], res.present_pipe_formats[slot], nullptr,
        platform::gfx::kPresentFragSpv, platform::gfx::kPresentFragSpvLen, format, 1U, 2U);
    return pipe;
}

SDL_GPUGraphicsPipeline* EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv,
                                            std::size_t spv_len, SDL_GPUTextureFormat format,
                                            std::uint32_t samplers, std::uint32_t ubos,
                                            SDL_GPUTextureFormat extra_color_format)
{
    return EnsureCachedFullscreenPipeline(slot.pipe, slot.pipe_format, &slot.pipe_spv, spv, spv_len,
                                          format, samplers, ubos, &slot.pipe_extra_format,
                                          extra_color_format);
}

void WarmDeferredPipelines()
{
#ifdef __ANDROID__
    constexpr bool kIsAndroid = true;
#else
    constexpr bool kIsAndroid = false;
#endif
    if (!ShouldWarmDeferredPipelines(kIsAndroid, ActiveGPU().present.feature_caps.tier))
    {
        return;
    }
    // Scene lighting and field effects are optional, so these pipelines would otherwise compile
    // during the first gameplay frame that enables them.
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    constexpr std::uint32_t kLightAoSamplers = 4U;
    constexpr std::uint32_t kLightCompositeSamplers = 7U;
    constexpr std::uint32_t kFieldEffectsSamplers = 3U;
    constexpr std::uint32_t kLightCascadeSamplers = 2U;
    constexpr std::uint32_t kModUbos = 2U;
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    (void)EnsurePostPipeline(PostPass(PostSlot::LightScene), kLightSceneSpv, kLightSceneSpvLen,
                             light_fmt, kLightSceneSamplers, kModUbos);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightAo), kLightAoSpv, kLightAoSpvLen,
                             LightAoFormat(), kLightAoSamplers, kModUbos,
                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightComposite), kLightCompositeSpv,
                             kLightCompositeSpvLen, post_fmt, kLightCompositeSamplers, kModUbos);
    (void)EnsurePostPipeline(PostPass(PostSlot::FieldEffects), kFieldEffectsSpv,
                             kFieldEffectsSpvLen, post_fmt, kFieldEffectsSamplers, kModUbos);
    constexpr std::uint32_t kBattleRevealSamplers = 3U;
    (void)EnsurePostPipeline(PostPass(PostSlot::BattleReveal), kBattleRevealSpv,
                             kBattleRevealSpvLen, post_fmt, kBattleRevealSamplers, 1U);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightEven), kLightCascadeSpv, kLightCascadeSpvLen,
                             CascadeFormat(), kLightCascadeSamplers, 1U);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightOdd), kLightCascadeSpv, kLightCascadeSpvLen,
                             CascadeFormat(), kLightCascadeSamplers, 1U);
}

SDL_GPUTexture* CreateFrameTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                     SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
                                     SDL_GPUTextureUsageFlags usage)
{
    auto& res = ActiveGPU().res;
    if (!res.window_claim && res.cmd)
    {
        // Without a swapchain, SDL Vulkan's texture initialization submit may relocate
        // live images. Their writes must already be queued. Reserve the next buffer first
        // so an acquisition failure leaves the current recording intact.
        auto* next = SDL_AcquireGPUCommandBuffer(dev);
        if (next == nullptr)
        {
            return nullptr;
        }
        SubmitCmd();
        res.cmd = next;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = samples;
    return SDL_CreateGPUTexture(dev, &info);
}

unsigned SampleCountMultiplier(SDL_GPUSampleCount samples) noexcept
{
    constexpr unsigned kSamples4 = 4U;
    constexpr unsigned kSamples8 = 8U;
    if (samples == SDL_GPU_SAMPLECOUNT_2)
    {
        return 2U;
    }
    if (samples == SDL_GPU_SAMPLECOUNT_4)
    {
        return kSamples4;
    }
    if (samples == SDL_GPU_SAMPLECOUNT_8)
    {
        return kSamples8;
    }
    return 1U;
}

SDL_GPUSampleCount ResolveMsaaSampleCount() noexcept
{
    const GPUContext& g = ActiveGPU();
    const auto aa = ResolveEffectiveRenderFeatures(
                        {.aa_mode = g.present.aa_mode, .post_aa_mode = g.present.post_aa_mode},
                        g.present.feature_caps)
                        .aa_mode;
    if (!g.res.device || (aa != AntiAliasMode::Msaa2x && aa != AntiAliasMode::Msaa4x))
    {
        return SDL_GPU_SAMPLECOUNT_1;
    }
    SDL_GPUDevice* dev = g.res.device.get();
    constexpr SDL_GPUTextureFormat kFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (aa == AntiAliasMode::Msaa4x &&
        SDL_GPUTextureSupportsSampleCount(dev, kFmt, SDL_GPU_SAMPLECOUNT_4))
    {
        return SDL_GPU_SAMPLECOUNT_4;
    }
    return SDL_GPUTextureSupportsSampleCount(dev, kFmt, SDL_GPU_SAMPLECOUNT_2)
               ? SDL_GPU_SAMPLECOUNT_2
               : SDL_GPU_SAMPLECOUNT_1;
}

bool HasDisplayTarget() noexcept
{
    return static_cast<bool>(ActiveGPU().targets.display_nx) &&
           ActiveGPU().targets.display_nx_scale > 0U;
}

unsigned ActiveRenderScale() noexcept
{
    return HasDisplayTarget() ? ActiveGPU().targets.display_nx_scale : 1U;
}

bool NeedsDisplayTarget(unsigned logical_res) noexcept
{
    const GPUContext& g = ActiveGPU();
    return logical_res > 1U || g.present.aa_mode != AntiAliasMode::Off || g.present.color_24bit ||
           g.present.tex_3d_filter != 0 || g.present.pixel_art_smoothing != 0 ||
           g.present.dither_setting != 0 || g.present.texture_scale > 1;
}

unsigned TargetRenderScaleFor(unsigned logical_res) noexcept
{
    unsigned scale = logical_res;
    if (ActiveGPU().present.aa_mode == AntiAliasMode::Ssaa2x)
    {
        scale = std::min(logical_res * 2U, kMaxInternalRes);
    }
    const unsigned max_dim = static_cast<unsigned>(std::max(kVRAMWidth, WideLogicalWidth()));
    const unsigned tex_limit = EffectiveMaxTextureDim();
    while (scale > 1U && max_dim * scale > tex_limit)
    {
        --scale;
    }
    return scale;
}

namespace
{
struct MsaaShaderSet
{
    GPUShaderHandle psx_vs;
    GPUShaderHandle psx_fs;
    GPUShaderHandle seed_vs;
    GPUShaderHandle seed_fs;
};

bool LoadMsaaShaderSet(MsaaShaderSet& out)
{
    constexpr std::uint32_t kPsxFragSamplers = 3U;
    std::size_t ignored_overrides = 0U;
    std::string error;
    out.psx_vs =
        CreateResolvedShader({"psx.vert", platform::gfx::kPsxVertSpv, platform::gfx::kPsxVertSpvLen,
                              SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             nullptr, ignored_overrides, error);
    out.psx_fs =
        CreateResolvedShader({"psx.frag", platform::gfx::kPsxFragSpv, platform::gfx::kPsxFragSpvLen,
                              SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U},
                             nullptr, ignored_overrides, error);
    out.seed_vs = CreateResolvedShader({"present.vert", platform::gfx::kPresentVertSpv,
                                        platform::gfx::kPresentVertSpvLen,
                                        SDL_GPU_SHADERSTAGE_VERTEX, 0U, 0U},
                                       nullptr, ignored_overrides, error);
    out.seed_fs = CreateResolvedShader({"present.frag", platform::gfx::kPresentFragSpv,
                                        platform::gfx::kPresentFragSpvLen,
                                        SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 2U},
                                       nullptr, ignored_overrides, error);
    if (!out.psx_vs || !out.psx_fs || !out.seed_vs || !out.seed_fs)
    {
        core::Log::Error("psyz", "MSAA shader load failed: {}", error);
        return false;
    }
    return true;
}
} // namespace

bool EnsureMsaaPipelines(SDL_GPUSampleCount samples)
{
    if (!ActiveGPU().res.device || samples == SDL_GPU_SAMPLECOUNT_1)
    {
        return false;
    }
    if (ActiveGPU().res.psx_msaa_pipes[0] && ActiveGPU().res.msaa_seed_pipe &&
        ActiveGPU().res.msaa_pipe_samples == samples)
    {
        return true;
    }
    MsaaShaderSet shaders;
    if (!LoadMsaaShaderSet(shaders))
    {
        return false;
    }
    const bool pipes_ok = CreatePsxPipelineSet(shaders.psx_vs.Get(), shaders.psx_fs.Get(), samples,
                                               ActiveGPU().res.psx_msaa_pipes);
    // Both color samplers precede the read-only multisample texture in fragment set 2.
    const GPUShaderHandle psx_msaa_blend_fs = CreateSpvShader(
        {platform::gfx::kPsxMsaaBlendFragSpv, platform::gfx::kPsxMsaaBlendFragSpvLen,
         SDL_GPU_SHADERSTAGE_FRAGMENT, 2U, 1U, 1U});
    if (psx_msaa_blend_fs)
    {
        ActiveGPU().res.psx_msaa_blend_pipe =
            CreatePsxPipeline(shaders.psx_vs.Get(), psx_msaa_blend_fs.Get(), samples);
    }
    ActiveGPU().res.msaa_seed_pipe = CreateGraphicsPipeline(
        shaders.seed_vs.Get(), shaders.seed_fs.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {}, samples);
    ActiveGPU().res.msaa_pipe_samples =
        (pipes_ok && ActiveGPU().res.msaa_seed_pipe) ? samples : SDL_GPU_SAMPLECOUNT_1;
    return pipes_ok && ActiveGPU().res.msaa_seed_pipe;
}

void ReleaseMsaaPipelines()
{
    for (GPUPipelineHandle& pipe : ActiveGPU().res.psx_msaa_pipes)
    {
        pipe.Reset();
    }
    ActiveGPU().res.psx_msaa_blend_pipe.Reset();
    ActiveGPU().res.msaa_seed_pipe.Reset();
    ActiveGPU().res.msaa_pipe_samples = SDL_GPU_SAMPLECOUNT_1;
}

SDL_GPUTexture* EnsurePostTarget(PostPassResource& slot, unsigned w, unsigned h,
                                 SDL_GPUTextureFormat format)
{
    if (!ActiveGPU().res.device || w == 0U || h == 0U)
    {
        return nullptr;
    }
    if (slot.target && slot.target_w == w && slot.target_h == h && slot.target_format == format)
    {
        return slot.target.Get();
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    slot.target.Reset(dev, CreateFrameTexture2D(dev, w, h, format, SDL_GPU_SAMPLECOUNT_1,
                                                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                                                    SDL_GPU_TEXTUREUSAGE_SAMPLER));
    slot.target_format = slot.target ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    slot.target_w = slot.target ? w : 0U;
    slot.target_h = slot.target ? h : 0U;
    return slot.target.Get();
}

void ReleaseUnusedPostPasses()
{
    const std::array<bool, kPostSlotCount> want = ComputeWantedPostSlots();
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        if (!want[i] && ActiveGPU().res.post_passes[i].target)
        {
            ActiveGPU().res.post_passes[i].ResetTarget();
        }
    }
}

double DetectDisplayRefreshHz()
{
    SDL_DisplayID display_id =
        ActiveGPU().res.window != nullptr ? SDL_GetDisplayForWindow(ActiveGPU().res.window) : 0;
    if (display_id == 0)
    {
        display_id = SDL_GetPrimaryDisplay();
    }
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display_id);
    if (mode != nullptr && mode->refresh_rate > 0.0F)
    {
        return mode->refresh_rate;
    }
    return kDefaultMonitorHz;
}

void ConfigureVSync(double target_fps)
{
    if (ActiveGPU().present.vsync_mode == PSYZ_VSYNC_OFF ||
        ActiveGPU().present.vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        ActiveGPU().present.use_driver_vsync = SetDriverVsync(false, true);
        return;
    }
    ActiveGPU().present.use_driver_vsync = SetDriverVsync(true, false);
    if (!ActiveGPU().present.use_driver_vsync)
    {
        return;
    }
    const double detected = DetectDisplayRefreshHz();
    const bool smooth_high_hz = ActiveGPU().motion_state.motion_interpolation_mode >=
                                    static_cast<int>(MotionInterpolationMode::Smooth) &&
                                target_fps > 0.0 &&
                                detected >= target_fps * (1.0 - kRefreshTolerance);
    const bool keep_handheld_vsync =
        ActiveGPU().present.feature_caps.is_handheld_apu || IsGamescopeOrHandheldSession();
    if (ActiveGPU().present.vsync_mode != PSYZ_VSYNC_ON && !smooth_high_hz &&
        !keep_handheld_vsync && target_fps > 0.0 &&
        std::abs(detected - target_fps) / target_fps > kRefreshTolerance)
    {
        ActiveGPU().present.use_driver_vsync = SetDriverVsync(false, true);
        core::Log::Info(
            "psyz", "display {:.2f} Hz differs from sim target {:.2f} Hz; using software pacing",
            detected, target_fps);
        return;
    }
    core::Log::Info("psyz", "using native {:.2f} Hz driver VSync (sim target {:.2f} Hz)", detected,
                    target_fps);
}

void UpdateTargetFramerate(double fps)
{
    ActiveGPU().present.target_fps = fps;
    ActiveGPU().present.target_frame_us = kMicrosPerSecond / fps;
    ActiveGPU().present.last_frame_time = SDL_GetPerformanceCounter();
    ConfigureVSync(fps);
}

namespace
{
bool CreateWeatherIndexBuffer()
{
    auto& res = ActiveGPU().res;
    if (res.weather_ibuf)
    {
        return true;
    }
    SDL_GPUDevice* dev = res.device.get();
    if (dev == nullptr)
    {
        return false;
    }
    constexpr std::size_t kIndexCount = kMaxWeatherParticles * kIndicesPerWeatherParticle;
    constexpr auto kIndexBytes = static_cast<Uint32>(kIndexCount * sizeof(std::uint16_t));
    const SDL_GPUBufferCreateInfo bi{SDL_GPU_BUFFERUSAGE_INDEX, kIndexBytes, 0U};
    res.weather_ibuf.Reset(dev, SDL_CreateGPUBuffer(dev, &bi));
    const SDL_GPUTransferBufferCreateInfo ti{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kIndexBytes, 0U};
    const GPUTransferBufferHandle xfer(dev, SDL_CreateGPUTransferBuffer(dev, &ti));
    if (!res.weather_ibuf || !xfer)
    {
        res.weather_ibuf.Reset();
        return false;
    }
    auto* mapped = static_cast<std::uint16_t*>(SDL_MapGPUTransferBuffer(dev, xfer.Get(), false));
    if (mapped == nullptr)
    {
        res.weather_ibuf.Reset();
        return false;
    }
    const std::size_t written =
        FillQuadIndices(std::span<std::uint16_t>(mapped, kIndexCount), kMaxWeatherParticles);
    SDL_UnmapGPUTransferBuffer(dev, xfer.Get());
    const auto cmd = AcquireCmd();
    SDL_GPUCopyPass* copy =
        written == kIndexCount && cmd != nullptr ? SDL_BeginGPUCopyPass(cmd) : nullptr;
    if (copy == nullptr)
    {
        res.weather_ibuf.Reset();
        return false;
    }
    const SDL_GPUTransferBufferLocation src{xfer.Get(), 0U};
    const SDL_GPUBufferRegion dst{res.weather_ibuf.Get(), 0U, kIndexBytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SubmitCmdAndWait();
    return true;
}

const char* SdlErrorOrUnknown() noexcept
{
    const char* err = SDL_GetError();
    return (err != nullptr && err[0] != '\0') ? err : "unknown error";
}

bool InitGPUResources(SDL_Window* window, bool headless)
{
    if (!CreateDeviceAndSwapchain(window, headless))
    {
        return false;
    }
    if (!CreateBuffersAndTextures())
    {
        SetHostInitError(
            std::format("Failed to create GPU buffers and textures ({}).", SdlErrorOrUnknown()));
        return false;
    }
    if (!CreateWeatherIndexBuffer())
    {
        SetHostInitError(
            std::format("Failed to create weather index buffer ({}).", SdlErrorOrUnknown()));
        return false;
    }
    if (!CreatePipelines())
    {
        SetHostInitError(
            std::format("Failed to create GPU graphics pipelines ({}).", SdlErrorOrUnknown()));
        return false;
    }
    return true;
}

void ReserveHotBuffers(GPUContext& gpu)
{
    constexpr std::size_t kInitialBatchRuns = 128U;
    constexpr std::size_t kInitialTexRuns = 64U;
    constexpr std::size_t kInitialBattleActorRuns = 32U;
    constexpr std::size_t kInitialUploadBatch = 64U;
    constexpr std::size_t kInitialTexScaleBuckets = 256U;
    gpu.batch.batch_runs.reserve(kInitialBatchRuns);
    gpu.batch.batch_tex_runs.reserve(kInitialTexRuns);
    gpu.batch.battle_actor_runs.reserve(kInitialBattleActorRuns);
    gpu.tex_cache.upload_batch.uploads.reserve(kInitialUploadBatch);
    gpu.tex_cache.tex_scale_cache.reserve(kInitialTexScaleBuckets);
}

} // namespace

bool InitGPUDevice(SDL_Window* window, bool headless)
{
    if (ActiveGPU().res.init_state != DeviceInitState::Uninitialized)
    {
        return ActiveGPU().res.IsReady();
    }
    if (!InitGPUResources(window, headless))
    {
        ActiveGPU().res.init_state = DeviceInitState::Failed;
        return false;
    }
    ReserveHotBuffers(ActiveGPU());
    ActiveGPU().present.perf_freq = SDL_GetPerformanceFrequency();
    ActiveGPU().present.last_frame_time = SDL_GetPerformanceCounter();
    ActiveGPU().present.finish_time = ActiveGPU().present.last_frame_time;
    if (const auto pending = std::exchange(ActiveGPU().present.pending_vsync_mode, std::nullopt))
    {
        ActiveGPU().present.vsync_mode = *pending;
    }
    UpdateTargetFramerate(kNtscFps);
    if (ActiveGPU().present.texture_scale > 1)
    {
        WarmUpscaleComputePipes();
    }
    WarmDeferredPipelines();
    if (auto warm_post = ActiveGPU().post_warm_fn; warm_post != nullptr)
    {
        warm_post();
    }
    ActiveGPU().res.init_state = DeviceInitState::Ready;
    if (ActiveGPU().overlay_hooks != nullptr)
    {
        ActiveGPU().overlay_hooks->OnInit(WindowHandle{ActiveGPU().res.window},
                                          GpuDeviceHandle{ActiveGPU().res.device.get()});
    }
    return true;
}

void ShutdownGPUDevice()
{
    ResetGPUBusy();
    ActiveGPU().textures.reset();
    ActiveGPU().movie.Reset();
    if (ActiveGPU().overlay_hooks != nullptr)
    {
        ActiveGPU().overlay_hooks->OnDestroy();
    }
    if (ActiveGPU().res.device)
    {
        ReleaseGPUResources();
        ActiveGPU().res.window_claim.Reset();
        ActiveGPU().res.device.reset();
    }
    ActiveGPU().res.window = nullptr;
    ActiveGPU().res.init_state = DeviceInitState::Uninitialized;
    ActiveGPU().res.swapchain_acquire_warned = false;
    ActiveGPU().present.applied_present_mode = -1;
    ClearUploadCache();
    ActiveGPU().targets.upload_total = 0U;
    ActiveGPU().targets.upload_skips = 0U;
}

void ResetGPUState()
{
    GPUContext& gpu = ActiveGPU();
    gpu.cur_tpage = 0;
    gpu.present.internal_res = 1U;
    gpu.present.pending_internal_res = 1U;
    gpu.batch.vram_dirty = {0, 0, 0, 0};
    gpu.batch.vram_dirty_tiles.fill(0ULL);
    gpu.batch.batch_sample_tiles.fill(0ULL);
    ClearUploadCache();
}

void GPUNotifyWindowResized(int width, int height)
{
    GPUContext& gpu = ActiveGPU();
    gpu.present.win_w = width;
    gpu.present.win_h = height;
    gpu.present.display_target_dirty = true;
    InvalidatePausedSceneCache();
    if (gpu.present.widescreen.IsDynamic())
    {
        gpu.present.widescreen.dirty = true;
    }
}

namespace
{
std::atomic<std::uint64_t> s_display_config_gen{0U};
} // namespace

void GPUNotifyDisplayChanged()
{
    s_display_config_gen.fetch_add(1U, std::memory_order_release);
    GPUContext& gpu = ActiveGPU();
    gpu.present.display_target_dirty = true;
    InvalidatePausedSceneCache();
    if (gpu.present.widescreen.IsDynamic())
    {
        gpu.present.widescreen.dirty = true;
    }
    if (gpu.res.IsReady())
    {
        gpu.present.pending_vsync_mode = gpu.present.EffectiveVsyncMode();
    }
}

namespace
{
void InvalidateStaleSwapchainPipelines(GPUContext& gpu) noexcept
{
    if (!gpu.res.window_claim || gpu.res.window == nullptr)
    {
        return;
    }
    const SDL_GPUTextureFormat sc_fmt =
        SDL_GetGPUSwapchainTextureFormat(gpu.res.device.get(), gpu.res.window);
    if (sc_fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return;
    }
    for (std::size_t i = 0U; i < kPresentPipelineCacheCount; ++i)
    {
        if (gpu.res.present_pipe_formats[i] != SDL_GPU_TEXTUREFORMAT_INVALID &&
            gpu.res.present_pipe_formats[i] != sc_fmt)
        {
            gpu.res.present_pipes[i].Reset();
            gpu.res.present_pipe_formats[i] = SDL_GPU_TEXTUREFORMAT_INVALID;
        }
    }
    if (gpu.res.weather_pipe_format != SDL_GPU_TEXTUREFORMAT_INVALID &&
        gpu.res.weather_pipe_format != sc_fmt)
    {
        gpu.res.weather_pipe.Reset();
        gpu.res.weather_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    }
}
} // namespace

void GPUNotifyLifecycleEvent(bool entering_background)
{
    auto& gpu = ActiveGPU();
    if (!gpu.res.IsDeviceReady())
    {
        return;
    }
    // OnAppEvent may fire from the Android UI thread; record lifecycle state atomically and defer
    // pipeline invalidation, idle waits, and window queries to the render thread.
    gpu.res.surface_lifecycle.store(entering_background ? SurfaceLifecycleState::Backgrounded
                                                        : SurfaceLifecycleState::ResumePending,
                                    std::memory_order_release);
}

void ConsumePendingSurfaceResume()
{
    auto& gpu = ActiveGPU();
    if (!gpu.res.IsDeviceReady())
    {
        return;
    }
    SurfaceLifecycleState expected = SurfaceLifecycleState::ResumePending;
    if (!gpu.res.surface_lifecycle.compare_exchange_strong(expected, SurfaceLifecycleState::Active,
                                                           std::memory_order_acq_rel,
                                                           std::memory_order_acquire))
    {
        return;
    }
    GPUPrepareForSurfaceChange();
    if (gpu.res.window != nullptr)
    {
        int w = 0;
        int h = 0;
        SDL_GetWindowSizeInPixels(gpu.res.window, &w, &h);
        if (w > 0 && h > 0)
        {
            gpu.present.win_w = w;
            gpu.present.win_h = h;
        }
    }
    gpu.res.swapchain_acquire_warned = false;
    gpu.present.pending_vsync_mode = gpu.present.EffectiveVsyncMode();
    InvalidateStaleSwapchainPipelines(gpu);
}

void GPUPrepareForSurfaceChange()
{
    if (!ActiveGPU().res.IsDeviceReady())
    {
        return;
    }
    Draw_FlushBuffer();
    WaitGPUIdle();
}

void ApplyPendingDisplaySettings()
{
    ApplyPendingHostFullscreen();
    if (!ActiveGPU().res.IsDeviceReady() || !ActiveGPU().present.pending_vsync_mode)
    {
        return;
    }
    GPUPrepareForSurfaceChange();
    ActiveGPU().present.vsync_mode =
        *std::exchange(ActiveGPU().present.pending_vsync_mode, std::nullopt);
    ConfigureVSync(ActiveGPU().present.target_fps);
}

PresentRect DrawableSafeArea(int width, int height) noexcept
{
    const GPUContext& gpu = ActiveGPU();
    const PresentRect full{0, 0, width, height};
    if (gpu.res.window == nullptr)
    {
        return full;
    }
    SDL_Rect safe{};
    int window_w = 0;
    int window_h = 0;
    if (!SDL_GetWindowSize(gpu.res.window, &window_w, &window_h) ||
        !SDL_GetWindowSafeArea(gpu.res.window, &safe))
    {
        return full;
    }
    const PresentRect bounds{safe.x, safe.y, safe.w, safe.h};
    return MapSafeAreaToDrawable(bounds, window_w, window_h, width, height);
}

bool IsWidescreenScene() noexcept
{
    const GPUContext& gpu = ActiveGPU();
    return gpu.present.scene_aspect.IsWidescreen(gpu.present.guest_draw_tick);
}

bool IsOutside(SceneEnvironment region)
{
    return region == SceneWoods || region == SceneRoad || region == SceneDesert ||
           region == SceneOutdoor || region == SceneMap || region == SceneOutdoorBattle;
}

float DayPhaseNorm(const FieldEnvironment& field, const FieldEffects& effects)
{
    if (!IsOutside(field.region) && field.region != SceneWater)
    {
        return -1.0F;
    }
    constexpr int kFastMode = 5;
    constexpr int kSlowMode = 6;
    constexpr int kGoldenMode = 7;
    constexpr int kBlueHourMode = 8;
    constexpr int kOvercastMode = 9;
    constexpr int kBloodMoonMode = 10;
    constexpr float kQuarterTurn = 0.25F;
    constexpr float kGoldenPhase = 0.41F;
    constexpr float kBlueHourPhase = 0.54F;
    constexpr float kNoonPhase = 0.25F;
    constexpr float kNightPhase = 0.75F;
    constexpr std::uint32_t kFastPeriod = 30U * 60U * 5U;
    constexpr std::uint32_t kSlowPeriod = 4U * kFastPeriod;
    if (effects.day_night_cycle <= 0)
    {
        return -1.0F;
    }
    if (effects.day_night_cycle == kGoldenMode)
    {
        return kGoldenPhase;
    }
    if (effects.day_night_cycle == kBlueHourMode)
    {
        return kBlueHourPhase;
    }
    if (effects.day_night_cycle == kOvercastMode)
    {
        return kNoonPhase;
    }
    if (effects.day_night_cycle == kBloodMoonMode)
    {
        return kNightPhase;
    }
    if (effects.day_night_cycle < kFastMode)
    {
        return static_cast<float>(effects.day_night_cycle - 1) * kQuarterTurn;
    }
    const std::uint32_t tick =
        (field.flags & SceneEnvFlagHasClock) != 0U ? field.clock_tick : field.frame;
    const std::uint32_t period = effects.day_night_cycle == kSlowMode ? kSlowPeriod : kFastPeriod;
    return static_cast<float>(tick % period) / static_cast<float>(period);
}

unsigned DayPhase(const FieldEnvironment& field, const FieldEffects& effects)
{
    const float norm = DayPhaseNorm(field, effects);
    if (norm < 0.0F)
    {
        return 0U;
    }
    constexpr unsigned kCycle = 256U;
    return std::min(kCycle - 1U, 1U + static_cast<unsigned>(norm * static_cast<float>(kCycle)));
}

unsigned AtmosphereFlags(const FieldEnvironment& field, const FieldEffects& effects)
{
    constexpr unsigned kWeather = 8U;
    constexpr unsigned kGrade = 11U;
    constexpr unsigned kDetail = 1U << 15U;
    constexpr unsigned kDaylight = 1U << 16U;
    unsigned flags = (static_cast<unsigned>(effects.color_grade) << kGrade) |
                     (effects.scene_detail != 0 ? kDetail : 0U);
    if (IsOutside(field.region) || field.region == SceneWater)
    {
        flags |= (static_cast<unsigned>(effects.weather) << kWeather) |
                 (DayPhaseNorm(field, effects) >= 0.0F ? kDaylight : 0U);
    }
    return flags;
}

unsigned EnvironmentFlags(const FieldEnvironment& field, const FieldEffects& effects)
{
    constexpr unsigned kParticles = 1U << 4U;
    constexpr unsigned kWater = 1U << 6U;
    const bool outside = IsOutside(field.region);
    unsigned flags = AtmosphereFlags(field, effects);
    if (effects.ambient_particles != 0 &&
        ((outside && field.region != SceneMap && field.region != SceneOutdoorBattle) ||
         field.region == SceneMine || field.region == SceneCamp))
    {
        flags |= kParticles;
    }
    if (effects.water_effects != 0 && field.region == SceneWater)
    {
        flags |= kWater;
    }
    return flags == 0 ? 0 : flags | static_cast<unsigned>(field.region);
}

SDL_GPUTextureFormat SelectSceneDepthFormat() noexcept
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    if (dev == nullptr)
    {
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }
    constexpr SDL_GPUTextureUsageFlags kUsage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    // Prefer R16_FLOAT for half bandwidth and reliable MRT pairing with R8G8B8A8_UNORM.
    constexpr std::array<SDL_GPUTextureFormat, 3> kCandidates = {{
        SDL_GPU_TEXTUREFORMAT_R16_FLOAT,
        SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
        SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
    }};
    for (const SDL_GPUTextureFormat fmt : kCandidates)
    {
        if (SDL_GPUTextureSupportsFormat(dev, fmt, SDL_GPU_TEXTURETYPE_2D, kUsage))
        {
            return fmt;
        }
    }
    return SDL_GPU_TEXTUREFORMAT_INVALID;
}

void EnsureLightMaskPipeline(PostPassResource& slot, GPUContext& gpu)
{
    if (slot.pipe)
    {
        return;
    }
    const auto vs =
        CreateSpvShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    gpu.targets.scene_depth_format = SelectSceneDepthFormat();
    gpu.targets.scene_depth_mrt_supported = false;
    if (!vs)
    {
        return;
    }
    if (gpu.targets.scene_depth_format != SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        if (const auto fs_mrt = CreateSpvShader(
                {kLightMaskSpv, kLightMaskSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 2}))
        {
            slot.pipe = CreatePsxPipeline(vs.Get(), fs_mrt.Get(), SDL_GPU_SAMPLECOUNT_1,
                                          PsxBlendMode::Opaque, gpu.targets.scene_depth_format);
            gpu.targets.scene_depth_mrt_supported = static_cast<bool>(slot.pipe);
        }
    }
    if (!slot.pipe)
    {
        if (const auto fs_nomrt = CreateSpvShader({kLightMaskNoDepthSpv, kLightMaskNoDepthSpvLen,
                                                   SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 2}))
        {
            slot.pipe = CreatePsxPipeline(vs.Get(), fs_nomrt.Get());
        }
    }
}

void EnsureClearDepthPipeline(GPUContext& gpu)
{
    if (!gpu.targets.scene_depth_mrt_supported || gpu.res.clear_depth_pipe)
    {
        return;
    }
    const auto cvs =
        CreateSpvShader({kClearVertSpv, kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto cfs =
        CreateSpvShader({kClearFragSpv, kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (cvs && cfs)
    {
        gpu.res.clear_depth_pipe =
            CreateClearPipeline(cvs.Get(), cfs.Get(), gpu.targets.scene_depth_format);
    }
}

void EnsureSimplePsxPassPipeline(PostSlot slot_id, const std::uint8_t* spv, std::size_t len,
                                 Uint32 samplers, Uint32 ubos)
{
    auto& slot = PostPass(slot_id);
    if (slot.pipe)
    {
        return;
    }
    const auto vs =
        CreateSpvShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto fs = CreateSpvShader({spv, len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, ubos});
    if (vs && fs)
    {
        slot.pipe = CreatePsxPipeline(vs.Get(), fs.Get());
    }
}

void PrepareLightPipeline(PostPassResource& slot)
{
    constexpr Uint32 kMaterialNormalSamplers = 3U;
    constexpr Uint32 kMaterialNormalUbos = 1U;
    constexpr Uint32 kBattleActorSamplers = 1U;
    constexpr Uint32 kBattleActorUbos = 2U;
    auto& gpu = ActiveGPU();
    EnsureLightMaskPipeline(slot, gpu);
    EnsureClearDepthPipeline(gpu);
    EnsureSimplePsxPassPipeline(PostSlot::MaterialNormal, kMaterialNormalSpv, kMaterialNormalSpvLen,
                                kMaterialNormalSamplers, kMaterialNormalUbos);
    EnsureSimplePsxPassPipeline(PostSlot::BattleActor, kBattleActorSpv, kBattleActorSpvLen,
                                kBattleActorSamplers, kBattleActorUbos);
}

void ClearLightPages(bool preserve_overlays) noexcept
{
    auto& gpu = ActiveGPU();
    for (auto& page : gpu.present.pages)
    {
        if (preserve_overlays)
        {
            page.ClearLightAndReveal();
            page.material_normal = page.light_sources = false;
        }
        else
        {
            page.Reset();
        }
    }
    gpu.present.pending_world_env.reset();
    ClearBattleImpactPulses();
    gpu.present.cam_delta_valid = false;
}

SDL_GPUColorTargetBlendState PsxLayerBlendState(std::size_t mode) noexcept
{
    SDL_GPUColorTargetBlendState state{};
    state.enable_blend = true;
    state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    constexpr std::size_t kLayerBlendSubMode = 3U;
    if (mode == 0U)
    {
        state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    }
    else if (mode == 1U)
    {
        state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    }
    else if (mode == kLayerBlendSubMode)
    {
        state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        state.color_blend_op = SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
        state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    }
    else
    {
        state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    }
    return state;
}

bool EnsureLayerPipelines()
{
    auto& res = ActiveGPU().res;
    if (!res.device)
    {
        return false;
    }
    if (res.psx_layer_pipes[0])
    {
        return true;
    }
    const auto vs =
        CreateSpvShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto fs = CreateSpvShader(
        {kPsxLayerFragSpv, kPsxLayerFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 2});
    if (!vs || !fs)
    {
        return false;
    }
    static constexpr std::array<SDL_GPUVertexAttribute, 7> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GPUVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GPUVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GPUVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GPUVertex, u_min))},
        {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
         static_cast<Uint32>(offsetof(GPUVertex, projected))},
    }};
    const SDL_GPUTextureFormat layer_fmt = LinearLightFormat();
    for (std::size_t i = 0; i < res.psx_layer_pipes.size(); ++i)
    {
        res.psx_layer_pipes[i] = CreateGraphicsPipeline(
            vs.Get(), fs.Get(), layer_fmt, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex),
            kAttribs, SDL_GPU_SAMPLECOUNT_1, PsxLayerBlendState(i));
        if (!res.psx_layer_pipes[i])
        {
            for (auto& pipe : res.psx_layer_pipes)
            {
                pipe.Reset();
            }
            return false;
        }
    }
    return true;
}

void EnsureWeatherVertexBuffers(GPUDeviceResources& res)
{
    constexpr auto kWeatherBufBytes = static_cast<Uint32>(
        kMaxWeatherParticles * kVerticesPerWeatherParticle * sizeof(WeatherParticleVertex));
    if (!res.weather_vbuf)
    {
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = kWeatherBufBytes;
        res.weather_vbuf =
            GPUBufferHandle{res.device.get(), SDL_CreateGPUBuffer(res.device.get(), &bi)};
    }
    if (!res.weather_vtx_transfer)
    {
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = kWeatherBufBytes;
        res.weather_vtx_transfer = GPUTransferBufferHandle{
            res.device.get(), SDL_CreateGPUTransferBuffer(res.device.get(), &ti)};
    }
}

bool EnsureWeatherPipeline(SDL_GPUTextureFormat target_fmt)
{
    auto& res = ActiveGPU().res;
    if (!res.device)
    {
        return false;
    }
    if (res.weather_pipe && res.weather_pipe_format == target_fmt && res.weather_vbuf &&
        res.weather_ibuf && res.weather_vtx_transfer)
    {
        return true;
    }
    const auto vs = CreateSpvShader(
        {kWeatherParticleVertSpv, kWeatherParticleVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto fs = CreateSpvShader(
        {kWeatherParticleFragSpv, kWeatherParticleFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (!vs || !fs)
    {
        return false;
    }
    static constexpr std::array<SDL_GPUVertexAttribute, 4> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
         static_cast<Uint32>(offsetof(WeatherParticleVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
         static_cast<Uint32>(offsetof(WeatherParticleVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
         static_cast<Uint32>(offsetof(WeatherParticleVertex, r))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
         static_cast<Uint32>(offsetof(WeatherParticleVertex, kind))},
    }};
    SDL_GPUColorTargetBlendState blend{};
    blend.enable_blend = true;
    blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
    blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    res.weather_pipe = CreateGraphicsPipeline(
        vs.Get(), fs.Get(), target_fmt, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        sizeof(WeatherParticleVertex), kAttribs, SDL_GPU_SAMPLECOUNT_1, blend);
    res.weather_pipe_format = res.weather_pipe ? target_fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    EnsureWeatherVertexBuffers(res);
    return res.weather_pipe && res.weather_vbuf && res.weather_ibuf && res.weather_vtx_transfer;
}

bool ClearLayerTargetPage(PostSlot slot, unsigned width, unsigned height, FrameCommands cmd)
{
    auto* target = EnsurePostTarget(PostPass(slot), width, height, LinearLightFormat());
    if (!target)
    {
        return false;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = target;
    color.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    const ScopedRenderPass pass(cmd, &color, 1, nullptr);
    return true;
}

void ReleaseLightMaskDstIfWidthChanged(unsigned width) noexcept
{
    auto& targets = ActiveGPU().targets;
    if (targets.light_mask_dst && targets.light_mask_dst_w != width)
    {
        targets.light_mask_dst.Reset();
        targets.light_mask_dst_w = 0U;
    }
    if (targets.material_normal_dst && targets.material_normal_dst_w != width)
    {
        targets.material_normal_dst.Reset();
        targets.material_normal_dst_w = 0U;
    }
    if (targets.battle_actor_dst && targets.battle_actor_dst_w != width)
    {
        targets.battle_actor_dst.Reset();
        targets.battle_actor_dst_w = 0U;
    }
    if (targets.scene_depth_dst && targets.scene_depth_dst_w != width)
    {
        targets.scene_depth_dst.Reset();
        targets.scene_depth_dst_w = 0U;
    }
}

bool ClearSceneDepthPage(PostSlot slot, unsigned width, const SDL_Rect& clear)
{
    auto& gpu = ActiveGPU();
    // Both PS1 pages share one attachment. A full-target fallback would erase the visible page.
    if (!gpu.targets.scene_depth_mrt_supported || !gpu.res.clear_depth_pipe ||
        gpu.targets.scene_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return false;
    }
    auto* target =
        EnsurePostTarget(PostPass(slot), width, kWideBaseHeight, gpu.targets.scene_depth_format);
    return target && FillTargetRectWithPipe(target, width, kWideBaseHeight, clear, 0, 0, 0,
                                            gpu.res.clear_depth_pipe.Get());
}

void ClearPostPage(PostSlot slot, unsigned width, const SDL_Rect& clear)
{
    if (auto* target = EnsurePostTarget(PostPass(slot), width, kWideBaseHeight))
    {
        FillTargetRect(target, width, kWideBaseHeight, clear, 0, 0, 0);
    }
}

void ClearAuxLightPages(GPUContext& gpu, std::size_t index, unsigned width, const SDL_Rect& clear,
                        const FieldEnvironment& environment, bool midpoint)
{
    auto& page = gpu.present.pages[index];
    const bool battle_reveal =
        gpu.present.BattleRevealEnabled() && IsBattleRegion(environment.region);
    const bool need_depth = gpu.LightingEnabled() || battle_reveal;
    page.scene_depth = need_depth && ClearSceneDepthPage(PostSlot::SceneDepth, width, clear);
    page.scene_depth_midpoint =
        need_depth && midpoint && ClearSceneDepthPage(PostSlot::SceneDepthMidpoint, width, clear);
    if (battle_reveal)
    {
        ClearPostPage(PostSlot::BattleActor, width, clear);
        if (midpoint)
        {
            ClearPostPage(PostSlot::BattleActorMidpoint, width, clear);
        }
    }
    if (midpoint && need_depth)
    {
        ClearPostPage(PostSlot::LightMidpoint, width, clear);
    }
}

bool IsLuminousExteriorArea(std::uint16_t area_id) noexcept
{
    constexpr std::array<std::uint16_t, 10> kAreas = {42U,  48U,  76U,  82U,  138U,
                                                      139U, 143U, 145U, 188U, 190U};
    return std::ranges::find(kAreas, area_id) != kAreas.end();
}

bool HasApplicableSceneLightSources(const FieldEnvironment& env) noexcept
{
    if ((env.flags & SceneEnvFlagChrysm) != 0U)
    {
        return true;
    }
    switch (env.region)
    {
    case SceneCamp:
    case SceneMine:
    case SceneBattle:
    case SceneOutdoorBattle:
    case SceneDefault:
        return true;
    case SceneMap:
    case SceneRoad:
    case SceneWater:
    case SceneDesert:
        return false;
    default:
        return IsLuminousExteriorArea(env.area_id);
    }
}

void BeginLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    const auto width = static_cast<unsigned>(WideLogicalWidth());
    auto& slot = PostPass(PostSlot::LightMask);
    if (!slot.target || slot.target_w != width)
    {
        ClearLightPages();
        ReleaseLightMaskDstIfWidthChanged(width);
    }
    PrepareLightPipeline(slot);
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const int page = gpu.batch.scissor.y / kPageHeight;
    const auto index = static_cast<std::size_t>(page);
    const SDL_Rect clear{0, page * kPageHeight, WideLogicalWidth(), kPageHeight};
    auto& page_state = gpu.present.pages[index];
    page_state.light = false;
    page_state.light_tick.reset();
    if (!slot.pipe || !EnsurePostTarget(slot, width, kWideBaseHeight))
    {
        return;
    }
    FillTargetRect(slot.target.Get(), width, kWideBaseHeight, clear, 0, 0, 0);
    const RadianceLightMode rad_mode = gpu.present.LightMode();
    const bool has_sources =
        rad_mode == RadianceLightMode::AllLighting ||
        (rad_mode == RadianceLightMode::Curated && HasApplicableSceneLightSources(environment));
    page_state.BeginLight(environment, has_sources, CurrentVideoTick());
    ClearAuxLightPages(gpu, index, width, clear, environment, gpu.motion_state.motion.rendering);
}

void ActivateWorldLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto index = static_cast<std::size_t>(gpu.batch.scissor.y / kPageHeight);
    const bool want_light_page =
        gpu.SceneEffectsEnabled() || gpu.present.PostNeedsDepth() || gpu.present.TerrainAa() ||
        EnvironmentFlags(environment, gpu.present.field_effects) != 0U ||
        gpu.present.render_overrides_any ||
        (gpu.present.BattleRevealEnabled() && IsBattleRegion(environment.region));
    if (!want_light_page)
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        gpu.present.pages[index].ClearLightAndReveal();
        return;
    }
    gpu.present.scene_layer = psx::SceneLayer::World;
    BeginLightPage(environment);
}

namespace
{
void ClearInactiveLightPageIfNewTick(GPUContext& gpu) noexcept
{
    if (!IsFullWidthMainDisplayScissor(gpu.batch.scissor))
    {
        return;
    }
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto index = static_cast<std::size_t>(gpu.batch.scissor.y / kPageHeight);
    const std::uint64_t tick = CurrentVideoTick();
    if (gpu.present.pages[index].light_tick != tick)
    {
        gpu.present.pages[index].ClearLightAndReveal();
    }
}
}

void SetSceneLayerNow(psx::SceneLayer layer, FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    gpu.motion_state.motion.in_overlay_layer = (layer == psx::SceneLayer::Overlay);
    const bool reveal_transition =
        gpu.present.BattleRevealActiveFor(environment.region) ||
        (gpu.present.scene_layer != psx::SceneLayer::Inactive && gpu.present.BattleRevealEnabled());
    if ((!gpu.LightingEnabled() && !reveal_transition) || !gpu.res.device)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.pending_world_env.reset();
    if (layer == psx::SceneLayer::Overlay)
    {
        if (gpu.present.scene_layer == psx::SceneLayer::World)
        {
            gpu.present.scene_layer = layer;
        }
        return;
    }
    gpu.present.scene_layer = psx::SceneLayer::Inactive;
    if (gpu.display_rgb24)
    {
        ClearLightPages();
        return;
    }
    if (layer != psx::SceneLayer::World)
    {
        // Only clear the target page on a new tick; secondary DrawOTags and offscreen scissors
        // preserve the rendered light mask and the other double-buffer page.
        ClearInactiveLightPageIfNewTick(gpu);
        return;
    }
    if (!IsMainDisplayScissor(gpu.batch.scissor) || gpu.batch.scissor.h > kWideBaseHeight / 2)
    {
        // Defer BeginLightPage until an in-OT DR_AREA / PutDrawEnv binds a main display page.
        gpu.present.pending_world_env = environment;
        return;
    }
    ActivateWorldLightPage(environment);
}

void SetDrawBucketNow(psx::DrawBucket bucket)
{
    auto& gpu = ActiveGPU();
    const psx::DrawBucket prev = gpu.present.draw_bucket;
    if (prev == bucket)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.draw_bucket = bucket;
    const bool is_world_bucket = bucket != psx::DrawBucket::Unknown &&
                                 bucket != psx::DrawBucket::GameUI &&
                                 bucket != psx::DrawBucket::TopFade;
    if (((prev == psx::DrawBucket::Unknown && is_world_bucket) ||
         bucket == psx::DrawBucket::Backdrop) &&
        IsMainDisplayScissor(gpu.batch.scissor))
    {
        const auto page = DisplayPageIndex(gpu.batch.scissor.y);
        gpu.present.pages[page].ClearOverlayLayers();
    }
}

void SetViewportClipNow(bool enabled)
{
    if (ActiveGPU().batch.clip_to_viewport == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().batch.clip_to_viewport = enabled;
}

namespace
{
[[nodiscard]] std::optional<int> ComputeDesiredWidescreenExtraCols(const GPUContext& gpu, int win_w,
                                                                   int win_h) noexcept
{
    const float base_aspect =
        ResolveBaseDisplayAspect(gpu.present.present_aspect_mode, gpu.disp_horiz,
                                 gpu.present.disp_v_lines, gpu.present.display_pal);
    const auto& ws = gpu.present.widescreen;
    if (ws.IsAuto())
    {
        if (gpu.res.headless_mode || win_w <= 0 || win_h <= 0)
        {
            return 0;
        }
        const PresentRect safe = DrawableSafeArea(win_w, win_h);
        return ResolveWidescreenLayout(
                   {
                       .mode = kWidescreenModeAuto,
                       .drawable_w = win_w,
                       .drawable_h = win_h,
                       .safe_area = safe,
                       .base_aspect = base_aspect,
                       .pixel_aspect_ratio = 1.0F,
                       .integer_scale = (gpu.present.present_aspect_mode == AspectMode::Integer),
                       .base_height = std::max(1, gpu.disp_h),
                   })
            .extra_cols;
    }
    if (ws.IsPreset())
    {
        return ResolveWidescreenPresetExtraCols(ws.preset_or_cols, base_aspect);
    }
    if (ws.kind == GPUPresentConfig::WidescreenModeKind::ManualCols)
    {
        return ws.preset_or_cols;
    }
    return 0;
}
} // namespace

void ApplyPendingWidescreen()
{
    GPUContext& gpu = ActiveGPU();
    if (!gpu.present.widescreen.dirty)
    {
        return;
    }
    gpu.present.widescreen.dirty = false;
    if (gpu.present.widescreen.IsAuto() && !gpu.res.headless_mode && gpu.res.window != nullptr)
    {
        int px_w = 0;
        int px_h = 0;
        if (SDL_GetWindowSizeInPixels(gpu.res.window, &px_w, &px_h) && px_w > 0 && px_h > 0)
        {
            gpu.present.win_w = px_w;
            gpu.present.win_h = px_h;
        }
    }
    if (const auto desired =
            ComputeDesiredWidescreenExtraCols(gpu, gpu.present.win_w, gpu.present.win_h))
    {
        SetWidescreenExtraCols(*desired);
    }
}

void SyncLiveWidescreenForSwapchain(int sc_w, int sc_h)
{
    GPUContext& gpu = ActiveGPU();
    if (sc_w > 0 && sc_h > 0 && (gpu.present.win_w != sc_w || gpu.present.win_h != sc_h))
    {
        gpu.present.win_w = sc_w;
        gpu.present.win_h = sc_h;
        gpu.present.display_target_dirty = true;
        if (gpu.present.widescreen.IsDynamic())
        {
            gpu.present.widescreen.dirty = true;
        }
    }
    if (!gpu.present.widescreen.dirty && !gpu.present.widescreen.IsDynamic())
    {
        return;
    }
    const auto desired = ComputeDesiredWidescreenExtraCols(gpu, sc_w, sc_h);
    if (!desired)
    {
        return;
    }
    const int clamped_desired = core::Clamp(*desired, 0, psx::kMaxWidescreenExtraCols);
    const int next_render_extra = ComputeRenderExtraCols(
        clamped_desired, gpu.present.scene_aspect.keep_overscan, SoftwareRendering());
    if (next_render_extra == psx::WidescreenHostExtraCols() &&
        clamped_desired != gpu.present.present_widescreen_extra_cols)
    {
        gpu.present.widescreen.dirty = false;
        SetWidescreenExtraCols(clamped_desired);
    }
}

void ApplyDisplayPendingChanges()
{
    if (!ActiveGPU().res.device && !InitPlatform())
    {
        return;
    }
    ApplyPendingInternalRes();
    if (ActiveGPU().present.cur_disp_w != ActiveGPU().disp_w ||
        ActiveGPU().present.cur_disp_h != ActiveGPU().disp_h)
    {
        ActiveGPU().present.cur_disp_w = ActiveGPU().disp_w;
        ActiveGPU().present.cur_disp_h = ActiveGPU().disp_h;
    }
}

}

namespace
{
constexpr int kDitherOnMode = 2;
constexpr int kVsyncOffMode = 1;
constexpr int kVsyncOnMode = 2;
constexpr int kVsyncLimitlessMode = 3;
}

using namespace platform::gfx::detail;

void SetOverlayHooks(IOverlayHooks* hooks)
{
    ActiveGPU().overlay_hooks = hooks;
    if (hooks != nullptr && ActiveGPU().res.device)
    {
        hooks->OnInit(WindowHandle{ActiveGPU().res.window},
                      GpuDeviceHandle{ActiveGPU().res.device.get()});
    }
}

void SetInternalResolution(std::uint32_t scale)
{
    PsxBackend_VideoSetInternalResolution(scale);
}

std::uint32_t GetInternalResolution()
{
    return PsxBackend_VideoGetInternalResolution();
}

void SetAspectMode(int mode)
{
    constexpr int kMaxAspectMode = static_cast<int>(AspectMode::Stretch);
    const auto next = static_cast<AspectMode>(core::Clamp(mode, 0, kMaxAspectMode));
    GPUContext& gpu = ActiveGPU();
    if (gpu.present.present_aspect_mode == next)
    {
        return;
    }
    gpu.present.present_aspect_mode = next;
    gpu.present.display_target_dirty = true;
    InvalidatePausedSceneCache();
    if (gpu.present.widescreen.IsDynamic())
    {
        gpu.present.widescreen.dirty = true;
    }
}

WidescreenLayout DetectWidescreenLayout(int drawable_w, int drawable_h, PresentRect safe_area,
                                        float base_aspect, float pixel_aspect_ratio) noexcept
{
    return ResolveWidescreenLayout({
        .mode = kWidescreenModeAuto,
        .drawable_w = drawable_w,
        .drawable_h = drawable_h,
        .safe_area = safe_area,
        .base_aspect = base_aspect,
        .pixel_aspect_ratio = pixel_aspect_ratio,
    });
}

int ResolveWidescreenExtraCols(int width, int height, float base_aspect) noexcept
{
    return ResolveWidescreenLayout({
                                       .mode = kWidescreenModeAuto,
                                       .drawable_w = width,
                                       .drawable_h = height,
                                       .safe_area = {0, 0, width, height},
                                       .base_aspect = base_aspect,
                                       .pixel_aspect_ratio = 1.0F,
                                   })
        .extra_cols;
}

void SetWidescreenMode(int extra_cols, bool automatic)
{
    GPUContext& gpu = ActiveGPU();
    using Kind = GPUPresentConfig::WidescreenModeKind;
    gpu.present.widescreen = {
        .kind = automatic ? Kind::Auto : (extra_cols > 0 ? Kind::ManualCols : Kind::Off),
        .preset_or_cols = automatic ? 0 : extra_cols,
        .dirty = true,
    };
    InvalidatePausedSceneCache();
}

void SetWidescreenPresetMode(int mode)
{
    GPUContext& gpu = ActiveGPU();
    using Kind = GPUPresentConfig::WidescreenModeKind;
    gpu.present.widescreen = {
        .kind = mode == kWidescreenModeAuto
                    ? Kind::Auto
                    : (mode == kWidescreenModeOff ? Kind::Off : Kind::Preset),
        .preset_or_cols = (mode == kWidescreenModeAuto || mode == kWidescreenModeOff) ? 0 : mode,
        .dirty = true,
    };
    InvalidatePausedSceneCache();
}

void SetWidescreenExtraCols(int extra_cols)
{
    GPUContext& gpu = ActiveGPU();
    const int prev_present_extra = gpu.present.present_widescreen_extra_cols;
    gpu.present.present_widescreen_extra_cols =
        core::Clamp(extra_cols, 0, psx::kMaxWidescreenExtraCols);
    psx::SetWidescreenVisibleExtraCols(gpu.present.present_widescreen_extra_cols);
    const bool present_changed = prev_present_extra != gpu.present.present_widescreen_extra_cols;
    int render_extra =
        ComputeRenderExtraCols(gpu.present.present_widescreen_extra_cols,
                               gpu.present.scene_aspect.keep_overscan, SoftwareRendering());
    if (psx::WidescreenHostExtraCols() == render_extra)
    {
        if (present_changed)
        {
            gpu.present.display_target_dirty = true;
            SetActiveVisualViewportWidth(WidePresentActive() ? EffectiveDisplayWidth()
                                                             : kWideBaseWidth);
            InvalidatePausedSceneCache();
        }
        return;
    }
    Draw_FlushBuffer();
    RetireWideTargets();
    psx::SetWidescreenHostExtraCols(render_extra);
    SetActiveVisualViewportWidth(WidePresentActive() ? EffectiveDisplayWidth() : kWideBaseWidth);
    ActiveGPU().present.display_target_dirty = true;
    InvalidatePausedSceneCache();
    ApplyPendingInternalRes();
}

int GetWidescreenExtraCols()
{
    return ActiveGPU().present.present_widescreen_extra_cols;
}

void KeepWidescreenOverscan(bool enabled)
{
    ActiveGPU().present.scene_aspect.SetKeepOverscan(enabled);
    SetWidescreenExtraCols(GetWidescreenExtraCols());
}

void MarkWidescreenWorld(std::uint64_t vblank)
{
    ActiveGPU().present.scene_aspect.OnWorldLease(vblank);
}

void SetPresentLinearFilter(bool linear)
{
    ActiveGPU().present.present_linear = linear;
    InvalidatePausedSceneCache();
}

void SetOutputFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kOutputFilterMax);
    if (ActiveGPU().present.present_shader == clamped)
    {
        return;
    }
    ActiveGPU().present.present_shader = clamped;
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetPresentShader(int preset)
{
    SetOutputFilter(preset);
}

void SetPostAaMode(int mode)
{
    const auto next = static_cast<PostAaMode>(core::Clamp(mode, 0, kPostAaModeMax));
    if (ActiveGPU().present.post_aa_mode == next)
    {
        return;
    }
    auto& gpu = ActiveGPU();
    const bool needed_depth = gpu.present.PostNeedsDepth();
    const bool needed_mask = gpu.present.TerrainAa();
    gpu.present.post_aa_mode = next;
    if (needed_depth != gpu.present.PostNeedsDepth() || needed_mask != gpu.present.TerrainAa())
    {
        gpu.motion_state.replay_dirty = true;
    }
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetDisplayEffect(int mode)
{
    const auto next = static_cast<DisplayEffect>(core::Clamp(mode, 0, kDisplayEffectMax));
    if (ActiveGPU().present.display_effect == next)
    {
        return;
    }
    ActiveGPU().present.display_effect = next;
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetFieldEffects(FieldEffects effects)
{
    effects.ambient_particles = ClampFxLevel(effects.ambient_particles, kMaxEffectIntensity);
    effects.water_effects = ClampFxLevel(effects.water_effects, kMaxEffectIntensity);
    effects.scene_detail = ClampFxLevel(effects.scene_detail, kMaxEffectIntensity);
    effects.depth_fog = ClampFxLevel(effects.depth_fog, kMaxEffectIntensity);
    effects.surface_sheen = ClampFxLevel(effects.surface_sheen, kMaxEffectIntensity);
    effects.spell_particles = ClampFxLevel(effects.spell_particles, kMaxEffectIntensity);
    effects.combat_particles = ClampFxLevel(effects.combat_particles, kMaxEffectIntensity);
    effects.status_aura_fx = ClampFxLevel(effects.status_aura_fx, kMaxEffectIntensity);
    auto& gpu = ActiveGPU();
    if (gpu.present.field_effects == effects)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.field_effects = effects;
    InvalidatePausedSceneCache();
    SyncVisualFxFieldControls(effects);
    gpu.present.scene_fade.Reset();
    gpu.motion_state.replay_dirty = true;
    if (!gpu.LightingEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        ClearLightPages(true);
    }
    ReleaseUnusedPostPasses();
}

void SetPostEffects(PostEffects effects)
{
    constexpr int kMaxCasPercent = 100;
    auto& gpu = ActiveGPU();
    effects.bloom = ClampFxLevel(effects.bloom, kMaxEffectIntensity);
    effects.depth_of_field = ClampFxLevel(effects.depth_of_field, kMaxEffectIntensity);
    effects.cas_sharpness = core::Clamp(effects.cas_sharpness, 0, kMaxCasPercent);
    if (gpu.present.post_effects == effects)
    {
        return;
    }
    const bool depth_changed =
        (gpu.present.post_effects.depth_of_field != 0) != (effects.depth_of_field != 0);
    gpu.present.post_effects = effects;
    InvalidatePausedSceneCache();
    if (depth_changed)
    {
        gpu.motion_state.replay_dirty = true;
    }
    ReleaseUnusedPostPasses();
}

GpuFeatureCapabilities QueryGpuFeatureCapabilities() noexcept
{
    return ActiveGPU().present.feature_caps;
}

void SetHdrConfig(const HdrConfig& config) noexcept
{
    auto& gpu = ActiveGPU();
    HdrConfig clamped = config;
    clamped.peak_nits = ClampHdrPeakNits(clamped.peak_nits);
    clamped.paper_white_nits = ClampHdrPaperWhiteNits(clamped.paper_white_nits);
    if (gpu.present.hdr == clamped)
    {
        return;
    }
    if (gpu.present.light_controls.diorama_details && clamped.tonemap != gpu.present.hdr.tonemap)
    {
        gpu.motion_state.replay_dirty = true;
    }
    gpu.present.hdr = clamped;
    InvalidatePausedSceneCache();
    gpu.present.applied_swapchain_composition = -1;
    if (clamped.mode == HdrMode::Off)
    {
        gpu.present.active_hdr_mode = HdrSwapchainMode::Sdr;
    }
    if (gpu.res.device && gpu.res.window_claim && gpu.res.window != nullptr)
    {
        ConfigureVSync(gpu.present.target_fps);
    }
}

HdrConfig GetHdrConfig() noexcept
{
    return ActiveGPU().present.hdr;
}

HdrSwapchainMode GetActiveHdrSwapchainMode() noexcept
{
    return ActiveGPU().present.active_hdr_mode;
}

namespace
{
LightControls ClampLightControls(LightControls controls)
{
    controls.ambient_occlusion = ClampFxLevel(controls.ambient_occlusion, kMaxLightingQuality);
    controls.rim_lighting = ClampFxLevel(controls.rim_lighting, kMaxEffectIntensity);
    controls.contact_shadows = ClampFxLevel(controls.contact_shadows, kMaxEffectIntensity);
    controls.pbr_micro_relief = ClampFxLevel(controls.pbr_micro_relief, kMaxEffectIntensity);
    controls.spell_impact_fx = ClampFxLevel(controls.spell_impact_fx, kMaxEffectIntensity);
    controls.pbr_shading = ClampFxLevel(controls.pbr_shading, kMaxEffectIntensity);
    controls.battle_modern_fx = ClampFxLevel(controls.battle_modern_fx, kMaxEffectIntensity);
    controls.experimental_pbr_mode =
        ClampFxLevel(controls.experimental_pbr_mode, kMaxEffectIntensity);
    controls.experimental_shadow_mode =
        ClampFxLevel(controls.experimental_shadow_mode, kMaxEffectIntensity);
    controls.experimental_spell_aura_mode =
        ClampFxLevel(controls.experimental_spell_aura_mode, kMaxEffectIntensity);
    return controls;
}
} // namespace

void SetSceneLighting(int radiance, int shadows, LightControls controls)
{
    auto& gpu = ActiveGPU();
    radiance = core::Clamp(radiance, 0, kMaxLightingQuality);
    shadows = core::Clamp(shadows, 0, kMaxLightingQuality);
    controls = ClampLightControls(controls);
    if (gpu.present.radiance_cascades == radiance && gpu.present.soft_shadows == shadows &&
        gpu.present.light_controls == controls)
    {
        return;
    }
    Draw_FlushBuffer();
    const bool was_lighting = gpu.LightingEnabled();
    const bool was_scene_fx = gpu.SceneEffectsEnabled();
    const bool changed_details =
        gpu.present.light_controls.diorama_details != controls.diorama_details;
    const bool changed_motion =
        gpu.present.light_controls.reduced_motion != controls.reduced_motion;
    gpu.present.radiance_cascades = radiance;
    gpu.present.soft_shadows = shadows;
    gpu.present.light_controls = controls;
    if (changed_details && (!NeedsSceneTarget() || SceneTargetAllocationFailed(gpu)))
    {
        RetireWideTargets();
        ApplyPendingInternalRes();
    }
    InvalidatePausedSceneCache();
    SyncVisualFxLightControls(controls);
    gpu.present.scene_fade.Reset();
    if (changed_details || changed_motion || was_lighting != gpu.LightingEnabled() ||
        was_scene_fx != gpu.SceneEffectsEnabled())
    {
        gpu.motion_state.replay_dirty = true;
    }
    if (!gpu.LightingEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        ClearLightPages(true);
    }
    ReleaseUnusedPostPasses();
}

void SetTexturePolicy(int mode)
{
    const auto next = static_cast<TexturePolicy>(core::Clamp(mode, 0, kTexturePolicyMax));
    if (ActiveGPU().present.texture_policy == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.texture_policy = next;
    ActiveGPU().motion_state.replay_dirty = true;
}

void SetPostFilter(int mode)
{
    constexpr std::array<std::pair<PostAaMode, DisplayEffect>, 10> kLegacyMap = {{
        {PostAaMode::None, DisplayEffect::None},
        {PostAaMode::Fxaa, DisplayEffect::None},
        {PostAaMode::None, DisplayEffect::Crt},
        {PostAaMode::Fxaa, DisplayEffect::Crt},
        {PostAaMode::Smaa, DisplayEffect::None},
        {PostAaMode::None, DisplayEffect::CrtHeavy},
        {PostAaMode::None, DisplayEffect::Ntsc},
        {PostAaMode::None, DisplayEffect::Lcd},
        {PostAaMode::Smaa, DisplayEffect::Crt},
        {PostAaMode::Smaa, DisplayEffect::CrtHeavy},
    }};
    const int clamped = core::Clamp(mode, 0, kPostFilterMax);
    const auto next = static_cast<PostFilter>(clamped);
    const auto [aa, eff] = kLegacyMap[static_cast<std::size_t>(clamped)];
    ActiveGPU().present.post_filter = next;
    SetPostAaMode(static_cast<int>(aa));
    SetDisplayEffect(static_cast<int>(eff));
}

void SetDitherMode(int mode)
{
    const int clamped = core::Clamp(mode, 0, kDitherModeMax);
    const bool next_force = (clamped == kDitherOnMode);
    if (clamped == ActiveGPU().present.dither_setting &&
        next_force == ActiveGPU().present.dither_force_on)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.dither_setting = clamped;
    ActiveGPU().present.dither_force_on = next_force;
    ActiveGPU().motion_state.replay_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

void SetColor24Bit(bool enabled)
{
    if (ActiveGPU().present.color_24bit == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.color_24bit = enabled;
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetChromaSmoothing(bool enabled)
{
    if (ActiveGPU().present.chroma_smooth == enabled)
    {
        return;
    }
    ActiveGPU().present.chroma_smooth = enabled;
    InvalidatePausedSceneCache();
    ReleaseUnusedPostPasses();
}

void SetAntiAliasMode(int mode)
{
    const auto next = static_cast<AntiAliasMode>(core::Clamp(mode, 0, kAntiAliasModeMax));
    if (ActiveGPU().present.aa_mode == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.aa_mode = next;
    ActiveGPU().motion_state.replay_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

int GetAntiAliasMode()
{
    return static_cast<int>(ActiveGPU().present.aa_mode);
}

void SetTextureFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kTextureFilterMax);
    if (ActiveGPU().present.tex_3d_filter == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.tex_3d_filter = clamped;
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetTexture3DFilter(int mode)
{
    SetTextureFilter(mode);
}

void SetPixelArtSmoothing(int level)
{
    const int clamped = ClampFxLevel(level, kMaxEffectIntensity);
    if (ActiveGPU().present.pixel_art_smoothing == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGPU().present.pixel_art_smoothing = clamped;
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetTextureSource(std::unique_ptr<ITextureSource> source)
{
    auto& gpu = ActiveGPU();
    if (gpu.res.IsReady())
    {
        Draw_FlushBuffer();
        // Albedo, normals and ORM share a key that does not identify their provider.
        if (!gpu.tex_cache.tex_scale_cache.empty())
        {
            ReleaseTexScaleCache();
        }
        gpu.motion_state.replay_dirty = true;
    }
    gpu.textures = std::move(source);
}

void SetTextureModPacks(std::span<const std::filesystem::path> packs)
{
    auto& gpu = ActiveGPU();
    if (gpu.textures && gpu.textures->SetModPacks(packs))
    {
        ReleaseTexScaleCache();
        gpu.motion_state.replay_dirty = true;
    }
}

void SetMovieSource(std::unique_ptr<IMovieSource> source)
{
    ActiveGPU().movie.Arm(std::move(source));
}

void SetGpuDebugEnabled(bool enabled) noexcept
{
    detail::s_gpu_debug_override.store(enabled ? 1 : 0, std::memory_order_relaxed);
}

void SetTextureScale(int scale)
{
    const int normalized = NormalizeTextureScale(scale);
    if (ActiveGPU().present.texture_scale == normalized)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGPU().present.texture_scale = normalized;
    ActiveGPU().tex_cache.tex_scale_hits = 0U;
    ActiveGPU().tex_cache.tex_scale_misses = 0U;
    ActiveGPU().tex_cache.tex_scale_evictions = 0U;
    ActiveGPU().tex_cache.tex_scale_upload_us = 0.0;
    if (normalized > 0)
    {
        (void)EnsureRgb24Shadow();
    }
    else if (!ActiveGPU().display_rgb24)
    {
        ReleaseRgb24Shadow();
    }
    ActiveGPU().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

int GetTextureScale()
{
    return ActiveGPU().present.texture_scale;
}

void SetTextureScaleAlgo(int algo)
{
    const int clamped = core::Clamp(algo, 0, kTextureScaleAlgoMax);
    if (ActiveGPU().present.texture_scale_algo == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGPU().present.texture_scale_algo = clamped;
    ActiveGPU().motion_state.replay_dirty = true;
    ActiveGPU().tex_cache.tex_scale_hits = 0U;
    ActiveGPU().tex_cache.tex_scale_misses = 0U;
    ActiveGPU().tex_cache.tex_scale_evictions = 0U;
    ActiveGPU().tex_cache.tex_scale_upload_us = 0.0;
}

int GetTextureScaleAlgo()
{
    return ActiveGPU().present.texture_scale_algo;
}

void SetTextureScaleCacheBudgetBytes(std::uint64_t budget_bytes)
{
    constexpr std::uint64_t kMinBudgetBytes = 64ULL * 1024ULL;
    ActiveGPU().tex_cache.tex_scale_budget_bytes = std::max(budget_bytes, kMinBudgetBytes);
    if (ActiveGPU().tex_cache.tex_scale_cache_bytes > ActiveGPU().tex_cache.tex_scale_budget_bytes)
    {
        ReleaseTexScaleCache();
    }
}

std::uint64_t GetTextureScaleCacheBudgetBytes()
{
    return ActiveGPU().tex_cache.tex_scale_budget_bytes;
}

void SetMotionInterpolationMode(int mode)
{
    const int clamped = core::Clamp(mode, 0, kMotionInterpolationModeMax);
    auto& gpu = ActiveGPU();
    const int prev = gpu.motion_state.motion_interpolation_mode;
    if (clamped != prev)
    {
        ResetFieldMotion();
        gpu.motion_state.motion_interpolation_mode = clamped;
        constexpr int kSmoothMode = static_cast<int>(MotionInterpolationMode::Smooth);
        if ((prev >= kSmoothMode) != (clamped >= kSmoothMode) &&
            gpu.present.vsync_mode == PSYZ_VSYNC_AUTO && gpu.res.IsDeviceReady())
        {
            gpu.present.pending_vsync_mode = PSYZ_VSYNC_AUTO;
        }
        ReleaseUnusedPostPasses();
    }
}

void SetMotionInterpolation(bool enabled)
{
    SetMotionInterpolationMode(enabled ? static_cast<int>(MotionInterpolationMode::Standard)
                                       : static_cast<int>(MotionInterpolationMode::Off));
}

int MotionInterpolationModeValue() noexcept
{
    return ActiveGPU().motion_state.motion_interpolation_mode;
}

bool MotionInterpolationEnabled() noexcept
{
    return ActiveGPU().motion_state.motion_interpolation_mode > 0;
}

void SetMotionInterpolationAlpha(float vblank_alpha, bool fractional_present) noexcept
{
    auto& motion = ActiveGPU().motion_state.motion;
    motion.pending_alpha = core::Clamp(vblank_alpha, 0.0F, 1.0F);
    motion.fractional_present = fractional_present;
}

float MotionInterpolationAlphaValue() noexcept
{
    return ActiveGPU().motion_state.motion.pending_alpha;
}

double DisplayRefreshHz() noexcept
{
    return DetectDisplayRefreshHz();
}

std::uint64_t DisplayConfigGeneration() noexcept
{
    return platform::gfx::detail::s_display_config_gen.load(std::memory_order_acquire);
}

void SetGPURebuildCallback(void (*fn)(void*) noexcept, void* user) noexcept
{
    ActiveGPU().gpu_rebuild_fn = fn;
    ActiveGPU().gpu_rebuild_user = user;
}

void QueueFieldMotion(std::uint64_t vblank, bool continuous, const psx::FieldCameraSnapshot* camera)
{
    if (MotionInterpolationEnabled())
    {
        auto& motion = ActiveGPU().motion_state.motion;
        static const bool s_trace = []
        {
            const char* value = core::GetEnv("ENHANCED_CAMERA_TRACE");
            return value != nullptr && std::string_view(value) == "1";
        }();
        if (s_trace)
        {
            const auto named = [](const FieldMotion::Surface& surface)
            { return surface.name != 0U; };
            const auto loose = [](const FieldMotion::Surface& surface)
            { return surface.name != 0U && !surface.matched; };
            core::Log::Info("motion",
                            "draw={} page={} tracking={} rendering={} tracked={} matched={} "
                            "moved={} unmatched={} named={} unmatched_named={} anchors={} "
                            "next_continuous={} epoch={}",
                            motion.draw_tick, motion.page, motion.tracking, motion.rendering,
                            motion.tracked, motion.matched, motion.moved, motion.previous.remaining,
                            std::ranges::count_if(motion.current.surfaces, named),
                            std::ranges::count_if(motion.previous.surfaces, loose),
                            motion.current.anchors.size(), continuous,
                            camera != nullptr ? camera->epoch : 0U);
        }
        motion.queued_tick = vblank + 2U;
        motion.queued_continuous = continuous;
        motion.queued_camera = camera != nullptr ? *camera : psx::FieldCameraSnapshot{};
    }
}

void ResetFieldMotion()
{
    const float pending_alpha = ActiveGPU().motion_state.motion.pending_alpha;
    const bool fractional_present = ActiveGPU().motion_state.motion.fractional_present;
    ActiveGPU().motion_state.motion = {};
    ActiveGPU().motion_state.motion.pending_alpha = pending_alpha;
    ActiveGPU().motion_state.motion.fractional_present = fractional_present;
}

void SetFlashReduction(bool enabled)
{
    SetVisualFxFlashReduction(enabled);
    auto& gpu = ActiveGPU();
    if (gpu.present.flash_reduction == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.flash_reduction = enabled;
    InvalidatePausedSceneCache();
    gpu.motion_state.replay_dirty = true;
    if (!enabled)
    {
        gpu.present.frame_flash_peak = 0.0F;
        gpu.present.flash_damp_alpha = 0.0F;
    }
}

void SetScreenShakeOffset(float dx_norm, float dy_norm) noexcept
{
    ActiveGPU().present.shake_dx = dx_norm;
    ActiveGPU().present.shake_dy = dy_norm;
}

std::pair<float, float> GetScreenShakeOffset() noexcept
{
    return {ActiveGPU().present.shake_dx, ActiveGPU().present.shake_dy};
}

float GetFlashDampAlpha()
{
    return ActiveGPU().present.flash_damp_alpha;
}

DisplayViewport GetDisplayViewport()
{
    return BuildDisplayViewport(ActiveGPU());
}

psx::FrameInfo GetFrameInfo()
{
    return ActiveGPU().Frame();
}

const char* GetGPUDriverName()
{
    if (!ActiveGPU().res.device)
    {
        return "none";
    }
    const char* name = SDL_GetGPUDeviceDriver(ActiveGPU().res.device.get());
    return name != nullptr ? name : "unknown";
}

ShaderReloadResult ReloadShaders()
{
    using namespace platform::gfx::detail;
    const std::filesystem::path dir = ShaderOverrideDirectory();
    CompiledShaderCache compiled_cache;
    std::size_t validated_count = 0U;
    std::string error;
    if (!dir.empty() &&
        !ValidateShaderOverrideDirectory(dir, validated_count, &compiled_cache, error))
    {
        return {.ok = false, .reloaded_count = 0U, .error = std::move(error)};
    }
    if (!ActiveGPU().res.IsDeviceReady())
    {
        BumpShaderReloadGeneration();
        return {.ok = true, .reloaded_count = validated_count, .error = {}};
    }
    CorePipelinesCandidate candidate;
    if (!BuildCorePipelines(candidate, &compiled_cache, error))
    {
        return {.ok = false, .reloaded_count = 0U, .error = std::move(error)};
    }
    WaitGPUIdle();
    ActiveGPU().res.psx_pipes = std::move(candidate.psx_pipes);
    ActiveGPU().res.clear_pipe = std::move(candidate.clear_pipe);
    ResetLazyPipelinesAfterReload();
    ActiveGPU().motion_state.replay_dirty = true;
    BumpShaderReloadGeneration();
    const std::size_t count =
        dir.empty() ? kCoreShaderCount : std::max(candidate.override_count, validated_count);
    return {.ok = true, .reloaded_count = count, .error = {}};
}

void SetVsyncMode(int mode)
{
    if (mode == kVsyncOffMode)
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_OFF);
    }
    else if (mode == kVsyncOnMode)
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_ON);
    }
    else if (mode == kVsyncLimitlessMode)
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_LIMITLESS);
    }
    else
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_AUTO);
    }
}

void SetDebugShowVRAM(bool show)
{
    if (ActiveGPU().present.debug_show_vram == show)
    {
        return;
    }
    ActiveGPU().present.debug_show_vram = show;
    if (show && !HasDisplayTarget())
    {
        ActiveGPU().present.display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

namespace
{
template <typename EnumT>
constexpr EnumT SafeEnum(int raw, EnumT lo, EnumT hi, EnumT fallback) noexcept
{
    return (raw >= static_cast<int>(lo) && raw <= static_cast<int>(hi)) ? static_cast<EnumT>(raw)
                                                                        : fallback;
}

VsyncMode ResolveSnapshotVsyncMode(int pending) noexcept
{
    if (pending == PSYZ_VSYNC_OFF)
    {
        return VsyncMode::Off;
    }
    if (pending == PSYZ_VSYNC_ON)
    {
        return VsyncMode::On;
    }
    if (pending == PSYZ_VSYNC_LIMITLESS)
    {
        return VsyncMode::Limitless;
    }
    return VsyncMode::Auto;
}
} // namespace

VideoConfigSnapshot GetVideoConfigSnapshot() noexcept
{
    const GPUContext& g = ActiveGPU();
    return VideoConfigSnapshot{
        .internal_res = g.present.pending_internal_res,
        .aspect_mode = g.present.present_aspect_mode,
        .output_filter = SafeEnum(g.present.present_shader, OutputFilter::SharpBilinear,
                                  OutputFilter::PixelArtSmooth, OutputFilter::Nearest),
        .post_filter = g.present.post_filter,
        .post_aa_mode = g.present.post_aa_mode,
        .display_effect = g.present.display_effect,
        .radiance_cascades = g.present.radiance_cascades,
        .soft_shadows = g.present.soft_shadows,
        .light_intensity = g.present.light_controls.light_intensity,
        .light_reach = g.present.light_controls.light_reach,
        .shadow_strength = g.present.light_controls.shadow_strength,
        .ambient_occlusion = g.present.light_controls.ambient_occlusion,
        .rim_lighting = g.present.light_controls.rim_lighting,
        .ambient_particles = g.present.field_effects.ambient_particles,
        .water_effects = g.present.field_effects.water_effects,
        .day_night_cycle = g.present.field_effects.day_night_cycle,
        .weather = g.present.field_effects.weather,
        .color_grade = g.present.field_effects.color_grade,
        .scene_detail = g.present.field_effects.scene_detail,
        .tex_3d_filter = SafeEnum(g.present.tex_3d_filter, TextureFilter::Nearest,
                                  TextureFilter::PixelArtSmooth, TextureFilter::Nearest),
        .texture_policy = g.present.texture_policy,
        .dither_mode = SafeEnum(g.present.dither_setting, DitherMode::Auto, DitherMode::Deband,
                                DitherMode::Auto),
        .color_24bit = g.present.color_24bit,
        .chroma_smooth = g.present.chroma_smooth,
        .aa_mode = g.present.aa_mode,
        .tex_scale_algo = TextureScaleAlgo::Mmpx,
        .present_linear = g.present.present_linear,
        .flash_reduction = g.present.flash_reduction,
        .pbr_shading = g.present.light_controls.pbr_shading,
        .combat_particles = g.present.field_effects.combat_particles,
        .status_aura_fx = g.present.field_effects.status_aura_fx,
        .battle_modern_fx = g.present.light_controls.battle_modern_fx,
        .experimental_pbr_mode = g.present.light_controls.experimental_pbr_mode,
        .experimental_shadow_mode = g.present.light_controls.experimental_shadow_mode,
        .experimental_spell_aura_mode = g.present.light_controls.experimental_spell_aura_mode,
        .pixel_art_smoothing = g.present.pixel_art_smoothing,
        .vsync_mode = ResolveSnapshotVsyncMode(g.present.EffectiveVsyncMode()),
    };
}

namespace
{

std::uint64_t ComputeGPUMemoryBytes() noexcept
{
    constexpr std::uint64_t kRgbaBytes = 4ULL;
    const auto add_tex = [](const GPUTextureHandle& tex, unsigned w, unsigned h,
                            unsigned mult = 1U) -> std::uint64_t
    {
        return tex ? (static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * kRgbaBytes *
                      static_cast<std::uint64_t>(mult))
                   : 0ULL;
    };
    const auto& gpu = ActiveGPU();
    std::uint64_t bytes = psx::kCanonicalVRAMBytes;
    bytes += add_tex(gpu.targets.vram_1x, kVRAMWidth, kVRAMHeight);
    bytes += add_tex(gpu.targets.vram_sample, kVRAMWidth, kVRAMHeight);
    const unsigned disp_w = static_cast<unsigned>(kVRAMWidth) * gpu.targets.display_nx_scale;
    const unsigned disp_h = static_cast<unsigned>(kVRAMHeight) * gpu.targets.display_nx_scale;
    bytes += add_tex(gpu.targets.display_nx, disp_w, disp_h);
    bytes += add_tex(gpu.targets.dst_nx, disp_w, disp_h);
    bytes += add_tex(gpu.targets.msaa_target, disp_w, disp_h,
                     SampleCountMultiplier(gpu.targets.msaa_samples));
    bytes += add_tex(gpu.targets.wide_target, gpu.targets.wide_target_w, gpu.targets.wide_target_h);
    bytes += add_tex(gpu.targets.wide_dst, gpu.targets.wide_target_w, gpu.targets.wide_target_h);
    bytes += add_tex(gpu.targets.wide_msaa_target, gpu.targets.wide_target_w,
                     gpu.targets.wide_target_h, SampleCountMultiplier(gpu.targets.msaa_samples));
    const unsigned motion_w = gpu.motion_state.motion.width * gpu.motion_state.motion.scale;
    const unsigned motion_h = kWideBaseHeight * gpu.motion_state.motion.scale;
    bytes += add_tex(gpu.motion_state.motion.target, motion_w, motion_h);
    bytes += add_tex(gpu.motion_state.motion.dst, motion_w, motion_h);
    bytes += add_tex(gpu.motion_state.motion.msaa_target, motion_w, motion_h,
                     SampleCountMultiplier(gpu.motion_state.motion.samples));
    bytes += add_tex(gpu.targets.present_tex, gpu.targets.present_tex_w, gpu.targets.present_tex_h);
    bytes += add_tex(gpu.targets.rgb24_tex, gpu.targets.rgb24_tex_w, gpu.targets.rgb24_tex_h);
    bytes += add_tex(gpu.targets.composite_tex, gpu.targets.composite_tex_w,
                     gpu.targets.composite_tex_h);
    for (const PostPassResource& slot : gpu.res.post_passes)
    {
        const unsigned fmt_mult =
            slot.target_format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT ? 2U : 1U;
        bytes += add_tex(slot.target, slot.target_w, slot.target_h, fmt_mult);
    }
    if (gpu.res.vbuf)
    {
        bytes += static_cast<std::uint64_t>(kVbufRingBytes) + kIbufRingBytes;
    }
    bytes += gpu.res.upload_transfer ? kVRAMBytes : 0ULL;
    bytes += gpu.res.download_transfer ? kVRAMBytes : 0ULL;
    bytes += gpu.tex_cache.tex_scale_cache_bytes;
    bytes += gpu.tex_cache.tex_scale_transfer
                 ? static_cast<std::uint64_t>(gpu.tex_cache.tex_scale_transfer_bytes)
                 : 0ULL;
    return bytes;
}

}

VideoStats GetVideoStats()
{
    const auto& gpu = ActiveGPU();
    VideoStats out{};
    out.frame_time_ms = gpu.present.stats.last_frame_time_us / kMicrosPerMs;
    out.draw_time_ms = gpu.present.stats.last_draw_time_us / kMicrosPerMs;
    out.fps = out.frame_time_ms > 0.0 ? (kMsPerSecond / out.frame_time_ms) : 0.0;
    out.internal_res = gpu.present.internal_res;
    out.gpu_batches = gpu.present.last_batches;
    out.gpu_triangles = gpu.present.last_triangles;
    out.gpu_hazard_flushes = gpu.present.last_hazard_flushes;
    out.vram_used_bytes = ComputeGPUMemoryBytes();
    out.vram_upload_total = gpu.targets.upload_total;
    out.vram_upload_skips = gpu.targets.upload_skips;
    out.tex_scale_cache_hits = gpu.tex_cache.tex_scale_hits;
    out.tex_scale_cache_misses = gpu.tex_cache.tex_scale_misses;
    out.tex_scale_evictions = gpu.tex_cache.tex_scale_evictions;
    out.tex_scale_cache_bytes = gpu.tex_cache.tex_scale_cache_bytes;
    out.tex_scale_upload_us = gpu.tex_cache.tex_scale_upload_us;
    out.driver_vsync = gpu.present.stats.using_driver_vsync;
    out.display_on = gpu.disp_on;
    return out;
}

FrameVideoStats GetFrameVideoStats() noexcept
{
    const auto& gpu = ActiveGPU();
    return FrameVideoStats{
        .draw_time_ms = gpu.present.stats.last_draw_time_us / kMicrosPerMs,
        .gpu_batches = gpu.present.last_batches,
        .gpu_triangles = gpu.present.last_triangles,
        .gpu_hazard_flushes = gpu.present.last_hazard_flushes,
    };
}

bool IsDriverVsyncActive() noexcept
{
    return ActiveGPU().present.stats.using_driver_vsync;
}

void ClearTargetsForSoftReset()
{
    if (!ActiveGPU().res.IsReady() || !ActiveGPU().targets.vram_1x)
    {
        return;
    }
    const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
    FillTargetRect(ActiveGPU().targets.vram_1x.Get(), kVRAMWidth, kVRAMHeight, full, 0, 0, 0);
    MarkVRAMDirty(full);
    ClearAllHwBlendDepth();
    if (HasDisplayTarget())
    {
        const unsigned rs = ActiveRenderScale();
        const SDL_Rect scaled = ScaleRect(full, rs);
        FillTargetRect(ActiveGPU().targets.display_nx.Get(), kVRAMWidth * rs, kVRAMHeight * rs,
                       scaled, 0, 0, 0);
        ActiveGPU().targets.msaa_dirty_rect = scaled;
        ActiveGPU().targets.msaa_needs_resolve = false;
    }
    if (ActiveGPU().targets.wide_target)
    {
        const SDL_Rect wide{0, 0, static_cast<int>(ActiveGPU().targets.wide_target_w),
                            static_cast<int>(ActiveGPU().targets.wide_target_h)};
        FillTargetRect(ActiveGPU().targets.wide_target.Get(), ActiveGPU().targets.wide_target_w,
                       ActiveGPU().targets.wide_target_h, wide, 0, 0, 0);
        ActiveGPU().targets.wide_msaa_dirty_rect = wide;
        ActiveGPU().targets.wide_msaa_needs_resolve = false;
    }
}

void ResetGPUForSoftReset()
{
    auto& gpu = ActiveGPU();
    const bool prev_rgb24 = gpu.display_rgb24;
    gpu.motion_state.frame_replay.Clear();
    Draw_Reset();
    gpu.present.scene_aspect.Reset();
    gpu.present.last_src_w = gpu.present.last_src_h = 0.0F;
    gpu.present.guest_draw_tick = 0;
    gpu.movie.Reset();
    ClearUploadCache();
    ReleaseTexScaleCache();
    gpu.disp_on = false;
    gpu.display_rgb24 = false;
    gpu.targets.rgb24_dirty = true;
    TransitionDisplayColorMode(gpu, prev_rgb24);
    SyncVramShadowNeed(gpu);
    gpu.draw_offset_x = 0;
    gpu.draw_offset_y = 0;
    gpu.area_start_x = 0;
    gpu.area_start_y = 0;
    gpu.area_end_x = kVRAMWidth - 1;
    gpu.area_end_y = kVRAMHeight - 1;
    gpu.batch.scissor = {0, 0, kVRAMWidth, kVRAMHeight};
    ClearTargetsForSoftReset();
}

void Sdl3VideoBackend::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void Sdl3VideoBackend::Reset()
{
    ActiveGPU().motion_state.frame_replay.Clear();
    Draw_Reset();
}

void Sdl3VideoBackend::HardReset()
{
    ResetGPUForSoftReset();
}

void Sdl3VideoBackend::DisplayEnable(bool on)
{
    Draw_DisplayEnable(on ? 1U : 0U);
}

void Sdl3VideoBackend::DisplayArea(unsigned int x, unsigned int y)
{
    ActiveGPU().motion_state.frame_replay.BeginDisplayFrame();
    ActiveGPU().motion_state.replay_dirty = false;
    Draw_DisplayArea(x, y);
}

void Sdl3VideoBackend::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayHorizontalRange(start, end);
}

void Sdl3VideoBackend::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayVerticalRange(start, end);
}

void Sdl3VideoBackend::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    Draw_SetDisplayMode(&mode);
}

void Sdl3VideoBackend::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    ActiveGPU().motion_state.frame_replay.Record(TexpageCommand{mode});
    Draw_SetTexpageMode(&mode);
}

void Sdl3VideoBackend::SetTextureWindow(unsigned int mask_x, unsigned int mask_y,
                                        unsigned int off_x, unsigned int off_y)
{
    ActiveGPU().motion_state.frame_replay.Record(
        TextureWindowCommand{mask_x, mask_y, off_x, off_y});
    Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void Sdl3VideoBackend::SetSceneLayer(psx::SceneLayer layer, FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    if (gpu.present.scene_aspect.OnSceneLayer(environment.flags, layer, gpu.display_rgb24,
                                              CurrentVideoTick()))
    {
        gpu.present.display_target_dirty = true;
    }
    // Always record scene layers so paused-overlay replay works when toggling lighting ON from Off.
    gpu.motion_state.replay_world_layer = (layer == psx::SceneLayer::World);
    gpu.motion_state.frame_replay.Record(SceneLayerCommand{layer, environment});
    const bool reveal_transition =
        gpu.present.BattleRevealActiveFor(environment.region) ||
        (gpu.present.scene_layer != psx::SceneLayer::Inactive && gpu.present.BattleRevealEnabled());
    if (gpu.LightingEnabled() || reveal_transition)
    {
        SetSceneLayerNow(layer, environment);
    }
}

void Sdl3VideoBackend::SetDrawBucket(psx::DrawBucket bucket)
{
    ActiveGPU().motion_state.frame_replay.Record(DrawBucketCommand{bucket});
    SetDrawBucketNow(bucket);
}

void Sdl3VideoBackend::SetViewportClip(bool enabled)
{
    ActiveGPU().motion_state.frame_replay.Record(ViewportClipCommand{enabled});
    SetViewportClipNow(enabled);
}

void Sdl3VideoBackend::SetAreaStart(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(AreaStartCommand{x, y});
    Draw_SetAreaStart(x, y);
}

void Sdl3VideoBackend::SetAreaEnd(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(AreaEndCommand{x, y});
    Draw_SetAreaEnd(x, y);
}

void Sdl3VideoBackend::SetOffset(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(OffsetCommand{x, y});
    Draw_SetOffset(x, y);
}

void Sdl3VideoBackend::SetMask(int set_mask, int check_mask)
{
    ActiveGPU().motion_state.frame_replay.Record(MaskCommand{set_mask, check_mask});
    Draw_SetMask(set_mask, check_mask);
}

void Sdl3VideoBackend::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                                  std::uint8_t b)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    ActiveGPU().motion_state.frame_replay.Record(ClearCommand{rect, r, g, b});
    Draw_ClearImage(&rect, r, g, b);
}

void Sdl3VideoBackend::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    if (pixels != nullptr && rect.w > 0 && rect.h > 0)
    {
        const std::uint64_t pixel_count =
            static_cast<std::uint64_t>(rect.w) * static_cast<std::uint64_t>(rect.h);
        constexpr std::uint64_t kMaxVramPixels =
            static_cast<std::uint64_t>(kVRAMWidth) * static_cast<std::uint64_t>(kVRAMHeight);
        if (pixel_count <= kMaxVramPixels)
        {
            if (const auto* src_pixels = ResolveLoadImageSource(pixels); src_pixels != nullptr)
            {
                ActiveGPU().motion_state.frame_replay.RecordLoadImage(
                    rect, std::span(src_pixels, static_cast<std::size_t>(pixel_count)));
            }
        }
    }
    Draw_LoadImage(&rect, pixels);
}

void Sdl3VideoBackend::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    Draw_StoreImage(&rect, pixels);
}

void Sdl3VideoBackend::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    ActiveGPU().motion_state.frame_replay.Record(MoveCommand{rect, dst_x, dst_y});
    Draw_MoveImage(&rect, dst_x, dst_y);
}

int Sdl3VideoBackend::PushPrim(const std::uint32_t* packets, int max_len)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    auto owner = ResolvePrimitiveOwner(packets);
    if (owner.anchored && ActiveGPU().textures)
    {
        owner.offset = ActiveGPU().textures->SpriteOffsetFor(packets);
    }
    ActiveGPU().motion_state.motion.owner = owner;
    // Item labels are tagged by packet address. A paused redraw copies the packet
    // and can enable replacements even if the original frame used native sprites.
    constexpr unsigned kShadedSprite8 = 0x74U;
    constexpr int kSpriteWords = 3;
    const std::uint16_t item_key =
        packets && max_len >= kSpriteWords && (packets[0] >> kTopByteShift) == kShadedSprite8
            ? psx::ItemIconKey(packets)
            : 0U;
    const int consumed = Draw_PushPrim(packets, max_len, item_key);
    if (consumed > 0)
    {
        ActiveGPU().motion_state.frame_replay.Record(
            PrimCommand{.anchor_y = owner.anchor_y,
                        .anchored = owner.anchored,
                        .raised = owner.raised,
                        .battle_role = owner.battle_role,
                        .offset = owner.offset,
                        .item_key = item_key},
            std::span(packets, static_cast<std::size_t>(std::min(consumed, max_len))));
    }
    return consumed;
}

void Sdl3VideoBackend::FlushBuffer()
{
    Draw_FlushBuffer();
}

int Sdl3VideoBackend::ExequeSync()
{
    return Draw_ExequeSync();
}

psx::FrameInfo Sdl3VideoBackend::GetFrameInfo() const
{
    return platform::gfx::GetFrameInfo();
}

bool Sdl3VideoBackend::CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out)
{
    return CaptureVRAMAndGPUSnapshot(vram_out, gpu_out);
}

bool Sdl3VideoBackend::RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in)
{
    return RestoreVRAMAndGPUSnapshot(vram_in, gpu_in);
}

Sdl3VideoBackend& DefaultVideo() noexcept
{
    static Sdl3VideoBackend s_video;
    SetTouchOverlayFactory(&MakeTouchOverlay);
    return s_video;
}

void SetSustainedAuraCallback(SustainedAuraCallback fn) noexcept
{
    platform::gfx::detail::ActiveGPU().present.sustained_aura_cb = fn;
}

} // namespace platform::gfx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace platform::gfx;
    using namespace platform::gfx::detail;

    unsigned PsxBackend_VideoGetInternalResolution(void)
    {
        return ActiveGPU().present.internal_res;
    }

    int PsxBackend_VideoSetInternalResolution(unsigned multiplier)
    {
        if (multiplier > PSYZ_INTERNAL_RES_MAX)
        {
            return -1;
        }
        ActiveGPU().present.pending_internal_res = multiplier;
        return 0;
    }

    int PsxBackend_VideoSetVsyncMode(PsyzVsyncMode mode)
    {
        if (mode == ActiveGPU().present.EffectiveVsyncMode())
        {
            return 0;
        }
        ActiveGPU().present.pending_vsync_mode = mode;
        return 0;
    }

    PsyzVsyncMode PsxBackend_VideoGetVsyncMode(void)
    {
        return ActiveGPU().present.EffectiveVsyncMode();
    }
}
// NOLINTEND(readability-identifier-naming)
