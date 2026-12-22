#include "console/backend.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "base/log.h"
#include "base/math.h"
#include "base/os.h"
#include "gpu_sdl3_internal.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/shader_hot_reload.h"
#include "platform/video/shaders/psx_spv.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <algorithm>
#include <array>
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

namespace frontend
{
namespace gpu_detail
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
GpuContext s_active_gpu;

struct SpvShaderDesc
{
    const std::uint8_t* spv = nullptr;
    std::size_t spv_len = 0;
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    std::uint32_t samplers = 0;
    std::uint32_t uniform_buffers = 0;
};

GpuShaderHandle CreateSpvShader(const SpvShaderDesc& desc)
{
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
    SDL_GPUShader* shader = CreateSpvShaderRaw(dev, desc.spv, desc.spv_len, desc.stage,
                                               desc.samplers, desc.uniform_buffers);
    return shader != nullptr ? GpuShaderHandle{dev, shader} : GpuShaderHandle{};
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

GpuPipelineHandle CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                         SDL_GPUTextureFormat format, SDL_GPUPrimitiveType prim,
                                         Uint32 pitch,
                                         std::span<const SDL_GPUVertexAttribute> attribs,
                                         SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                                         SDL_GPUColorTargetBlendState blend = {})
{
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
    const SDL_GPUVertexBufferDescription vb_desc{.slot = 0,
                                                 .pitch = pitch,
                                                 .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                 .instance_step_rate = 0};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state = blend;
    SDL_GPUGraphicsPipelineCreateInfo info{};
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
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

GpuPipelineHandle CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                    SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                                    PsxBlendMode blend = PsxBlendMode::Opaque)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 7> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GpuVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GpuVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GpuVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GpuVertex, u_min))},
        {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
         static_cast<Uint32>(offsetof(GpuVertex, projected))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GpuVertex), kAttribs,
                                  sample_count, PsxBlendStateFor(blend));
}

bool CreatePsxPipelineSet(SDL_GPUShader* vs, SDL_GPUShader* fs, SDL_GPUSampleCount sample_count,
                          std::array<GpuPipelineHandle, kPsxBlendPipeCount>& out)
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

GpuPipelineHandle CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 2> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(ClearVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(ClearVertex, r))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP, sizeof(ClearVertex),
                                  kAttribs);
}

GpuPipelineHandle CreatePresentPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                        SDL_GPUTextureFormat format,
                                        SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1)
{
    return CreateGraphicsPipeline(vs, fs, format, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {},
                                  sample_count);
}

constexpr std::size_t kCoreShaderCount = 4U;

