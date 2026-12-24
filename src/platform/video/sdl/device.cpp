#include "console/backend.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "base/log.h"
#include "base/math.h"
#include "base/os.h"
#include "internal.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/hdr_color.h"
#include "platform/video/quad_geometry.h"
#include "platform/video/sdl/vulkan_device.h"
#include "platform/video/shader_hot_reload.h"
#include "platform/video/shaders/psx_spv.h"
#include "platform/video/video.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"
#include "platform/video/widescreen.h"
#include "platform/window/host.h"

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

namespace platform
{
namespace gfx::detail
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
};

GPUShaderHandle CreateSpvShader(const SpvShaderDesc& desc)
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    SDL_GPUShader* shader = CreateSpvShaderRaw(dev, desc.spv, desc.spv_len, desc.stage,
                                               desc.samplers, desc.uniform_buffers);
    return shader != nullptr ? GPUShaderHandle{dev, shader} : GPUShaderHandle{};
}

SDL_GPUColorTargetBlendState PsxBlendStateFor(PsxBlendMode mode) noexcept
{
    SDL_GPUColorTargetBlendState state{};
    if (mode == PsxBlendMode::Opaque || mode == PsxBlendMode::Software)
    {
        return state;
    }
    state.enable_blend = true;
    state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    state.dst_color_blendfactor =
        (mode == PsxBlendMode::HwAddTex) ? SDL_GPU_BLENDFACTOR_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE;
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

GPUPipelineHandle CreatePresentPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                        SDL_GPUTextureFormat format,
                                        SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1)
{
    return CreateGraphicsPipeline(vs, fs, format, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {},
                                  sample_count);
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
        CreateResolvedShader({"psx.vert", platform::kPsxVertSpv, platform::kPsxVertSpvLen,
                              SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             cache, overrides, error_out);
    const GPUShaderHandle psx_fs =
        CreateResolvedShader({"psx.frag", platform::kPsxFragSpv, platform::kPsxFragSpvLen,
                              SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U},
                             cache, overrides, error_out);
    const GPUShaderHandle clr_vs =
        CreateResolvedShader({"clear.vert", platform::kClearVertSpv, platform::kClearVertSpvLen,
                              SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             cache, overrides, error_out);
    const GPUShaderHandle clr_fs =
        CreateResolvedShader({"clear.frag", platform::kClearFragSpv, platform::kClearFragSpvLen,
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

bool DriverContainsInsensitive(std::string_view driver, std::string_view needle) noexcept
{
    auto to_lower = [](char c) noexcept -> unsigned char
    {
        const auto uc = static_cast<unsigned char>(c);
        return (uc >= 'A' && uc <= 'Z') ? static_cast<unsigned char>(uc + ('a' - 'A')) : uc;
    };
    const auto found = std::ranges::search(driver, needle, [to_lower](char a, char b) noexcept
                                           { return to_lower(a) == to_lower(b); });
    return !found.empty();
}
} // namespace

GpuFeatureTier ClassifyGpuTier(const GpuFeatureCapabilities& caps) noexcept
{
    if (caps.is_constrained_driver)
    {
        return GpuFeatureTier::Basic;
    }
    if (caps.is_software)
    {
        // Keep software/headless Vulkan at Standard so conformance tests cover all shaders.
        return GpuFeatureTier::Standard;
    }
    if (caps.supports_scene_depth_mrt && caps.supports_hdr_float && caps.supports_compute)
    {
        return caps.supports_msaa_4x ? GpuFeatureTier::Ultra : GpuFeatureTier::High;
    }
    return GpuFeatureTier::Standard;
}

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
    caps.is_constrained_driver = DriverContainsInsensitive(caps.driver, "gles") ||
                                 DriverContainsInsensitive(caps.driver, "opengl") ||
                                 DriverContainsInsensitive(caps.driver, "webgl") ||
                                 DriverContainsInsensitive(caps.driver, "emscripten");
    caps.is_software = headless || DriverContainsInsensitive(caps.driver, "llvmpipe") ||
                       DriverContainsInsensitive(caps.driver, "lavapipe") ||
                       DriverContainsInsensitive(caps.driver, "swiftshader");
    constexpr SDL_GPUTextureUsageFlags kColorSampler =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    constexpr SDL_GPUTextureUsageFlags kComputeSampler =
        SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    caps.supports_hdr_float = SDL_GPUTextureSupportsFormat(
        dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTURETYPE_2D, kColorSampler);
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
    caps.tier = ClassifyGpuTier(caps);
    return caps;
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const char* debug_env = core::GetEnv("PLATFORM_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    VulkanDeviceProfile negotiated{};
    ActiveGPU().res.device.reset(platform::CreateVulkanGpuDevice(debug_mode, &negotiated));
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

    if (SDL_ClaimWindowForGPUDevice(ActiveGPU().res.device.get(), ActiveGPU().res.window))
    {
        ActiveGPU().res.window_claim.Reset(ActiveGPU().res.device.get(), ActiveGPU().res.window);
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

}

GPUContext& ActiveGPU()
{
    return s_active_gpu;
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (ActiveGPU().res.cmd == nullptr && ActiveGPU().res.device)
    {
        ActiveGPU().res.cmd = SDL_AcquireGPUCommandBuffer(ActiveGPU().res.device.get());
        if (ActiveGPU().res.cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return ActiveGPU().res.cmd;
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
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    GPUFenceHandle& fence = ActiveGPU().res.frame_fences[ActiveGPU().res.frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().res.cmd));
    ResetSubmittedCmd();
    ActiveGPU().res.frame_fence_idx = (ActiveGPU().res.frame_fence_idx + 1) % kMaxFramesInFlight;
}

namespace
{
SDL_GPUGraphicsPipeline*
EnsureCachedFullscreenPipeline(GPUPipelineHandle& pipe, SDL_GPUTextureFormat& cached_fmt,
                               const std::uint8_t** cached_spv, const std::uint8_t* frag_spv,
                               std::size_t frag_spv_len, SDL_GPUTextureFormat format,
                               std::uint32_t samplers, std::uint32_t ubos = 1U)
{
    if (!ActiveGPU().res.device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    const bool same_spv = cached_spv == nullptr || *cached_spv == frag_spv;
    if (pipe && cached_fmt == format && same_spv)
    {
        return pipe.Get();
    }
    const GPUShaderHandle vs =
        CreateSpvShader({platform::kPresentVertSpv, platform::kPresentVertSpvLen,
                         SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GPUShaderHandle fs =
        CreateSpvShader({frag_spv, frag_spv_len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, ubos});
    pipe = (vs && fs) ? CreatePresentPipeline(vs.Get(), fs.Get(), format) : GPUPipelineHandle{};
    cached_fmt = pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    if (cached_spv != nullptr)
    {
        *cached_spv = pipe ? frag_spv : nullptr;
    }
    return pipe.Get();
}

void FillWantedLightSlots(std::array<bool, kPostSlotCount>& want, const GPUContext& g) noexcept
{
    const bool battle_reveal_active =
        g.present.BattleRevealActiveFor(g.present.environment[0].region) ||
        g.present.BattleRevealActiveFor(g.present.environment[1].region);
    const bool want_light =
        g.LightingEnabled() || battle_reveal_active || g.present.post_effects.depth_of_field;
    const bool interp = g.motion_state.motion_interpolation_mode > 0;
    const bool want_depth = want_light && g.targets.scene_depth_mrt_supported;
    const bool want_mat = g.LightingEnabled() && (g.present.material_normal_pages[0] ||
                                                  g.present.material_normal_pages[1]);
    want[static_cast<std::size_t>(PostSlot::LightMask)] = want_light;
    want[static_cast<std::size_t>(PostSlot::LightMidpoint)] = want_light && interp;
    want[static_cast<std::size_t>(PostSlot::SceneDepth)] = want_depth;
    want[static_cast<std::size_t>(PostSlot::SceneDepthMidpoint)] = want_depth && interp;
    want[static_cast<std::size_t>(PostSlot::MaterialNormal)] = want_mat;
    want[static_cast<std::size_t>(PostSlot::MaterialNormalMidpoint)] = want_mat && interp;
    want[static_cast<std::size_t>(PostSlot::BattleActor)] = battle_reveal_active;
    want[static_cast<std::size_t>(PostSlot::BattleActorMidpoint)] = battle_reveal_active && interp;
    want[static_cast<std::size_t>(PostSlot::BattleReveal)] = battle_reveal_active;
    want[static_cast<std::size_t>(PostSlot::LightAo)] = g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::LightComposite)] = g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::FieldEffects)] = g.present.field_effects.Enabled();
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
    std::array<bool, kPostSlotCount> want{};
    want[static_cast<std::size_t>(PostSlot::Downsample)] =
        (g.present.aa_mode == AntiAliasMode::Ssaa2x);
    want[static_cast<std::size_t>(PostSlot::Chroma)] = g.present.chroma_smooth;
    want[static_cast<std::size_t>(PostSlot::Deband)] =
        (g.present.dither_setting == static_cast<int>(DitherMode::Deband));
    want[static_cast<std::size_t>(PostSlot::Fxaa)] = (g.present.post_aa_mode == PostAaMode::Fxaa);
    want[static_cast<std::size_t>(PostSlot::SmaaEdge)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaWeight)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaBlend)] = want_smaa;
    const bool want_bloom = g.present.post_effects.bloom;
    want[static_cast<std::size_t>(PostSlot::Cmaa2Edge)] = want_cmaa2;
    want[static_cast<std::size_t>(PostSlot::Cmaa2Blend)] = want_cmaa2;
    want[static_cast<std::size_t>(PostSlot::BloomDown0)] = want_bloom;
    want[static_cast<std::size_t>(PostSlot::BloomDown1)] = want_bloom;
    want[static_cast<std::size_t>(PostSlot::BloomUp)] = want_bloom;
    want[static_cast<std::size_t>(PostSlot::Dof)] = g.present.post_effects.depth_of_field;
    want[static_cast<std::size_t>(PostSlot::FsrEasu)] = want_fsr;
    want[static_cast<std::size_t>(PostSlot::FsrRcas)] = want_fsr;
    want[static_cast<std::size_t>(PostSlot::DisplayPre)] =
        (g.present.display_effect != DisplayEffect::None);
    want[static_cast<std::size_t>(PostSlot::DisplayMid)] =
        (g.present.display_effect == DisplayEffect::NtscCrt ||
         g.present.display_effect == DisplayEffect::NtscCrtHeavy);
    FillWantedLightSlots(want, g);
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
        res.present_pipes[slot], res.present_pipe_formats[slot], nullptr, platform::kPresentFragSpv,
        platform::kPresentFragSpvLen, format, 1U, 2U);
    return pipe;
}

SDL_GPUGraphicsPipeline* EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv,
                                            std::size_t spv_len, SDL_GPUTextureFormat format,
                                            std::uint32_t samplers, std::uint32_t ubos)
{
    return EnsureCachedFullscreenPipeline(slot.pipe, slot.pipe_format, &slot.pipe_spv, spv, spv_len,
                                          format, samplers, ubos);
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
    constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    constexpr std::uint32_t kLightSceneSamplers = 2U;
    constexpr std::uint32_t kLightAoSamplers = 4U;
    constexpr std::uint32_t kLightCompositeSamplers = 6U;
    constexpr std::uint32_t kFieldEffectsSamplers = 3U;
    constexpr std::uint32_t kLightCascadeSamplers = 2U;
    constexpr std::uint32_t kModUbos = 2U;
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    (void)EnsurePostPipeline(PostPass(PostSlot::LightScene), kLightSceneSpv, kLightSceneSpvLen,
                             light_fmt, kLightSceneSamplers, kModUbos);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightAo), kLightAoSpv, kLightAoSpvLen, kPostFmt,
                             kLightAoSamplers, kModUbos);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightComposite), kLightCompositeSpv,
                             kLightCompositeSpvLen, kPostFmt, kLightCompositeSamplers, kModUbos);
    (void)EnsurePostPipeline(PostPass(PostSlot::FieldEffects), kFieldEffectsSpv,
                             kFieldEffectsSpvLen, kPostFmt, kFieldEffectsSamplers, kModUbos);
    constexpr std::uint32_t kBattleRevealSamplers = 3U;
    (void)EnsurePostPipeline(PostPass(PostSlot::BattleReveal), kBattleRevealSpv,
                             kBattleRevealSpvLen, kPostFmt, kBattleRevealSamplers, 1U);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightEven), kLightCascadeSpv, kLightCascadeSpvLen,
                             light_fmt, kLightCascadeSamplers, 1U);
    (void)EnsurePostPipeline(PostPass(PostSlot::LightOdd), kLightCascadeSpv, kLightCascadeSpvLen,
                             light_fmt, kLightCascadeSamplers, 1U);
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