struct CorePipelinesCandidate
{
    std::array<GpuPipelineHandle, kPsxBlendPipeCount> psx_pipes{};
    GpuPipelineHandle clear_pipe;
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

GpuShaderHandle CreateResolvedShader(const ResolvedShaderSpec& spec,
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
    GpuShaderHandle shader =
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
    const GpuShaderHandle psx_vs =
        CreateResolvedShader({"psx.vert", frontend::kPsxVertSpv, frontend::kPsxVertSpvLen,
                              SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             cache, overrides, error_out);
    const GpuShaderHandle psx_fs =
        CreateResolvedShader({"psx.frag", frontend::kPsxFragSpv, frontend::kPsxFragSpvLen,
                              SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U},
                             cache, overrides, error_out);
    const GpuShaderHandle clr_vs =
        CreateResolvedShader({"clear.vert", frontend::kClearVertSpv, frontend::kClearVertSpvLen,
                              SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                             cache, overrides, error_out);
    const GpuShaderHandle clr_fs =
        CreateResolvedShader({"clear.frag", frontend::kClearFragSpv, frontend::kClearFragSpvLen,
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
    auto& res = ActiveGpu().res;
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
    for (GpuComputePipelineHandle& pipe : ActiveGpu().tex_cache.upscale_compute_pipes)
    {
        pipe.Reset();
    }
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
    ActiveGpu().res.psx_pipes = std::move(candidate.psx_pipes);
    ActiveGpu().res.clear_pipe = std::move(candidate.clear_pipe);
    return true;
}

bool SetDriverVsync(bool enable, bool allow_immediate)
{
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
    if (dev == nullptr || !ActiveGpu().res.window_claim || ActiveGpu().res.window == nullptr)
    {
        return false;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (!enable)
    {
        if (SDL_WindowSupportsGPUPresentMode(dev, ActiveGpu().res.window,
                                             SDL_GPU_PRESENTMODE_MAILBOX))
        {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
        }
        else if (allow_immediate && SDL_WindowSupportsGPUPresentMode(dev, ActiveGpu().res.window,
                                                                     SDL_GPU_PRESENTMODE_IMMEDIATE))
        {
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        }
    }
    if (static_cast<int>(mode) == ActiveGpu().present.applied_present_mode)
    {
        return enable;
    }
    if (!SDL_SetGPUSwapchainParameters(dev, ActiveGpu().res.window,
                                       SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        return false;
    }
    ActiveGpu().present.applied_present_mode = static_cast<int>(mode);
    return enable;
}

void ReleasePostAndPresentTargets()
{
    for (PostPassResource& slot : ActiveGpu().res.post_passes)
    {
        slot.Reset();
    }
    ActiveGpu().targets.light_mask_dst.Reset();
    ActiveGpu().targets.light_mask_dst_w = 0U;
    ActiveGpu().targets.material_normal_dst.Reset();
    ActiveGpu().targets.material_normal_dst_w = 0U;
    ActiveGpu().targets.battle_actor_dst.Reset();
    ActiveGpu().targets.battle_actor_dst_w = 0U;
    ActiveGpu().targets.normal_fallback_tex.Reset();
    for (GpuComputePipelineHandle& pipe : ActiveGpu().tex_cache.upscale_compute_pipes)
    {
        pipe.Reset();
    }
    ActiveGpu().targets.present_tex.Reset();
    ActiveGpu().targets.present_tex_w = 0;
    ActiveGpu().targets.present_tex_h = 0;
    ActiveGpu().targets.rgb24_tex.Reset();
    ActiveGpu().targets.rgb24_tex_w = 0;
    ActiveGpu().targets.rgb24_tex_h = 0;
    ActiveGpu().targets.composite_tex.Reset();
    ActiveGpu().targets.composite_tex_w = 0;
    ActiveGpu().targets.composite_tex_h = 0;
    ActiveGpu().targets.composite_tex_format = SDL_GPU_TEXTUREFORMAT_INVALID;
}

void ReleaseGpuResources()
{
    WaitGpuIdle();
    for (GpuFenceHandle& fence : ActiveGpu().res.frame_fences)
    {
        fence.Reset();
    }
    ActiveGpu().res.readback_fence.Reset();
    ActiveGpu().res.readback_count = 0;
    ActiveGpu().res.readback_used = 0;
    for (GpuPipelineHandle& pipe : ActiveGpu().res.psx_pipes)
    {
        pipe.Reset();
    }
    ReleaseMsaaPipelines();
    ActiveGpu().res.clear_pipe.Reset();
    for (std::size_t i = 0U; i < kPresentPipelineCacheCount; ++i)
    {
        ActiveGpu().res.present_pipes[i].Reset();
        ActiveGpu().res.present_pipe_formats[i] = SDL_GPU_TEXTUREFORMAT_INVALID;
    }
    ReleasePostAndPresentTargets();
    ResetFieldMotion();
    ActiveGpu().targets.vram_1x.Reset();
    ActiveGpu().targets.vram_sample.Reset();
    ReleaseScaledTargets();
    ReleaseTexScaleCache(true);
    ActiveGpu().res.sampler.Reset();
    ActiveGpu().res.linear_sampler.Reset();
    ActiveGpu().res.vbuf.Reset();
    ActiveGpu().res.ibuf.Reset();
    ActiveGpu().res.clear_vbuf.Reset();
    ActiveGpu().res.vtx_transfer.Reset();
    ActiveGpu().res.upload_transfer.Reset();
    ActiveGpu().res.download_transfer.Reset();
    ActiveGpu().res.upload_used = 0;
    ActiveGpu().res.upload_needs_cycle = true;
    ResetGeometryRingCursors();
    ClearAllHwBlendDepth();
    ReleaseRgb24Shadow();
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const char* debug_env = core::GetEnv("PLATFORM_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    ActiveGpu().res.device.reset(
        SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug_mode, "vulkan"));
    if (!ActiveGpu().res.device)
    {
        const char* sdl_err = SDL_GetError();
        SetHostInitError(std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            sdl_err));
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}",
                    SDL_GetGPUDeviceDriver(ActiveGpu().res.device.get()));

    ActiveGpu().res.headless_mode = headless;
    ActiveGpu().res.window = headless ? nullptr : window;
    ActiveGpu().res.window_claim.Reset();
    if (ActiveGpu().res.window == nullptr)
    {
        return true;
    }

    if (SDL_ClaimWindowForGPUDevice(ActiveGpu().res.device.get(), ActiveGpu().res.window))
    {
        ActiveGpu().res.window_claim.Reset(ActiveGpu().res.device.get(), ActiveGpu().res.window);
    }
    else
    {
        core::Log::Warn("psyz", "no swapchain, presentation disabled: {}", SDL_GetError());
    }
    return true;
}

}

GpuContext& ActiveGpu()
{
    return s_active_gpu;
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (ActiveGpu().res.cmd == nullptr && ActiveGpu().res.device)
    {
        ActiveGpu().res.cmd = SDL_AcquireGPUCommandBuffer(ActiveGpu().res.device.get());
        if (ActiveGpu().res.cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return ActiveGpu().res.cmd;
}

namespace
{
void ResetSubmittedCmd()
{
    ActiveGpu().res.cmd = nullptr;
    ActiveGpu().res.upload_used = 0;
    ActiveGpu().res.upload_needs_cycle = true;
    ResetGeometryRingCursors();
    ResetTexScaleTransferCursor();
}

void WaitFence(SDL_GPUDevice* dev, const GpuFenceHandle& fence)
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
    if (ActiveGpu().res.cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(ActiveGpu().res.cmd);
        ResetSubmittedCmd();
    }
}

void SubmitCmdAndWait()
{
    if (ActiveGpu().res.cmd == nullptr)
    {
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
    const GpuFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().res.cmd));
    ResetSubmittedCmd();
    WaitFence(dev, fence);
}

void WaitGpuIdle()
{
    SubmitCmd();
    if (ActiveGpu().res.device)
    {
        SDL_WaitForGPUIdle(ActiveGpu().res.device.get());
    }
}

void NotifyGpuRebuild() noexcept
{
    const auto& gpu = ActiveGpu();
    if (gpu.gpu_rebuild_fn != nullptr)
    {
        gpu.gpu_rebuild_fn(gpu.gpu_rebuild_user);
    }
}

void SubmitFrame()
{
    if (ActiveGpu().res.cmd == nullptr)
    {
        return;
    }
    if (ActiveGpu().res.window_claim)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
    GpuFenceHandle& fence = ActiveGpu().res.frame_fences[ActiveGpu().res.frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().res.cmd));
    ResetSubmittedCmd();
    ActiveGpu().res.frame_fence_idx = (ActiveGpu().res.frame_fence_idx + 1) % kMaxFramesInFlight;
}

namespace
{
SDL_GPUGraphicsPipeline*
EnsureCachedFullscreenPipeline(GpuPipelineHandle& pipe, SDL_GPUTextureFormat& cached_fmt,
                               const std::uint8_t** cached_spv, const std::uint8_t* frag_spv,
                               std::size_t frag_spv_len, SDL_GPUTextureFormat format,
                               std::uint32_t samplers, std::uint32_t ubos = 1U)
{
    if (!ActiveGpu().res.device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    const bool same_spv = cached_spv == nullptr || *cached_spv == frag_spv;
    if (pipe && cached_fmt == format && same_spv)
    {
        return pipe.Get();
    }
    const GpuShaderHandle vs =
        CreateSpvShader({frontend::kPresentVertSpv, frontend::kPresentVertSpvLen,
                         SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GpuShaderHandle fs =
        CreateSpvShader({frag_spv, frag_spv_len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, ubos});
    pipe = (vs && fs) ? CreatePresentPipeline(vs.Get(), fs.Get(), format) : GpuPipelineHandle{};
    cached_fmt = pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    if (cached_spv != nullptr)
    {
        *cached_spv = pipe ? frag_spv : nullptr;
    }
    return pipe.Get();
}

std::array<bool, kPostSlotCount> ComputeWantedPostSlots() noexcept
{
    const GpuContext& g = ActiveGpu();
    const bool want_fxaa = (g.present.post_aa_mode == PostAaMode::Fxaa);
    const bool want_smaa = (g.present.post_aa_mode == PostAaMode::Smaa);
    const bool want_disp_post = (g.present.display_effect != DisplayEffect::None);
    const bool want_disp_mid = (g.present.display_effect == DisplayEffect::NtscCrt ||
                                g.present.display_effect == DisplayEffect::NtscCrtHeavy);
    const bool want_fsr = (g.present.present_shader == static_cast<int>(OutputFilter::Fsr1));
    std::array<bool, kPostSlotCount> want{};
    want[static_cast<std::size_t>(PostSlot::Downsample)] =
        (g.present.aa_mode == AntiAliasMode::Ssaa2x);
    want[static_cast<std::size_t>(PostSlot::Chroma)] = g.present.chroma_smooth;
    want[static_cast<std::size_t>(PostSlot::Deband)] =
        (g.present.dither_setting == static_cast<int>(DitherMode::Deband));
    want[static_cast<std::size_t>(PostSlot::Fxaa)] = want_fxaa;
    want[static_cast<std::size_t>(PostSlot::SmaaEdge)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaWeight)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaBlend)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::FsrEasu)] = want_fsr;
    want[static_cast<std::size_t>(PostSlot::FsrRcas)] = want_fsr;
    want[static_cast<std::size_t>(PostSlot::DisplayPre)] = want_disp_post;
    want[static_cast<std::size_t>(PostSlot::DisplayMid)] = want_disp_mid;
    want[static_cast<std::size_t>(PostSlot::LightMidpoint)] =
        g.LightingEnabled() && g.motion_state.motion_interpolation_mode > 0;
    want[static_cast<std::size_t>(PostSlot::LightMask)] = g.LightingEnabled();
    want[static_cast<std::size_t>(PostSlot::MaterialNormal)] =
        g.LightingEnabled() &&
        (g.present.material_normal_pages[0] || g.present.material_normal_pages[1]);
    want[static_cast<std::size_t>(PostSlot::MaterialNormalMidpoint)] =
        want[static_cast<std::size_t>(PostSlot::MaterialNormal)] &&
        g.motion_state.motion_interpolation_mode > 0;
    const bool battle_reveal_active =
        g.present.BattleRevealActiveFor(g.present.environment[0].region) ||
        g.present.BattleRevealActiveFor(g.present.environment[1].region);
    want[static_cast<std::size_t>(PostSlot::BattleActor)] = battle_reveal_active;
    want[static_cast<std::size_t>(PostSlot::BattleActorMidpoint)] =
        battle_reveal_active && g.motion_state.motion_interpolation_mode > 0;
    want[static_cast<std::size_t>(PostSlot::BattleReveal)] = battle_reveal_active;
    want[static_cast<std::size_t>(PostSlot::LightAo)] = g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::LightComposite)] = g.SceneEffectsEnabled();
    want[static_cast<std::size_t>(PostSlot::FieldEffects)] = g.present.field_effects.Enabled();
    for (auto slot : {PostSlot::LightScene, PostSlot::LightEven, PostSlot::LightOdd})
    {
        want[static_cast<std::size_t>(slot)] =
            g.present.radiance_cascades != 0 || g.present.render_overrides_scene;
    }
    return want;
}
}

PostPassResource& PostPass(PostSlot slot) noexcept
{
    return ActiveGpu().res.post_passes[static_cast<std::size_t>(slot)];
}

SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    auto& res = ActiveGpu().res;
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
        res.present_pipes[slot], res.present_pipe_formats[slot], nullptr, frontend::kPresentFragSpv,
        frontend::kPresentFragSpvLen, format, 1U);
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
    // Scene lighting and field effects are optional, so these pipelines would otherwise compile
    // during the first gameplay frame that enables them.
    constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    constexpr std::uint32_t kLightSceneSamplers = 2U;
    constexpr std::uint32_t kLightAoSamplers = 3U;
    constexpr std::uint32_t kLightCompositeSamplers = 5U;
    constexpr std::uint32_t kFieldEffectsSamplers = 2U;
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
    (void)EnsurePostPipeline(PostPass(PostSlot::BattleReveal), kBattleRevealSpv,
                             kBattleRevealSpvLen, kPostFmt, kLightAoSamplers, 1U);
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
    const GpuContext& g = ActiveGpu();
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
    return static_cast<bool>(ActiveGpu().targets.display_nx) &&
           ActiveGpu().targets.display_nx_scale > 0U;
}

unsigned ActiveRenderScale() noexcept
{
    return HasDisplayTarget() ? ActiveGpu().targets.display_nx_scale : 1U;
}

bool NeedsDisplayTarget(unsigned logical_res) noexcept
{
    const GpuContext& g = ActiveGpu();
    return logical_res > 1U || g.present.aa_mode != AntiAliasMode::Off || g.present.color_24bit ||
           g.present.tex_3d_filter != 0 || g.present.dither_setting != 0 ||
           g.present.texture_scale > 1;
}

unsigned TargetRenderScaleFor(unsigned logical_res) noexcept
{
    unsigned scale = logical_res;
    if (ActiveGpu().present.aa_mode == AntiAliasMode::Ssaa2x)
    {
        scale = std::min(logical_res * 2U, kMaxInternalRes);
    }
    const unsigned max_dim = static_cast<unsigned>(std::max(kVramWidth, WideLogicalWidth()));
    while (scale > 1U && max_dim * scale > kMaxTextureDim)
    {
        --scale;
    }
    return scale;
}

namespace
{
struct MsaaShaderSet
{
    GpuShaderHandle psx_vs;
    GpuShaderHandle psx_fs;
    GpuShaderHandle seed_vs;
    GpuShaderHandle seed_fs;
};

bool LoadMsaaShaderSet(MsaaShaderSet& out)
{
    constexpr std::uint32_t kPsxFragSamplers = 3U;
    std::size_t ignored_overrides = 0U;
    std::string error;
    out.psx_vs = CreateResolvedShader({"psx.vert", frontend::kPsxVertSpv, frontend::kPsxVertSpvLen,
                                       SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U},
                                      nullptr, ignored_overrides, error);
    out.psx_fs = CreateResolvedShader({"psx.frag", frontend::kPsxFragSpv, frontend::kPsxFragSpvLen,
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U},
                                      nullptr, ignored_overrides, error);
    out.seed_vs =
        CreateResolvedShader({"present.vert", frontend::kPresentVertSpv,
                              frontend::kPresentVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 0U},
                             nullptr, ignored_overrides, error);
    out.seed_fs =
        CreateResolvedShader({"present.frag", frontend::kPresentFragSpv,
                              frontend::kPresentFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 1U},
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
    if (!ActiveGpu().res.device || samples == SDL_GPU_SAMPLECOUNT_1)
    {
        return false;
    }
    if (ActiveGpu().res.psx_msaa_pipes[0] && ActiveGpu().res.msaa_seed_pipe &&
        ActiveGpu().res.msaa_pipe_samples == samples)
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
                                               ActiveGpu().res.psx_msaa_pipes);
    const GpuShaderHandle psx_msaa_blend_fs =
        CreateSpvShader({frontend::kPsxMsaaBlendFragSpv, frontend::kPsxMsaaBlendFragSpvLen,
                         SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U});
    if (psx_msaa_blend_fs)
    {
        ActiveGpu().res.psx_msaa_blend_pipe =
            CreatePsxPipeline(shaders.psx_vs.Get(), psx_msaa_blend_fs.Get(), samples);
    }
    ActiveGpu().res.msaa_seed_pipe =
        CreatePresentPipeline(shaders.seed_vs.Get(), shaders.seed_fs.Get(),
                              SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples);
    ActiveGpu().res.msaa_pipe_samples =
        (pipes_ok && ActiveGpu().res.msaa_seed_pipe) ? samples : SDL_GPU_SAMPLECOUNT_1;
    return pipes_ok && ActiveGpu().res.msaa_seed_pipe;
}

void ReleaseMsaaPipelines()
{
    for (GpuPipelineHandle& pipe : ActiveGpu().res.psx_msaa_pipes)
    {
        pipe.Reset();
    }
    ActiveGpu().res.psx_msaa_blend_pipe.Reset();
    ActiveGpu().res.msaa_seed_pipe.Reset();
    ActiveGpu().res.msaa_pipe_samples = SDL_GPU_SAMPLECOUNT_1;
}

SDL_GPUTextureFormat LinearLightFormat() noexcept
{
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
    constexpr SDL_GPUTextureFormat kHdrFmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    if (dev != nullptr && SDL_GPUTextureSupportsFormat(dev, kHdrFmt, SDL_GPU_TEXTURETYPE_2D,
                                                       SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                                                           SDL_GPU_TEXTUREUSAGE_SAMPLER))
    {
        return kHdrFmt;
    }
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

SDL_GPUTexture* EnsurePostTarget(PostPassResource& slot, unsigned w, unsigned h,
                                 SDL_GPUTextureFormat format)
{
    if (!ActiveGpu().res.device || w == 0U || h == 0U)
    {
        return nullptr;
    }
    if (slot.target && slot.target_w == w && slot.target_h == h && slot.target_format == format)
    {
        return slot.target.Get();
    }
    SDL_GPUDevice* dev = ActiveGpu().res.device.get();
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
        if (!want[i] && ActiveGpu().res.post_passes[i].target)
        {
            any_drop = true;
            break;
        }
    }
    if (!any_drop)
    {
        return;
    }
    if (ActiveGpu().res.device && ActiveGpu().res.init_ok && ActiveGpu().res.cmd == nullptr)
    {
        SDL_WaitForGPUIdle(ActiveGpu().res.device.get());
    }
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        if (!want[i])
        {
            ActiveGpu().res.post_passes[i].ResetTarget();
        }
    }
}