SDL_GPUTexture* CreateMsaaTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                    SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
                                    SDL_GPUTextureUsageFlags usage)
{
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
    if (!g.res.device ||
        (g.present.aa_mode != AntiAliasMode::Msaa2x && g.present.aa_mode != AntiAliasMode::Msaa4x))
    {
        return SDL_GPU_SAMPLECOUNT_1;
    }
    SDL_GPUDevice* dev = g.res.device.get();
    constexpr SDL_GPUTextureFormat kFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (g.present.aa_mode == AntiAliasMode::Msaa4x &&
        SDL_GPUTextureSupportsSampleCount(dev, kFmt, SDL_GPU_SAMPLECOUNT_4))
    {
        return SDL_GPU_SAMPLECOUNT_4;
    }
    if (SDL_GPUTextureSupportsSampleCount(dev, kFmt, SDL_GPU_SAMPLECOUNT_2))
    {
        return SDL_GPU_SAMPLECOUNT_2;
    }
    return SDL_GPU_SAMPLECOUNT_1;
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
    out.psx_vs = CreateResolvedShader({"psx.vert", platform::kPsxVertSpv, platform::kPsxVertSpvLen,
                                       SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                                      nullptr, ignored_overrides, error);
    out.psx_fs = CreateResolvedShader({"psx.frag", platform::kPsxFragSpv, platform::kPsxFragSpvLen,
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U},
                                      nullptr, ignored_overrides, error);
    out.seed_vs =
        CreateResolvedShader({"present.vert", platform::kPresentVertSpv,
                              platform::kPresentVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 0U},
                             nullptr, ignored_overrides, error);
    out.seed_fs =
        CreateResolvedShader({"present.frag", platform::kPresentFragSpv,
                              platform::kPresentFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 2U},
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
    constexpr std::uint32_t kPsxFragSamplers = 3U;
    const bool pipes_ok = CreatePsxPipelineSet(shaders.psx_vs.Get(), shaders.psx_fs.Get(), samples,
                                               ActiveGPU().res.psx_msaa_pipes);
    const GPUShaderHandle psx_msaa_blend_fs =
        CreateSpvShader({platform::kPsxMsaaBlendFragSpv, platform::kPsxMsaaBlendFragSpvLen,
                         SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U});
    if (psx_msaa_blend_fs)
    {
        ActiveGPU().res.psx_msaa_blend_pipe =
            CreatePsxPipeline(shaders.psx_vs.Get(), psx_msaa_blend_fs.Get(), samples);
    }
    ActiveGPU().res.msaa_seed_pipe =
        CreatePresentPipeline(shaders.seed_vs.Get(), shaders.seed_fs.Get(),
                              SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples);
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

SDL_GPUTextureFormat SelectLinearLightFormat(bool supports_hdr_float) noexcept
{
    return supports_hdr_float ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
                              : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

SDL_GPUTextureFormat LinearLightFormat() noexcept
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    constexpr SDL_GPUTextureFormat kHdrFmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    const bool supports_hdr =
        dev != nullptr && SDL_GPUTextureSupportsFormat(dev, kHdrFmt, SDL_GPU_TEXTURETYPE_2D,
                                                       SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                                                           SDL_GPU_TEXTUREUSAGE_SAMPLER);
    return SelectLinearLightFormat(supports_hdr);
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
    slot.target.Reset(
        dev, CreateTexture2D(dev, w, h, format,
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER));
    slot.target_format = slot.target ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    slot.target_w = slot.target ? w : 0U;
    slot.target_h = slot.target ? h : 0U;
    return slot.target.Get();
}

void ReleaseUnusedPostPasses()
{
    const std::array<bool, kPostSlotCount> want = ComputeWantedPostSlots();
    bool any_drop = false;
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        if (!want[i] && ActiveGPU().res.post_passes[i].target)
        {
            any_drop = true;
            break;
        }
    }
    if (!any_drop)
    {
        return;
    }
    if (ActiveGPU().res.device && ActiveGPU().res.init_ok && ActiveGPU().res.cmd == nullptr)
    {
        SDL_WaitForGPUIdle(ActiveGPU().res.device.get());
    }
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        if (!want[i])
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
    if (ActiveGPU().present.vsync_mode != PSYZ_VSYNC_ON && target_fps > 0.0 &&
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
    SDL_GPUCommandBuffer* cmd = written == kIndexCount ? AcquireCmd() : nullptr;
    SDL_GPUCopyPass* copy = cmd != nullptr ? SDL_BeginGPUCopyPass(cmd) : nullptr;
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

} // namespace

bool InitGPUDevice(SDL_Window* window, bool headless)
{
    if (ActiveGPU().res.initialized)
    {
        return ActiveGPU().res.init_ok;
    }
    ActiveGPU().res.initialized = true;
    if (!InitGPUResources(window, headless))
    {
        return false;
    }
    WarmUpscaleComputePipes();
    WarmDeferredPipelines();
    if (auto warm_post = ActiveGPU().post_warm_fn; warm_post != nullptr)
    {
        warm_post();
    }
    ActiveGPU().present.perf_freq = SDL_GetPerformanceFrequency();
    ActiveGPU().present.last_frame_time = SDL_GetPerformanceCounter();
    ActiveGPU().present.finish_time = ActiveGPU().present.last_frame_time;
    ActiveGPU().present.vsync_mode = ActiveGPU().present.pending_vsync_mode;
    ActiveGPU().present.vsync_dirty = false;
    UpdateTargetFramerate(kNtscFps);
    ActiveGPU().res.init_ok = true;
    if (ActiveGPU().overlay_hooks != nullptr)
    {
        ActiveGPU().overlay_hooks->OnInit(ActiveGPU().res.window, ActiveGPU().res.device.get());
    }
    return true;
}

void ShutdownGPUDevice()
{
    ResetGPUBusy();
    ActiveGPU().textures.reset();
    ActiveGPU().movie.reset();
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
    ActiveGPU().res.initialized = false;
    ActiveGPU().res.init_ok = false;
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
    ActiveGPU().present.win_w = width;
    ActiveGPU().present.win_h = height;
}

namespace
{
std::atomic<std::uint64_t> s_display_config_gen{0U};
} // namespace

void GPUNotifyDisplayChanged()
{
    s_display_config_gen.fetch_add(1U, std::memory_order_release);
    if (ActiveGPU().res.init_ok)
    {
        ActiveGPU().present.vsync_dirty = true;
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
    if (!gpu.res.device || !gpu.res.init_ok)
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
    if (!gpu.res.device || !gpu.res.init_ok)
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
    gpu.present.vsync_dirty = true;
    InvalidateStaleSwapchainPipelines(gpu);
}

void GPUPrepareForSurfaceChange()
{
    if (!ActiveGPU().res.device || !ActiveGPU().res.init_ok)
    {
        return;
    }
    Draw_FlushBuffer();
    WaitGPUIdle();
}

void ApplyPendingDisplaySettings()
{
    ApplyPendingHostFullscreen();
    if (!ActiveGPU().res.device || !ActiveGPU().res.init_ok || !ActiveGPU().present.vsync_dirty)
    {
        return;
    }
    GPUPrepareForSurfaceChange();
    ActiveGPU().present.vsync_dirty = false;
    ActiveGPU().present.vsync_mode = ActiveGPU().present.pending_vsync_mode;
    ConfigureVSync(ActiveGPU().present.target_fps);
}

PresentRect DrawableSafeArea(int width, int height) noexcept
{
    const GPUContext& gpu = ActiveGPU();
    const PresentRect full{0, 0, width, height};
    if (gpu.res.window == nullptr ||
        (!gpu.present.widescreen_auto && gpu.present.present_widescreen_extra_cols == 0))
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
    if (!gpu.present.keep_widescreen_overscan)
    {
        return true;
    }
    // The guest builds the next display page two VBlanks ahead of presentation.
    constexpr std::uint64_t kWorldFrameLifetime = 4;
    return gpu.present.widescreen_world_tick &&
           gpu.present.guest_draw_tick <= *gpu.present.widescreen_world_tick + kWorldFrameLifetime;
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
    constexpr unsigned kMist = 1U << 14U;
    constexpr unsigned kDetail = 1U << 15U;
    constexpr unsigned kDaylight = 1U << 16U;
    unsigned flags = (static_cast<unsigned>(effects.color_grade) << kGrade) |
                     (effects.scene_detail != 0 ? kDetail : 0U);
    if (IsOutside(field.region) || field.region == SceneWater)
    {
        flags |= (static_cast<unsigned>(effects.weather) << kWeather) |
                 (effects.mist != 0 ? kMist : 0U) |
                 (DayPhaseNorm(field, effects) >= 0.0F ? kDaylight : 0U);
    }
    return flags;
}

unsigned EnvironmentFlags(const FieldEnvironment& field, const FieldEffects& effects)
{
    constexpr unsigned kParticles = 1U << 4U;
    constexpr unsigned kSunlight = 1U << 5U;
    constexpr unsigned kWater = 1U << 6U;
    constexpr unsigned kFootsteps = 1U << 7U;
    const bool outside = IsOutside(field.region);
    unsigned flags = AtmosphereFlags(field, effects);
    if (effects.ambient_particles != 0 &&
        ((outside && field.region != SceneMap && field.region != SceneOutdoorBattle) ||
         field.region == SceneMine || field.region == SceneCamp))
    {
        flags |= kParticles;
    }
    if (effects.environment_light && outside)
    {
        flags |= kSunlight;
    }
    if (effects.water_effects != 0 && field.region == SceneWater)
    {
        flags |= kWater;
    }
    if (effects.footstep_particles != 0 && field.walking && (outside || field.region == SceneMine))
    {
        flags |= kFootsteps;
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

void ClearLightPages() noexcept
{
    auto& gpu = ActiveGPU();
    gpu.present.light_pages = {};
    gpu.present.light_sources = {};
    gpu.present.material_normal_pages = {};
    gpu.present.battle_reveal_pages = {};
    gpu.present.battle_reveal_midpoint_pages = {};
    gpu.present.scene_depth_pages = {};
    gpu.present.scene_depth_midpoint_pages = {};
    gpu.present.game_ui_pages = {};
    gpu.present.top_fade_pages = {};
    gpu.present.game_ui_cleared = {};
    gpu.present.top_fade_cleared = {};
    gpu.present.environment = {};
    gpu.present.light_page_tick = {};
    gpu.present.pending_world_layer = false;
    ClearBattleImpactPulses();
    gpu.present.cam_delta_valid = false;
    gpu.present.micro_foot_valid = false;
    gpu.present.last_micro_tick = 0U;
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

bool ClearLayerTargetPage(PostSlot slot, unsigned width, unsigned height, SDL_GPUCommandBuffer* cmd)
{
    auto& pass_slot = PostPass(slot);
    const SDL_GPUTextureFormat layer_fmt = LinearLightFormat();
    if (!pass_slot.target || pass_slot.target_w != width || pass_slot.target_h != height ||
        pass_slot.target_format != layer_fmt)
    {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = layer_fmt;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = 1U;
        info.num_levels = 1U;
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        SDL_GPUTexture* tex = SDL_CreateGPUTexture(ActiveGPU().res.device.get(), &info);
        if (tex == nullptr)
        {
            return false;
        }
        pass_slot.target = GPUTextureHandle{ActiveGPU().res.device.get(), tex};
        pass_slot.target_format = info.format;
        pass_slot.target_w = width;
        pass_slot.target_h = height;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = pass_slot.target.Get();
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

void ClearSceneDepthPage(PostSlot slot, unsigned width, const SDL_Rect& clear)
{
    auto& gpu = ActiveGPU();
    if (!gpu.targets.scene_depth_mrt_supported ||
        gpu.targets.scene_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return;
    }
    auto* target =
        EnsurePostTarget(PostPass(slot), width, kWideBaseHeight, gpu.targets.scene_depth_format);
    if (target == nullptr)
    {
        return;
    }
    if (gpu.res.clear_depth_pipe)
    {
        FillTargetRectWithPipe(target, width, kWideBaseHeight, clear, 0, 0, 0,
                               gpu.res.clear_depth_pipe.Get());
    }
    else if (SDL_GPUCommandBuffer* cmd = AcquireCmd())
    {
        SDL_GPUColorTargetInfo color{};
        color.texture = target;
        color.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        const ScopedRenderPass pass(cmd, &color, 1, nullptr);
    }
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
    if (gpu.targets.scene_depth_mrt_supported)
    {
        ClearSceneDepthPage(PostSlot::SceneDepth, width, clear);
        gpu.present.scene_depth_pages[index] = true;
        if (midpoint)
        {
            ClearSceneDepthPage(PostSlot::SceneDepthMidpoint, width, clear);
            gpu.present.scene_depth_midpoint_pages[index] = true;
        }
    }
    if (gpu.present.BattleRevealEnabled() && IsBattleRegion(environment.region))
    {
        ClearPostPage(PostSlot::BattleActor, width, clear);
        if (midpoint)
        {
            ClearPostPage(PostSlot::BattleActorMidpoint, width, clear);
        }
    }
    if (midpoint)
    {
        ClearPostPage(PostSlot::LightMidpoint, width, clear);
    }
}

bool IsLuminousExteriorArea(std::uint16_t area_id) noexcept
{
    constexpr std::uint16_t kMomoTowerOutside = 42U;
    constexpr std::uint16_t kMomoTowerTop = 48U;
    constexpr std::uint16_t kLighthouseOutside = 76U;
    constexpr std::uint16_t kAngelTowerOutside = 82U;
    constexpr std::uint16_t kFactoryOutside = 138U;
    constexpr std::uint16_t kFactoryOutsideSecond = 139U;
    constexpr std::uint16_t kDragnierSurface = 143U;
    constexpr std::uint16_t kColonyOutside = 145U;
    constexpr std::uint16_t kBlackShip = 188U;
    constexpr std::uint16_t kDevSanctuary = 190U;
    switch (area_id)
    {
    case kMomoTowerOutside:
    case kMomoTowerTop:
    case kLighthouseOutside:
    case kAngelTowerOutside:
    case kFactoryOutside:
    case kFactoryOutsideSecond:
    case kDragnierSurface:
    case kColonyOutside:
    case kBlackShip:
    case kDevSanctuary:
        return true;
    default:
        return false;
    }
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
    gpu.present.light_pages[index] = false;
    gpu.present.light_page_tick[index].reset();
    if (!slot.pipe || !EnsurePostTarget(slot, width, kWideBaseHeight))
    {
        return;
    }
    FillTargetRect(slot.target.Get(), width, kWideBaseHeight, clear, 0, 0, 0);
    gpu.present.light_pages[index] = true;
    gpu.present.light_page_tick[index] = CurrentVideoTick();
    const RadianceLightMode rad_mode = gpu.present.LightMode();
    gpu.present.light_sources[index] =
        rad_mode == RadianceLightMode::AllLighting ||
        (rad_mode == RadianceLightMode::Curated && HasApplicableSceneLightSources(environment));
    gpu.present.material_normal_pages[index] = false;
    gpu.present.battle_reveal_pages[index] = false;
    gpu.present.battle_reveal_midpoint_pages[index] = false;
    gpu.present.scene_depth_pages[index] = false;
    gpu.present.scene_depth_midpoint_pages[index] = false;
    gpu.present.game_ui_pages[index] = false;
    gpu.present.top_fade_pages[index] = false;
    gpu.present.game_ui_cleared[index] = false;
    gpu.present.top_fade_cleared[index] = false;
    gpu.present.environment[index] = environment;
    ClearAuxLightPages(gpu, index, width, clear, environment, gpu.motion_state.motion.rendering);
}

void ActivateWorldLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGPU();
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto index = static_cast<std::size_t>(gpu.batch.scissor.y / kPageHeight);
    const bool want_light_page =
        gpu.SceneEffectsEnabled() ||
        EnvironmentFlags(environment, gpu.present.field_effects) != 0U ||
        gpu.present.render_overrides_any ||
        (gpu.present.BattleRevealEnabled() && IsBattleRegion(environment.region));
    if (!want_light_page)
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        gpu.present.light_pages[index] = false;
        gpu.present.battle_reveal_pages[index] = false;
        gpu.present.battle_reveal_midpoint_pages[index] = false;
        gpu.present.light_page_tick[index].reset();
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
    if (gpu.present.light_page_tick[index] != tick)
    {
        gpu.present.light_pages[index] = false;
        gpu.present.battle_reveal_pages[index] = false;
        gpu.present.battle_reveal_midpoint_pages[index] = false;
        gpu.present.light_page_tick[index].reset();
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
    gpu.present.pending_world_layer = false;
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
        gpu.present.pending_world_layer = true;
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
        gpu.present.game_ui_pages[page] = false;
        gpu.present.top_fade_pages[page] = false;
        gpu.present.game_ui_cleared[page] = false;
        gpu.present.top_fade_cleared[page] = false;
    }
}

void SetViewportClipNow(bool enabled)
{
    Draw_FlushBuffer();
    ActiveGPU().batch.clip_to_viewport = enabled;
}

void ApplyPendingWidescreen()
{
    GPUContext& gpu = ActiveGPU();
    if (!gpu.present.widescreen_pending && !gpu.present.widescreen_auto)
    {
        return;
    }
    gpu.present.widescreen_pending = false;
    if (!gpu.present.widescreen_auto)
    {
        SetWidescreenExtraCols(gpu.present.pending_widescreen_extra_cols);
        return;
    }
    if (!gpu.res.headless_mode && gpu.res.window != nullptr)
    {
        int px_w = 0;
        int px_h = 0;
        if (SDL_GetWindowSizeInPixels(gpu.res.window, &px_w, &px_h) && px_w > 0 && px_h > 0)
        {
            gpu.present.win_w = px_w;
            gpu.present.win_h = px_h;
        }
    }
    if (gpu.res.headless_mode || gpu.present.win_w <= 0 || gpu.present.win_h <= 0)
    {
        SetWidescreenExtraCols(0);
        return;
    }
    const float base_aspect =
        ResolveBaseDisplayAspect(gpu.present.present_aspect_mode, gpu.disp_horiz,
                                 gpu.present.disp_v_lines, gpu.present.display_pal);
    const PresentRect full{0, 0, gpu.present.win_w, gpu.present.win_h};
    const WidescreenLayout layout = ResolveWidescreenLayout({
        .mode = kWidescreenModeAuto,
        .drawable_w = gpu.present.win_w,
        .drawable_h = gpu.present.win_h,
        .safe_area = full,
        .base_aspect = base_aspect,
        .pixel_aspect_ratio = 1.0F,
    });
    SetWidescreenExtraCols(layout.extra_cols);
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
        hooks->OnInit(ActiveGPU().res.window, ActiveGPU().res.device.get());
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
    constexpr int kMaxAspectMode = static_cast<int>(AspectMode::ConsolePar);
    const int clamped = core::Clamp(mode, 0, kMaxAspectMode);
    ActiveGPU().present.present_aspect_mode = static_cast<AspectMode>(clamped);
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
    ActiveGPU().present.widescreen_auto = automatic;
    ActiveGPU().present.widescreen_pending = true;
    ActiveGPU().present.pending_widescreen_extra_cols = extra_cols;
}

void SetWidescreenExtraCols(int extra_cols)
{
    GPUContext& gpu = ActiveGPU();
    gpu.present.present_widescreen_extra_cols =
        core::Clamp(extra_cols, 0, psx::kMaxWidescreenExtraCols);
    int render_extra =
        ComputeRenderExtraCols(gpu.present.present_widescreen_extra_cols,
                               gpu.present.keep_widescreen_overscan, SoftwareRendering());
    if (psx::WidescreenHostExtraCols() == render_extra)
    {
        return;
    }
    Draw_FlushBuffer();
    if (ActiveGPU().res.device && (ActiveGPU().targets.wide_target || ActiveGPU().targets.wide_dst))
    {
        NotifyGPURebuild();
        WaitGPUIdle();
        ReleaseWideTargets();
    }
    psx::SetWidescreenHostExtraCols(render_extra);
    SetActiveVisualViewportWidth(WidePresentActive() ? WideLogicalWidth() : kWideBaseWidth);
    if (render_extra == 0)
    {
        ActiveGPU().present.display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

int GetWidescreenExtraCols()
{
    return ActiveGPU().present.present_widescreen_extra_cols;
}

void KeepWidescreenOverscan(bool enabled)
{
    ActiveGPU().present.keep_widescreen_overscan = enabled;
    SetWidescreenExtraCols(GetWidescreenExtraCols());
}

void MarkWidescreenWorld(std::uint64_t vblank)
{
    auto& gpu = ActiveGPU();
    if (gpu.present.keep_widescreen_overscan)
    {
        gpu.present.widescreen_world_tick = vblank;
    }
}

void SetPresentLinearFilter(bool linear)
{
    ActiveGPU().present.present_linear = linear;
}

void SetOutputFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kOutputFilterMax);
    if (ActiveGPU().present.present_shader == clamped)
    {
        return;
    }
    ActiveGPU().present.present_shader = clamped;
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
    ActiveGPU().present.post_aa_mode = next;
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
    ReleaseUnusedPostPasses();
}

void SetFieldEffects(FieldEffects effects)
{
    effects.ambient_particles = ClampFxLevel(effects.ambient_particles, kMaxEffectIntensity);
    effects.water_effects = ClampFxLevel(effects.water_effects, kMaxEffectIntensity);
    effects.footstep_particles = ClampFxLevel(effects.footstep_particles, kMaxEffectIntensity);
    effects.mist = ClampFxLevel(effects.mist, kMaxEffectIntensity);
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
    SyncVisualFxFieldControls(effects);
    gpu.present.scene_fade = 1.0F;
    gpu.present.scene_fade_valid = false;
    gpu.motion_state.replay_dirty = true;
    if (!gpu.LightingEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        ClearLightPages();
    }
    ReleaseUnusedPostPasses();
}

void SetPostEffects(PostEffects effects)
{
    constexpr int kMaxCasPercent = 100;
    auto& gpu = ActiveGPU();
    effects.bloom = ClampFxLevel(effects.bloom, kMaxEffectIntensity);
    effects.depth_of_field = ClampFxLevel(effects.depth_of_field, kMaxEffectIntensity);
    effects.cinematic_vignette = ClampFxLevel(effects.cinematic_vignette, kMaxEffectIntensity);
    effects.transition_polish = ClampFxLevel(effects.transition_polish, kMaxEffectIntensity);
    effects.cas_sharpness = core::Clamp(effects.cas_sharpness, 0, kMaxCasPercent);
    if (gpu.present.post_effects == effects)
    {
        return;
    }
    const bool depth_changed =
        (gpu.present.post_effects.depth_of_field != 0) != (effects.depth_of_field != 0);
    gpu.present.post_effects = effects;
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
    gpu.present.hdr = clamped;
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
    controls.light_shafts = ClampFxLevel(controls.light_shafts, kMaxEffectIntensity);
    controls.contact_shadows = ClampFxLevel(controls.contact_shadows, kMaxEffectIntensity);
    controls.pbr_micro_relief = ClampFxLevel(controls.pbr_micro_relief, kMaxEffectIntensity);
    controls.dynamic_caustics = ClampFxLevel(controls.dynamic_caustics, kMaxEffectIntensity);
    controls.spell_impact_fx = ClampFxLevel(controls.spell_impact_fx, kMaxEffectIntensity);
    controls.sprite_lighting = ClampFxLevel(controls.sprite_lighting, kMaxEffectIntensity);
    controls.spell_geometry_polish =
        ClampFxLevel(controls.spell_geometry_polish, kMaxEffectIntensity);
    controls.gi_bounce = ClampFxLevel(controls.gi_bounce, kMaxEffectIntensity);
    controls.character_micro_fx = ClampFxLevel(controls.character_micro_fx, kMaxEffectIntensity);
    controls.reactive_world_light =
        ClampFxLevel(controls.reactive_world_light, kMaxEffectIntensity);
    controls.pbr_shading = ClampFxLevel(controls.pbr_shading, kMaxEffectIntensity);
    controls.shadow_maps = ClampFxLevel(controls.shadow_maps, kMaxEffectIntensity);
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
    gpu.present.radiance_cascades = radiance;
    gpu.present.soft_shadows = shadows;
    gpu.present.light_controls = controls;
    SyncVisualFxLightControls(controls);
    gpu.present.scene_fade = 1.0F;
    gpu.present.scene_fade_valid = false;
    if (was_lighting != gpu.LightingEnabled() || was_scene_fx != gpu.SceneEffectsEnabled())
    {
        gpu.motion_state.replay_dirty = true;
    }
    if (!gpu.LightingEnabled())
    {
        gpu.present.scene_layer = psx::SceneLayer::Inactive;
        ClearLightPages();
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
    if (ActiveGPU().present.post_filter == next && ActiveGPU().present.post_aa_mode == aa &&
        ActiveGPU().present.display_effect == eff)
    {
        return;
    }
    ActiveGPU().present.post_filter = next;
    ActiveGPU().present.post_aa_mode = aa;
    ActiveGPU().present.display_effect = eff;
    ReleaseUnusedPostPasses();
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
    ActiveGPU().textures = std::move(source);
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
    ActiveGPU().movie = std::move(source);
    ActiveGPU().movie_start.reset();
    ActiveGPU().movie_tick.reset();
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
    if (clamped != ActiveGPU().motion_state.motion_interpolation_mode)
    {
        ResetFieldMotion();
        ActiveGPU().motion_state.motion_interpolation_mode = clamped;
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

void SetHostPresentSkip(bool skip) noexcept
{
    ActiveGPU().motion_state.host_skip.mode =
        skip ? HostSkipMode::SkipVisibleDraws : HostSkipMode::RenderLive;
}

bool HostPresentSkipEnabled() noexcept
{
    return ActiveGPU().motion_state.host_skip.IsSkipping();
}

bool ShouldSuppressWidescreenBackdrop() noexcept
{
    const auto& gpu = ActiveGPU();
    constexpr float kFadeSuppressThreshold = 0.05F;
    return !gpu.disp_on || gpu.display_rgb24 ||
           (gpu.present.scene_fade_valid && gpu.present.scene_fade <= kFadeSuppressThreshold);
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
    ActiveGPU().present.flash_reduction = enabled;
    SetVisualFxFlashReduction(enabled);
    if (!enabled)
    {
        ActiveGPU().present.frame_flash_peak = 0.0F;
        ActiveGPU().present.flash_damp_alpha = 0.0F;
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
    const SDL_Rect& r = ActiveGPU().present.last_dst_rect;
    return DisplayViewport{
        .x = r.x,
        .y = r.y,
        .w = r.w,
        .h = r.h,
        .disp_w = EffectiveDisplayWidth(),
        .disp_h = ActiveGPU().disp_h,
    };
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
    if (!ActiveGPU().res.device || !ActiveGPU().res.init_ok)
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
OutputFilter SafeOutputFilter(int raw) noexcept
{
    return raw >= static_cast<int>(OutputFilter::SharpBilinear) &&
                   raw <= static_cast<int>(OutputFilter::PixelArtSmooth)
               ? static_cast<OutputFilter>(raw)
               : OutputFilter::Nearest;
}

TextureFilter SafeTextureFilter(int raw) noexcept
{
    return raw >= static_cast<int>(TextureFilter::Nearest) &&
                   raw <= static_cast<int>(TextureFilter::PixelArtSmooth)
               ? static_cast<TextureFilter>(raw)
               : TextureFilter::Nearest;
}

DitherMode SafeDitherMode(int raw) noexcept
{
    return raw >= static_cast<int>(DitherMode::Auto) && raw <= static_cast<int>(DitherMode::Deband)
               ? static_cast<DitherMode>(raw)
               : DitherMode::Auto;
}

TextureScaleAlgo SafeTextureScaleAlgo([[maybe_unused]] int raw) noexcept
{
    return TextureScaleAlgo::Mmpx;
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
        .output_filter = SafeOutputFilter(g.present.present_shader),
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
        .light_shafts = g.present.light_controls.light_shafts,
        .ambient_particles = g.present.field_effects.ambient_particles,
        .environment_light = g.present.field_effects.environment_light,
        .water_effects = g.present.field_effects.water_effects,
        .footstep_particles = g.present.field_effects.footstep_particles,
        .day_night_cycle = g.present.field_effects.day_night_cycle,
        .weather = g.present.field_effects.weather,
        .color_grade = g.present.field_effects.color_grade,
        .mist = g.present.field_effects.mist,
        .scene_detail = g.present.field_effects.scene_detail,
        .tex_3d_filter = SafeTextureFilter(g.present.tex_3d_filter),
        .texture_policy = g.present.texture_policy,
        .dither_mode = SafeDitherMode(g.present.dither_setting),
        .color_24bit = g.present.color_24bit,
        .chroma_smooth = g.present.chroma_smooth,
        .aa_mode = g.present.aa_mode,
        .tex_scale_algo = SafeTextureScaleAlgo(g.present.texture_scale_algo),
        .present_linear = g.present.present_linear,
        .flash_reduction = g.present.flash_reduction,
        .character_micro_fx = g.present.light_controls.character_micro_fx,
        .transition_polish = g.present.post_effects.transition_polish,
        .reactive_world_light = g.present.light_controls.reactive_world_light,
        .pbr_shading = g.present.light_controls.pbr_shading,
        .shadow_maps = g.present.light_controls.shadow_maps,
        .combat_particles = g.present.field_effects.combat_particles,
        .status_aura_fx = g.present.field_effects.status_aura_fx,
        .battle_modern_fx = g.present.light_controls.battle_modern_fx,
        .experimental_pbr_mode = g.present.light_controls.experimental_pbr_mode,
        .experimental_shadow_mode = g.present.light_controls.experimental_shadow_mode,
        .experimental_spell_aura_mode = g.present.light_controls.experimental_spell_aura_mode,
        .yoshikawa_style = g.present.light_controls.yoshikawa_style,
        .pixel_art_smoothing = g.present.pixel_art_smoothing,
        .vsync_mode = ResolveSnapshotVsyncMode(g.present.pending_vsync_mode),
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
    if (!ActiveGPU().res.init_ok || !ActiveGPU().targets.vram_1x)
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
    ActiveGPU().motion_state.frame_replay.Clear();
    ActiveGPU().motion_state.host_skip.ClearDirty();
    Draw_Reset();
    ActiveGPU().present.widescreen_world_tick.reset();
    ActiveGPU().present.guest_draw_tick = 0;
    ClearUploadCache();
    ReleaseTexScaleCache();
    ActiveGPU().disp_on = false;
    ActiveGPU().display_rgb24 = false;
    ActiveGPU().targets.rgb24_dirty = true;
    if (ActiveGPU().present.texture_scale > 0 &&
        ActiveGPU().targets.rgb24_shadow.size() == kVRAMPixels)
    {
        std::fill(ActiveGPU().targets.rgb24_shadow.begin(), ActiveGPU().targets.rgb24_shadow.end(),
                  static_cast<std::uint16_t>(0U));
        ActiveGPU().targets.rgb24_shadow_valid = true;
        MarkShadowTilesValid({0, 0, kVRAMWidth, kVRAMHeight});
    }
    else
    {
        ReleaseRgb24Shadow();
    }
    ActiveGPU().draw_offset_x = 0;
    ActiveGPU().draw_offset_y = 0;
    ActiveGPU().area_start_x = 0;
    ActiveGPU().area_start_y = 0;
    ActiveGPU().area_end_x = kVRAMWidth - 1;
    ActiveGPU().area_end_y = kVRAMHeight - 1;
    ActiveGPU().batch.scissor = {0, 0, kVRAMWidth, kVRAMHeight};
    ClearTargetsForSoftReset();
}

void CSDL3Video::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void CSDL3Video::Reset()
{
    ActiveGPU().motion_state.frame_replay.Clear();
    ActiveGPU().motion_state.host_skip.ClearDirty();
    Draw_Reset();
}

void CSDL3Video::HardReset()
{
    ResetGPUForSoftReset();
}

void CSDL3Video::DisplayEnable(bool on)
{
    Draw_DisplayEnable(on ? 1U : 0U);
}

void CSDL3Video::DisplayArea(unsigned int x, unsigned int y)
{
    ActiveGPU().motion_state.frame_replay.BeginDisplayFrame();
    ActiveGPU().motion_state.replay_dirty = false;
    auto& skip = ActiveGPU().motion_state.host_skip;
    if (skip.IsSkipping())
    {
        ++skip.skipped_display_frames;
    }
    else if (skip.readback_guard_frames > 0U)
    {
        --skip.readback_guard_frames;
    }
    Draw_DisplayArea(x, y);
}

void CSDL3Video::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayHorizontalRange(start, end);
}

void CSDL3Video::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayVerticalRange(start, end);
}

void CSDL3Video::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    Draw_SetDisplayMode(&mode);
}

void CSDL3Video::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    ActiveGPU().motion_state.frame_replay.Record(TexpageCommand{mode});
    Draw_SetTexpageMode(&mode);
}

void CSDL3Video::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y)
{
    ActiveGPU().motion_state.frame_replay.Record(
        TextureWindowCommand{mask_x, mask_y, off_x, off_y});
    Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void CSDL3Video::SetSceneLayer(psx::SceneLayer layer, FieldEnvironment environment)
{
    if (layer == psx::SceneLayer::World && !ActiveGPU().display_rgb24)
    {
        // Keep widescreen active whenever a 3D world-backed scene is drawn (including dialogs,
        // Camp Tent prompts, shops, camera look, battles, and transitions where Camera_Update
        // may pause for >4 VBlanks).
        MarkWidescreenWorld(CurrentVideoTick());
    }
    // Always record scene layers so paused-overlay replay works when toggling lighting ON from Off.
    ActiveGPU().motion_state.replay_world_layer = (layer == psx::SceneLayer::World);
    ActiveGPU().motion_state.frame_replay.Record(SceneLayerCommand{layer, environment});
    const auto& gpu = ActiveGPU();
    const bool reveal_transition =
        gpu.present.BattleRevealActiveFor(environment.region) ||
        (gpu.present.scene_layer != psx::SceneLayer::Inactive && gpu.present.BattleRevealEnabled());
    if (gpu.LightingEnabled() || reveal_transition)
    {
        SetSceneLayerNow(layer, environment);
    }
}

void CSDL3Video::SetDrawBucket(psx::DrawBucket bucket)
{
    ActiveGPU().motion_state.frame_replay.Record(DrawBucketCommand{bucket});
    SetDrawBucketNow(bucket);
}

void CSDL3Video::SetViewportClip(bool enabled)
{
    ActiveGPU().motion_state.frame_replay.Record(ViewportClipCommand{enabled});
    SetViewportClipNow(enabled);
}

void CSDL3Video::SetAreaStart(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(AreaStartCommand{x, y});
    Draw_SetAreaStart(x, y);
}

void CSDL3Video::SetAreaEnd(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(AreaEndCommand{x, y});
    Draw_SetAreaEnd(x, y);
}

void CSDL3Video::SetOffset(int x, int y)
{
    ActiveGPU().motion_state.frame_replay.Record(OffsetCommand{x, y});
    Draw_SetOffset(x, y);
}

void CSDL3Video::SetMask(int set_mask, int check_mask)
{
    ActiveGPU().motion_state.frame_replay.Record(MaskCommand{set_mask, check_mask});
    Draw_SetMask(set_mask, check_mask);
}

void CSDL3Video::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    ActiveGPU().motion_state.frame_replay.Record(ClearCommand{rect, r, g, b});
    Draw_ClearImage(&rect, r, g, b);
}

void CSDL3Video::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    if (pixels != nullptr && rect.w > 0 && rect.h > 0)
    {
        const auto* words = reinterpret_cast<const std::uint32_t*>(ResolveLoadImageSource(pixels));
        ActiveGPU().motion_state.frame_replay.Record(LoadCommand{rect},
                                                     std::span(words, LoadImageWordCount(rect)));
    }
    Draw_LoadImage(&rect, pixels);
}

void CSDL3Video::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    Draw_StoreImage(&rect, pixels);
}

void CSDL3Video::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    ActiveGPU().present.guest_draw_tick = CurrentVideoTick();
    ActiveGPU().motion_state.frame_replay.Record(MoveCommand{rect, dst_x, dst_y});
    Draw_MoveImage(&rect, dst_x, dst_y);
}

int CSDL3Video::PushPrim(const std::uint32_t* packets, int max_len)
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

void CSDL3Video::FlushBuffer()
{
    Draw_FlushBuffer();
}

int CSDL3Video::ExequeSync()
{
    return Draw_ExequeSync();
}

psx::FrameInfo CSDL3Video::GetFrameInfo() const
{
    return platform::GetFrameInfo();
}

bool CSDL3Video::CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                 std::vector<std::uint8_t>& gpu_out)
{
    return CaptureVRAMAndGPUSnapshot(vram_out, gpu_out);
}

bool CSDL3Video::RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                 std::span<const std::uint8_t> gpu_in)
{
    return RestoreVRAMAndGPUSnapshot(vram_in, gpu_in);
}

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

namespace gfx::detail
{
std::span<const VulkanDeviceProfile> VulkanFallbackProfiles(bool is_android) noexcept
{
    return is_android ? std::span<const VulkanDeviceProfile>(kAndroidVulkanProfiles)
                      : std::span<const VulkanDeviceProfile>(kDesktopVulkanProfiles);
}
} // namespace gfx::detail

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

CSDL3Video& DefaultVideo() noexcept
{
    static CSDL3Video s_video;
    return s_video;
}

void SetSustainedAuraCallback(SustainedAuraCallback fn) noexcept
{
    platform::gfx::detail::ActiveGPU().present.sustained_aura_cb = fn;
}

} // namespace platform

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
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
        if (mode == ActiveGPU().present.pending_vsync_mode && !ActiveGPU().present.vsync_dirty)
        {
            return 0;
        }
        ActiveGPU().present.pending_vsync_mode = mode;
        ActiveGPU().present.vsync_dirty = true;
        return 0;
    }

    PsyzVsyncMode PsxBackend_VideoGetVsyncMode(void)
    {
        return ActiveGPU().present.pending_vsync_mode;
    }
}
// NOLINTEND(readability-identifier-naming)