double DetectDisplayRefreshHz()
{
    SDL_DisplayID display_id =
        ActiveGpu().res.window != nullptr ? SDL_GetDisplayForWindow(ActiveGpu().res.window) : 0;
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
    if (ActiveGpu().present.vsync_mode == PSYZ_VSYNC_OFF ||
        ActiveGpu().present.vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SetDriverVsync(false, true);
        ActiveGpu().present.use_driver_vsync = false;
        return;
    }
    ActiveGpu().present.use_driver_vsync = SetDriverVsync(true, false);
    if (!ActiveGpu().present.use_driver_vsync)
    {
        return;
    }
    const double detected = DetectDisplayRefreshHz();
    if (ActiveGpu().present.vsync_mode != PSYZ_VSYNC_ON && target_fps > 0.0 &&
        std::abs(detected - target_fps) / target_fps > kRefreshTolerance)
    {
        SetDriverVsync(false, true);
        ActiveGpu().present.use_driver_vsync = false;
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
    ActiveGpu().present.target_fps = fps;
    ActiveGpu().present.target_frame_us = kMicrosPerSecond / fps;
    ActiveGpu().present.last_frame_time = SDL_GetPerformanceCounter();
    ConfigureVSync(fps);
}

bool InitGpuDevice(SDL_Window* window, bool headless)
{
    if (ActiveGpu().res.initialized)
    {
        return ActiveGpu().res.init_ok;
    }
    ActiveGpu().res.initialized = true;
    if (!CreateDeviceAndSwapchain(window, headless) || !CreateBuffersAndTextures() ||
        !CreatePipelines())
    {
        return false;
    }
    WarmUpscaleComputePipes();
    WarmDeferredPipelines();
    if (auto warm_post = ActiveGpu().post_warm_fn; warm_post != nullptr)
    {
        warm_post();
    }
    ActiveGpu().present.perf_freq = SDL_GetPerformanceFrequency();
    ActiveGpu().present.last_frame_time = SDL_GetPerformanceCounter();
    ActiveGpu().present.finish_time = ActiveGpu().present.last_frame_time;
    ActiveGpu().present.vsync_mode = ActiveGpu().present.pending_vsync_mode;
    ActiveGpu().present.vsync_dirty = false;
    UpdateTargetFramerate(kNtscFps);
    ActiveGpu().res.init_ok = true;
    if (ActiveGpu().overlay_hooks != nullptr)
    {
        ActiveGpu().overlay_hooks->OnInit(ActiveGpu().res.window, ActiveGpu().res.device.get());
    }
    return true;
}

void ShutdownGpuDevice()
{
    ResetGpuBusy();
    ActiveGpu().textures.reset();
    ActiveGpu().movie.reset();
    if (ActiveGpu().overlay_hooks != nullptr)
    {
        ActiveGpu().overlay_hooks->OnDestroy();
    }
    if (ActiveGpu().res.device)
    {
        ReleaseGpuResources();
        ActiveGpu().res.window_claim.Reset();
        ActiveGpu().res.device.reset();
    }
    ActiveGpu().res.window = nullptr;
    ActiveGpu().res.initialized = false;
    ActiveGpu().res.init_ok = false;
    ActiveGpu().res.swapchain_acquire_warned = false;
    ActiveGpu().present.applied_present_mode = -1;
    ClearUploadCache();
    ActiveGpu().targets.upload_total = 0U;
    ActiveGpu().targets.upload_skips = 0U;
}

void ResetGpuState()
{
    GpuContext& gpu = ActiveGpu();
    gpu.cur_tpage = 0;
    gpu.present.internal_res = 1U;
    gpu.present.pending_internal_res = 1U;
    gpu.batch.vram_dirty = {0, 0, 0, 0};
    gpu.batch.vram_dirty_tiles.fill(0ULL);
    gpu.batch.batch_sample_tiles.fill(0ULL);
    ClearUploadCache();
}

void GpuNotifyWindowResized(int width, int height)
{
    ActiveGpu().present.win_w = width;
    ActiveGpu().present.win_h = height;
}

void GpuNotifyDisplayChanged()
{
    if (ActiveGpu().res.init_ok)
    {
        ActiveGpu().present.vsync_dirty = true;
    }
}

void GpuNotifyLifecycleEvent(bool entering_background)
{
    auto& gpu = ActiveGpu();
    if (!gpu.res.device || !gpu.res.init_ok)
    {
        return;
    }
    if (entering_background)
    {
        // Note: OnAppEvent may fire from the Android UI thread; defer heavy flush/wait to the
        // render thread while clearing stale acquire warnings and flagging swapchain refresh.
        gpu.res.swapchain_acquire_warned = false;
        gpu.present.vsync_dirty = true;
        return;
    }
    gpu.res.swapchain_acquire_warned = false;
    gpu.present.vsync_dirty = true;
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
}

void GpuPrepareForSurfaceChange()
{
    if (!ActiveGpu().res.device || !ActiveGpu().res.init_ok)
    {
        return;
    }
    Draw_FlushBuffer();
    WaitGpuIdle();
}

void ApplyPendingDisplaySettings()
{
    ApplyPendingHostFullscreen();
    if (!ActiveGpu().res.device || !ActiveGpu().res.init_ok || !ActiveGpu().present.vsync_dirty)
    {
        return;
    }
    GpuPrepareForSurfaceChange();
    ActiveGpu().present.vsync_dirty = false;
    ActiveGpu().present.vsync_mode = ActiveGpu().present.pending_vsync_mode;
    ConfigureVSync(ActiveGpu().present.target_fps);
}

PresentRect DrawableSafeArea(int width, int height) noexcept
{
    const GpuContext& gpu = ActiveGpu();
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
    const GpuContext& gpu = ActiveGpu();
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
    constexpr float kQuarterTurn = 0.25F;
    constexpr float kGoldenPhase = 0.41F;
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
                     (effects.scene_detail ? kDetail : 0U);
    if (IsOutside(field.region) || field.region == SceneWater)
    {
        flags |= (static_cast<unsigned>(effects.weather) << kWeather) |
                 (effects.mist ? kMist : 0U) |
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
    if (effects.ambient_particles &&
        ((outside && field.region != SceneMap && field.region != SceneOutdoorBattle) ||
         field.region == SceneMine || field.region == SceneCamp))
    {
        flags |= kParticles;
    }
    if (effects.environment_light && outside)
    {
        flags |= kSunlight;
    }
    if (effects.water_effects && field.region == SceneWater)
    {
        flags |= kWater;
    }
    if (effects.footstep_particles && field.walking && (outside || field.region == SceneMine))
    {
        flags |= kFootsteps;
    }
    return flags == 0 ? 0 : flags | static_cast<unsigned>(field.region);
}

void PrepareLightPipeline(PostPassResource& slot)
{
    if (!slot.pipe)
    {
        const auto vs =
            CreateSpvShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
        const auto fs =
            CreateSpvShader({kLightMaskSpv, kLightMaskSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 2});
        if (!vs || !fs)
        {
            return;
        }
        slot.pipe = CreatePsxPipeline(vs.Get(), fs.Get());
    }
    auto& mat_slot = PostPass(PostSlot::MaterialNormal);
    if (!mat_slot.pipe)
    {
        const auto vs =
            CreateSpvShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
        const auto fs = CreateSpvShader(
            {kMaterialNormalSpv, kMaterialNormalSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1});
        if (vs && fs)
        {
            mat_slot.pipe = CreatePsxPipeline(vs.Get(), fs.Get());
        }
    }
    auto& actor_slot = PostPass(PostSlot::BattleActor);
    if (!actor_slot.pipe)
    {
        const auto vs =
            CreateSpvShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
        const auto fs = CreateSpvShader(
            {kBattleActorSpv, kBattleActorSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 2});
        if (vs && fs)
        {
            actor_slot.pipe = CreatePsxPipeline(vs.Get(), fs.Get());
        }
    }
}

void ClearLightPages() noexcept
{
    auto& gpu = ActiveGpu();
    gpu.present.light_pages = {};
    gpu.present.light_sources = {};
    gpu.present.material_normal_pages = {};
    gpu.present.battle_reveal_pages = {};
    gpu.present.environment = {};
    gpu.present.light_page_tick = {};
    gpu.present.pending_world_layer = false;
}

void ReleaseLightMaskDstIfWidthChanged(unsigned width) noexcept
{
    auto& targets = ActiveGpu().targets;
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
}

void ClearPostPage(PostSlot slot, unsigned width, const SDL_Rect& clear)
{
    if (auto* target = EnsurePostTarget(PostPass(slot), width, kWideBaseHeight))
    {
        FillTargetRect(target, width, kWideBaseHeight, clear, 0, 0, 0);
    }
}

void BeginLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGpu();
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
    gpu.present.light_sources[index] = environment.region == SceneCamp;
    gpu.present.material_normal_pages[index] = false;
    gpu.present.battle_reveal_pages[index] = false;
    gpu.present.environment[index] = environment;
    const bool midpoint = gpu.motion_state.motion.rendering;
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

void ActivateWorldLightPage(FieldEnvironment environment)
{
    auto& gpu = ActiveGpu();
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
        gpu.present.light_page_tick[index].reset();
        return;
    }
    gpu.present.scene_layer = psx::SceneLayer::World;
    BeginLightPage(environment);
}

namespace
{
void ClearInactiveLightPageIfNewTick(GpuContext& gpu) noexcept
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
        gpu.present.light_page_tick[index].reset();
    }
}
}

void SetSceneLayerNow(psx::SceneLayer layer, FieldEnvironment environment)
{
    auto& gpu = ActiveGpu();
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

void SetViewportClipNow(bool enabled)
{
    Draw_FlushBuffer();
    ActiveGpu().batch.clip_to_viewport = enabled;
}

void ApplyPendingWidescreen()
{
    GpuContext& gpu = ActiveGpu();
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
    if (gpu.res.headless_mode || gpu.present.win_w <= 0 || gpu.present.win_h <= 0)
    {
        SetWidescreenExtraCols(0);
        return;
    }
    const float horiz = static_cast<float>(gpu.disp_horiz) / kBaseHorizRange;
    float base_aspect = kAspectFourThirds * horiz;
    if (gpu.present.present_aspect_mode == AspectMode::ConsolePar)
    {
        base_aspect =
            ConsoleDisplayAspect(gpu.disp_horiz, gpu.present.disp_v_lines, gpu.present.display_pal);
    }
    const PresentRect safe = DrawableSafeArea(gpu.present.win_w, gpu.present.win_h);
    SetWidescreenExtraCols(ResolveWidescreenExtraCols(safe.w, safe.h, base_aspect));
}

void ApplyDisplayPendingChanges()
{
    if (!ActiveGpu().res.device && !InitPlatform())
    {
        return;
    }
    ApplyPendingInternalRes();
    if (ActiveGpu().present.cur_disp_w != ActiveGpu().disp_w ||
        ActiveGpu().present.cur_disp_h != ActiveGpu().disp_h)
    {
        ActiveGpu().present.cur_disp_w = ActiveGpu().disp_w;
        ActiveGpu().present.cur_disp_h = ActiveGpu().disp_h;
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

using namespace gpu_detail;

void SetOverlayHooks(IOverlayHooks* hooks)
{
    ActiveGpu().overlay_hooks = hooks;
    if (hooks != nullptr && ActiveGpu().res.device)
    {
        hooks->OnInit(ActiveGpu().res.window, ActiveGpu().res.device.get());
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
    ActiveGpu().present.present_aspect_mode = static_cast<AspectMode>(clamped);
}

int ResolveWidescreenExtraCols(int width, int height, float base_aspect) noexcept
{
    if (width <= 0 || height <= 0 || !std::isfinite(base_aspect) || base_aspect <= 0.0F)
    {
        return 0;
    }
    const double aspect = static_cast<double>(width) / static_cast<double>(height);
    const double extra = (aspect / static_cast<double>(base_aspect) - 1.0) *
                         (static_cast<double>(kWideBaseWidth) / 2.0);
    const auto limit = static_cast<double>(psx::kMaxWidescreenExtraCols);
    return static_cast<int>(std::lround(core::Clamp(extra, 0.0, limit)));
}

void SetWidescreenMode(int extra_cols, bool automatic)
{
    ActiveGpu().present.widescreen_auto = automatic;
    ActiveGpu().present.widescreen_pending = true;
    ActiveGpu().present.pending_widescreen_extra_cols = extra_cols;
}

void SetWidescreenExtraCols(int extra_cols)
{
    GpuContext& gpu = ActiveGpu();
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
    if (ActiveGpu().res.device && (ActiveGpu().targets.wide_target || ActiveGpu().targets.wide_dst))
    {
        NotifyGpuRebuild();
        WaitGpuIdle();
        ReleaseWideTargets();
    }
    psx::SetWidescreenHostExtraCols(render_extra);
    if (render_extra == 0)
    {
        ActiveGpu().present.display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

int GetWidescreenExtraCols()
{
    return ActiveGpu().present.present_widescreen_extra_cols;
}

void KeepWidescreenOverscan(bool enabled)
{
    ActiveGpu().present.keep_widescreen_overscan = enabled;
    SetWidescreenExtraCols(GetWidescreenExtraCols());
}

void MarkWidescreenWorld(std::uint64_t vblank)
{
    auto& gpu = ActiveGpu();
    if (gpu.present.keep_widescreen_overscan)
    {
        gpu.present.widescreen_world_tick = vblank;
    }
}

void SetPresentLinearFilter(bool linear)
{
    ActiveGpu().present.present_linear = linear;
}

void SetOutputFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kOutputFilterMax);
    if (ActiveGpu().present.present_shader == clamped)
    {
        return;
    }
    ActiveGpu().present.present_shader = clamped;
    ReleaseUnusedPostPasses();
}

void SetPresentShader(int preset)
{
    SetOutputFilter(preset);
}

void SetPostAaMode(int mode)
{
    const auto next = static_cast<PostAaMode>(core::Clamp(mode, 0, kPostAaModeMax));
    if (ActiveGpu().present.post_aa_mode == next)
    {
        return;
    }
    ActiveGpu().present.post_aa_mode = next;
    ReleaseUnusedPostPasses();
}

void SetDisplayEffect(int mode)
{
    const auto next = static_cast<DisplayEffect>(core::Clamp(mode, 0, kDisplayEffectMax));
    if (ActiveGpu().present.display_effect == next)
    {
        return;
    }
    ActiveGpu().present.display_effect = next;
    ReleaseUnusedPostPasses();
}

void SetFieldEffects(FieldEffects effects)
{
    auto& gpu = ActiveGpu();
    if (gpu.present.field_effects == effects)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.field_effects = effects;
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

void SetSceneLighting(int radiance, int shadows, LightControls controls)
{
    auto& gpu = ActiveGpu();
    radiance = core::Clamp(radiance, 0, 2);
    shadows = core::Clamp(shadows, 0, 2);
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
    if (ActiveGpu().present.texture_policy == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().present.texture_policy = next;
    ActiveGpu().motion_state.replay_dirty = true;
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
    if (ActiveGpu().present.post_filter == next && ActiveGpu().present.post_aa_mode == aa &&
        ActiveGpu().present.display_effect == eff)
    {
        return;
    }
    ActiveGpu().present.post_filter = next;
    ActiveGpu().present.post_aa_mode = aa;
    ActiveGpu().present.display_effect = eff;
    ReleaseUnusedPostPasses();
}

void SetDitherMode(int mode)
{
    const int clamped = core::Clamp(mode, 0, kDitherModeMax);
    const bool next_force = (clamped == kDitherOnMode);
    if (clamped == ActiveGpu().present.dither_setting &&
        next_force == ActiveGpu().present.dither_force_on)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().present.dither_setting = clamped;
    ActiveGpu().present.dither_force_on = next_force;
    ActiveGpu().motion_state.replay_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

void SetColor24Bit(bool enabled)
{
    if (ActiveGpu().present.color_24bit == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().present.color_24bit = enabled;
    ActiveGpu().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetChromaSmoothing(bool enabled)
{
    if (ActiveGpu().present.chroma_smooth == enabled)
    {
        return;
    }
    ActiveGpu().present.chroma_smooth = enabled;
    ReleaseUnusedPostPasses();
}

void SetAntiAliasMode(int mode)
{
    const auto next = static_cast<AntiAliasMode>(core::Clamp(mode, 0, kAntiAliasModeMax));
    if (ActiveGpu().present.aa_mode == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().present.aa_mode = next;
    ActiveGpu().motion_state.replay_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

int GetAntiAliasMode()
{
    return static_cast<int>(ActiveGpu().present.aa_mode);
}

void SetTextureFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kTextureFilterMax);
    if (ActiveGpu().present.tex_3d_filter == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().present.tex_3d_filter = clamped;
    ActiveGpu().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

void SetTexture3DFilter(int mode)
{
    SetTextureFilter(mode);
}

void SetTextureSource(std::unique_ptr<ITextureSource> source)
{
    ActiveGpu().textures = std::move(source);
}

void SetTextureModPacks(std::span<const std::filesystem::path> packs)
{
    auto& gpu = ActiveGpu();
    if (gpu.textures && gpu.textures->SetModPacks(packs))
    {
        ReleaseTexScaleCache();
        gpu.motion_state.replay_dirty = true;
    }
}

void SetMovieSource(std::unique_ptr<IMovieSource> source)
{
    ActiveGpu().movie = std::move(source);
    ActiveGpu().movie_start.reset();
    ActiveGpu().movie_tick.reset();
}

void SetTextureScale(int scale)
{
    const int normalized = NormalizeTextureScale(scale);
    if (ActiveGpu().present.texture_scale == normalized)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGpu().present.texture_scale = normalized;
    ActiveGpu().tex_cache.tex_scale_hits = 0U;
    ActiveGpu().tex_cache.tex_scale_misses = 0U;
    ActiveGpu().tex_cache.tex_scale_evictions = 0U;
    ActiveGpu().tex_cache.tex_scale_upload_us = 0.0;
    if (normalized > 0)
    {
        (void)EnsureRgb24Shadow();
    }
    else if (!ActiveGpu().display_rgb24)
    {
        ReleaseRgb24Shadow();
    }
    ActiveGpu().motion_state.replay_dirty = true;
    ApplyPendingInternalRes();
}

int GetTextureScale()
{
    return ActiveGpu().present.texture_scale;
}

void SetTextureScaleAlgo(int algo)
{
    const int clamped = core::Clamp(algo, 0, kTextureScaleAlgoMax);
    if (ActiveGpu().present.texture_scale_algo == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGpu().present.texture_scale_algo = clamped;
    ActiveGpu().motion_state.replay_dirty = true;
    ActiveGpu().tex_cache.tex_scale_hits = 0U;
    ActiveGpu().tex_cache.tex_scale_misses = 0U;
    ActiveGpu().tex_cache.tex_scale_evictions = 0U;
    ActiveGpu().tex_cache.tex_scale_upload_us = 0.0;
}

int GetTextureScaleAlgo()
{
    return ActiveGpu().present.texture_scale_algo;
}

void SetTextureScaleCacheBudgetBytes(std::uint64_t budget_bytes)
{
    constexpr std::uint64_t kMinBudgetBytes = 64ULL * 1024ULL;
    ActiveGpu().tex_cache.tex_scale_budget_bytes = std::max(budget_bytes, kMinBudgetBytes);
    if (ActiveGpu().tex_cache.tex_scale_cache_bytes > ActiveGpu().tex_cache.tex_scale_budget_bytes)
    {
        ReleaseTexScaleCache();
    }
}

std::uint64_t GetTextureScaleCacheBudgetBytes()
{
    return ActiveGpu().tex_cache.tex_scale_budget_bytes;
}

void SetMotionInterpolationMode(int mode)
{
    const int clamped = core::Clamp(mode, 0, kMotionInterpolationModeMax);
    if (clamped != ActiveGpu().motion_state.motion_interpolation_mode)
    {
        ResetFieldMotion();
        ActiveGpu().motion_state.motion_interpolation_mode = clamped;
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
    return ActiveGpu().motion_state.motion_interpolation_mode;
}

bool MotionInterpolationEnabled() noexcept
{
    return ActiveGpu().motion_state.motion_interpolation_mode > 0;
}

void SetMotionInterpolationAlpha(float vblank_alpha, bool fractional_present) noexcept
{
    auto& motion = ActiveGpu().motion_state.motion;
    motion.pending_alpha = core::Clamp(vblank_alpha, 0.0F, 1.0F);
    motion.fractional_present = fractional_present;
}

float MotionInterpolationAlphaValue() noexcept
{
    return ActiveGpu().motion_state.motion.pending_alpha;
}

double DisplayRefreshHz() noexcept
{
    return DetectDisplayRefreshHz();
}

void SetGpuRebuildCallback(void (*fn)(void*) noexcept, void* user) noexcept
{
    ActiveGpu().gpu_rebuild_fn = fn;
    ActiveGpu().gpu_rebuild_user = user;
}

void QueueFieldMotion(std::uint64_t vblank, bool continuous, const psx::FieldCameraSnapshot* camera)
{
    if (MotionInterpolationEnabled())
    {
        auto& motion = ActiveGpu().motion_state.motion;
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
    const float pending_alpha = ActiveGpu().motion_state.motion.pending_alpha;
    const bool fractional_present = ActiveGpu().motion_state.motion.fractional_present;
    ActiveGpu().motion_state.motion = {};
    ActiveGpu().motion_state.motion.pending_alpha = pending_alpha;
    ActiveGpu().motion_state.motion.fractional_present = fractional_present;
}

void SetFlashReduction(bool enabled)
{
    ActiveGpu().present.flash_reduction = enabled;
    if (!enabled)
    {
        ActiveGpu().present.frame_flash_peak = 0.0F;
        ActiveGpu().present.flash_damp_alpha = 0.0F;
    }
}

void SetScreenShakeOffset(float dx_norm, float dy_norm) noexcept
{
    ActiveGpu().present.shake_dx = dx_norm;
    ActiveGpu().present.shake_dy = dy_norm;
}

std::pair<float, float> GetScreenShakeOffset() noexcept
{
    return {ActiveGpu().present.shake_dx, ActiveGpu().present.shake_dy};
}

float GetFlashDampAlpha()
{
    return ActiveGpu().present.flash_damp_alpha;
}

DisplayViewport GetDisplayViewport()
{
    const SDL_Rect& r = ActiveGpu().present.last_dst_rect;
    return DisplayViewport{
        .x = r.x,
        .y = r.y,
        .w = r.w,
        .h = r.h,
        .disp_w = EffectiveDisplayWidth(),
        .disp_h = ActiveGpu().disp_h,
    };
}

psx::FrameInfo GetFrameInfo()
{
    return ActiveGpu().Frame();
}

const char* GetGpuDriverName()
{
    if (!ActiveGpu().res.device)
    {
        return "none";
    }
    const char* name = SDL_GetGPUDeviceDriver(ActiveGpu().res.device.get());
    return name != nullptr ? name : "unknown";
}

ShaderReloadResult ReloadShaders()
{
    using namespace gpu_detail;
    const std::filesystem::path dir = ShaderOverrideDirectory();
    CompiledShaderCache compiled_cache;
    std::size_t validated_count = 0U;
    std::string error;
    if (!dir.empty() &&
        !ValidateShaderOverrideDirectory(dir, validated_count, &compiled_cache, error))
    {
        return {.ok = false, .reloaded_count = 0U, .error = std::move(error)};
    }
    if (!ActiveGpu().res.device || !ActiveGpu().res.init_ok)
    {
        BumpShaderReloadGeneration();
        return {.ok = true, .reloaded_count = validated_count, .error = {}};
    }
    CorePipelinesCandidate candidate;
    if (!BuildCorePipelines(candidate, &compiled_cache, error))
    {
        return {.ok = false, .reloaded_count = 0U, .error = std::move(error)};
    }
    WaitGpuIdle();
    ActiveGpu().res.psx_pipes = std::move(candidate.psx_pipes);
    ActiveGpu().res.clear_pipe = std::move(candidate.clear_pipe);
    ResetLazyPipelinesAfterReload();
    ActiveGpu().motion_state.replay_dirty = true;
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

void SetDebugShowVram(bool show)
{
    if (ActiveGpu().present.debug_show_vram == show)
    {
        return;
    }
    ActiveGpu().present.debug_show_vram = show;
    if (show && !HasDisplayTarget())
    {
        ActiveGpu().present.display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

namespace
{
OutputFilter SafeOutputFilter(int raw) noexcept
{
    return raw >= static_cast<int>(OutputFilter::SharpBilinear) &&
                   raw <= static_cast<int>(OutputFilter::Fsr1)
               ? static_cast<OutputFilter>(raw)
               : OutputFilter::Nearest;
}

TextureFilter SafeTextureFilter(int raw) noexcept
{
    return raw >= static_cast<int>(TextureFilter::Nearest) &&
                   raw <= static_cast<int>(TextureFilter::PixelArtAA)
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
} // namespace

VideoConfigSnapshot GetVideoConfigSnapshot() noexcept
{
    const GpuContext& g = ActiveGpu();
    VsyncMode vsync = VsyncMode::Auto;
    if (g.present.pending_vsync_mode == PSYZ_VSYNC_OFF)
    {
        vsync = VsyncMode::Off;
    }
    else if (g.present.pending_vsync_mode == PSYZ_VSYNC_ON)
    {
        vsync = VsyncMode::On;
    }
    else if (g.present.pending_vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        vsync = VsyncMode::Limitless;
    }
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
        .vsync_mode = vsync,
    };
}

namespace
{

std::uint64_t ComputeGpuMemoryBytes() noexcept
{
    constexpr std::uint64_t kRgbaBytes = 4ULL;
    const auto add_tex = [](const GpuTextureHandle& tex, unsigned w, unsigned h,
                            unsigned mult = 1U) -> std::uint64_t
    {
        return tex ? (static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * kRgbaBytes *
                      static_cast<std::uint64_t>(mult))
                   : 0ULL;
    };
    const auto& gpu = ActiveGpu();
    std::uint64_t bytes = psx::kCanonicalVramBytes;
    bytes += add_tex(gpu.targets.vram_1x, kVramWidth, kVramHeight);
    bytes += add_tex(gpu.targets.vram_sample, kVramWidth, kVramHeight);
    const unsigned disp_w = static_cast<unsigned>(kVramWidth) * gpu.targets.display_nx_scale;
    const unsigned disp_h = static_cast<unsigned>(kVramHeight) * gpu.targets.display_nx_scale;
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
    bytes += gpu.res.upload_transfer ? kVramBytes : 0ULL;
    bytes += gpu.res.download_transfer ? kVramBytes : 0ULL;
    bytes += gpu.tex_cache.tex_scale_cache_bytes;
    bytes += gpu.tex_cache.tex_scale_transfer
                 ? static_cast<std::uint64_t>(gpu.tex_cache.tex_scale_transfer_bytes)
                 : 0ULL;
    return bytes;
}

}

VideoStats GetVideoStats()
{
    const auto& gpu = ActiveGpu();
    VideoStats out{};
    out.frame_time_ms = gpu.present.stats.last_frame_time_us / kMicrosPerMs;
    out.draw_time_ms = gpu.present.stats.last_draw_time_us / kMicrosPerMs;
    out.fps = out.frame_time_ms > 0.0 ? (kMsPerSecond / out.frame_time_ms) : 0.0;
    out.internal_res = gpu.present.internal_res;
    out.gpu_batches = gpu.present.last_batches;
    out.gpu_triangles = gpu.present.last_triangles;
    out.gpu_hazard_flushes = gpu.present.last_hazard_flushes;
    out.vram_used_bytes = ComputeGpuMemoryBytes();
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
    const auto& gpu = ActiveGpu();
    return FrameVideoStats{
        .draw_time_ms = gpu.present.stats.last_draw_time_us / kMicrosPerMs,
        .gpu_batches = gpu.present.last_batches,
        .gpu_triangles = gpu.present.last_triangles,
        .gpu_hazard_flushes = gpu.present.last_hazard_flushes,
    };
}

bool IsDriverVsyncActive() noexcept
{
    return ActiveGpu().present.stats.using_driver_vsync;
}

void ClearTargetsForSoftReset()
{
    if (!ActiveGpu().res.init_ok || !ActiveGpu().targets.vram_1x)
    {
        return;
    }
    const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
    FillTargetRect(ActiveGpu().targets.vram_1x.Get(), kVramWidth, kVramHeight, full, 0, 0, 0);
    MarkVramDirty(full);
    ClearAllHwBlendDepth();
    if (HasDisplayTarget())
    {
        const unsigned rs = ActiveRenderScale();
        const SDL_Rect scaled = ScaleRect(full, rs);
        FillTargetRect(ActiveGpu().targets.display_nx.Get(), kVramWidth * rs, kVramHeight * rs,
                       scaled, 0, 0, 0);
        ActiveGpu().targets.msaa_dirty_rect = scaled;
        ActiveGpu().targets.msaa_needs_resolve = false;
    }
    if (ActiveGpu().targets.wide_target)
    {
        const SDL_Rect wide{0, 0, static_cast<int>(ActiveGpu().targets.wide_target_w),
                            static_cast<int>(ActiveGpu().targets.wide_target_h)};
        FillTargetRect(ActiveGpu().targets.wide_target.Get(), ActiveGpu().targets.wide_target_w,
                       ActiveGpu().targets.wide_target_h, wide, 0, 0, 0);
        ActiveGpu().targets.wide_msaa_dirty_rect = wide;
        ActiveGpu().targets.wide_msaa_needs_resolve = false;
    }
}

void ResetGpuForSoftReset()
{
    ActiveGpu().motion_state.frame_replay.Clear();
    Draw_Reset();
    ActiveGpu().present.widescreen_world_tick.reset();
    ActiveGpu().present.guest_draw_tick = 0;
    ClearUploadCache();
    ReleaseTexScaleCache();
    ActiveGpu().disp_on = false;
    ActiveGpu().display_rgb24 = false;
    ActiveGpu().targets.rgb24_dirty = true;
    if (ActiveGpu().present.texture_scale > 0 &&
        ActiveGpu().targets.rgb24_shadow.size() == kVramPixels)
    {
        std::fill(ActiveGpu().targets.rgb24_shadow.begin(), ActiveGpu().targets.rgb24_shadow.end(),
                  static_cast<std::uint16_t>(0U));
        ActiveGpu().targets.rgb24_shadow_valid = true;
        MarkShadowTilesValid({0, 0, kVramWidth, kVramHeight});
    }
    else
    {
        ReleaseRgb24Shadow();
    }
    ActiveGpu().draw_offset_x = 0;
    ActiveGpu().draw_offset_y = 0;
    ActiveGpu().area_start_x = 0;
    ActiveGpu().area_start_y = 0;
    ActiveGpu().area_end_x = kVramWidth - 1;
    ActiveGpu().area_end_y = kVramHeight - 1;
    ActiveGpu().batch.scissor = {0, 0, kVramWidth, kVramHeight};
    ClearTargetsForSoftReset();
}

void CSDL3Video::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void CSDL3Video::Reset()
{
    ActiveGpu().motion_state.frame_replay.Clear();
    Draw_Reset();
}

void CSDL3Video::HardReset()
{
    ResetGpuForSoftReset();
}

void CSDL3Video::DisplayEnable(bool on)
{
    Draw_DisplayEnable(on ? 1U : 0U);
}

void CSDL3Video::DisplayArea(unsigned int x, unsigned int y)
{
    ActiveGpu().motion_state.frame_replay.BeginDisplayFrame();
    ActiveGpu().motion_state.replay_dirty = false;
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
    ActiveGpu().motion_state.frame_replay.Record(TexpageCommand{mode});
    Draw_SetTexpageMode(&mode);
}

void CSDL3Video::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y)
{
    ActiveGpu().motion_state.frame_replay.Record(
        TextureWindowCommand{mask_x, mask_y, off_x, off_y});
    Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void CSDL3Video::SetSceneLayer(psx::SceneLayer layer, FieldEnvironment environment)
{
    if (layer == psx::SceneLayer::World && !ActiveGpu().display_rgb24)
    {
        // Keep widescreen active whenever a 3D world-backed scene is drawn (including dialogs,
        // Camp Tent prompts, shops, camera look, battles, and transitions where Camera_Update
        // may pause for >4 VBlanks).
        MarkWidescreenWorld(CurrentVideoTick());
    }
    // Always record scene layers so paused-overlay replay works when toggling lighting ON from Off.
    ActiveGpu().motion_state.replay_world_layer = (layer == psx::SceneLayer::World);
    ActiveGpu().motion_state.frame_replay.Record(SceneLayerCommand{layer, environment});
    const auto& gpu = ActiveGpu();
    const bool reveal_transition =
        gpu.present.BattleRevealActiveFor(environment.region) ||
        (gpu.present.scene_layer != psx::SceneLayer::Inactive && gpu.present.BattleRevealEnabled());
    if (gpu.LightingEnabled() || reveal_transition)
    {
        SetSceneLayerNow(layer, environment);
    }
}

void CSDL3Video::SetViewportClip(bool enabled)
{
    ActiveGpu().motion_state.frame_replay.Record(ViewportClipCommand{enabled});
    SetViewportClipNow(enabled);
}

void CSDL3Video::SetAreaStart(int x, int y)
{
    ActiveGpu().motion_state.frame_replay.Record(AreaStartCommand{x, y});
    Draw_SetAreaStart(x, y);
}

void CSDL3Video::SetAreaEnd(int x, int y)
{
    ActiveGpu().motion_state.frame_replay.Record(AreaEndCommand{x, y});
    Draw_SetAreaEnd(x, y);
}

void CSDL3Video::SetOffset(int x, int y)
{
    ActiveGpu().motion_state.frame_replay.Record(OffsetCommand{x, y});
    Draw_SetOffset(x, y);
}

void CSDL3Video::SetMask(int set_mask, int check_mask)
{
    ActiveGpu().motion_state.frame_replay.Record(MaskCommand{set_mask, check_mask});
    Draw_SetMask(set_mask, check_mask);
}

void CSDL3Video::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b)
{
    ActiveGpu().present.guest_draw_tick = CurrentVideoTick();
    ActiveGpu().motion_state.frame_replay.Record(ClearCommand{rect, r, g, b});
    Draw_ClearImage(&rect, r, g, b);
}

void CSDL3Video::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    ActiveGpu().present.guest_draw_tick = CurrentVideoTick();
    if (pixels != nullptr && rect.w > 0 && rect.h > 0)
    {
        const auto* words = reinterpret_cast<const std::uint32_t*>(ResolveLoadImageSource(pixels));
        ActiveGpu().motion_state.frame_replay.Record(LoadCommand{rect},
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
    ActiveGpu().present.guest_draw_tick = CurrentVideoTick();
    ActiveGpu().motion_state.frame_replay.Record(MoveCommand{rect, dst_x, dst_y});
    Draw_MoveImage(&rect, dst_x, dst_y);
}

int CSDL3Video::PushPrim(const std::uint32_t* packets, int max_len)
{
    ActiveGpu().present.guest_draw_tick = CurrentVideoTick();
    auto owner = ResolvePrimitiveOwner(packets);
    if (owner.anchored && ActiveGpu().textures)
    {
        owner.offset = ActiveGpu().textures->SpriteOffsetFor(packets);
    }
    ActiveGpu().motion_state.motion.owner = owner;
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
        ActiveGpu().motion_state.frame_replay.Record(
            PrimCommand{.anchor_y = owner.anchor_y,
                        .anchored = owner.anchored,
                        .raised = owner.raised,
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
    return frontend::GetFrameInfo();
}

bool CSDL3Video::CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                 std::vector<std::uint8_t>& gpu_out)
{
    return CaptureVramAndGpuSnapshot(vram_out, gpu_out);
}

bool CSDL3Video::RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                 std::span<const std::uint8_t> gpu_in)
{
    return RestoreVramAndGpuSnapshot(vram_in, gpu_in);
}

CSDL3Video& DefaultVideo() noexcept
{
    static CSDL3Video s_video;
    return s_video;
}

} // namespace frontend

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace frontend::gpu_detail;

    unsigned PsxBackend_VideoGetInternalResolution(void)
    {
        return ActiveGpu().present.internal_res;
    }

    int PsxBackend_VideoSetInternalResolution(unsigned multiplier)
    {
        if (multiplier > PSYZ_INTERNAL_RES_MAX)
        {
            return -1;
        }
        ActiveGpu().present.pending_internal_res = multiplier;
        return 0;
    }

    int PsxBackend_VideoSetVsyncMode(PsyzVsyncMode mode)
    {
        if (mode == ActiveGpu().present.pending_vsync_mode && !ActiveGpu().present.vsync_dirty)
        {
            return 0;
        }
        ActiveGpu().present.pending_vsync_mode = mode;
        ActiveGpu().present.vsync_dirty = true;
        return 0;
    }

    PsyzVsyncMode PsxBackend_VideoGetVsyncMode(void)
    {
        return ActiveGpu().present.pending_vsync_mode;
    }
}
// NOLINTEND(readability-identifier-naming)
