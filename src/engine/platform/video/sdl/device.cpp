#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/video_types.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/gpu_frame_replay.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/quad_geometry.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/pass_table.h"
#include "engine/platform/video/sdl/scene_lights.h"
#include "engine/platform/video/sdl/vulkan_device.h"
#include "engine/platform/video/shader_hot_reload.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "internal.h"
#include <SDL3/SDL_cpuinfo.h>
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
CreateGraphicsPipelineMrt(SDL_GPUShader* vs, SDL_GPUShader* fs, SDL_GPUTextureFormat format,
                          SDL_GPUPrimitiveType prim, Uint32 pitch,
                          std::span<const SDL_GPUVertexAttribute> attribs,
                          SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                          SDL_GPUColorTargetBlendState blend = {},
                          std::span<const SDL_GPUTextureFormat> extra_color_formats = {})
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    const SDL_GPUVertexBufferDescription vb_desc{.slot = 0,
                                                 .pitch = pitch,
                                                 .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                 .instance_step_rate = 0};
    std::array<SDL_GPUColorTargetDescription, kMaxColorTargets> targets{};
    targets[0].format = format;
    targets[0].blend_state = blend;
    Uint32 num_targets = 1U;
    for (const SDL_GPUTextureFormat extra_fmt : extra_color_formats)
    {
        if (extra_fmt == SDL_GPU_TEXTUREFORMAT_INVALID || num_targets >= kMaxColorTargets)
        {
            break;
        }
        targets[num_targets++].format = extra_fmt;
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
CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs, SDL_GPUTextureFormat format,
                       SDL_GPUPrimitiveType prim, Uint32 pitch,
                       std::span<const SDL_GPUVertexAttribute> attribs,
                       SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                       SDL_GPUColorTargetBlendState blend = {},
                       SDL_GPUTextureFormat extra_color_format = SDL_GPU_TEXTUREFORMAT_INVALID)
{
    const std::array<SDL_GPUTextureFormat, 1> extras{extra_color_format};
    const std::span<const SDL_GPUTextureFormat> extra_span{
        extras.data(), extra_color_format != SDL_GPU_TEXTUREFORMAT_INVALID ? 1U : 0U};
    return CreateGraphicsPipelineMrt(vs, fs, format, prim, pitch, attribs, sample_count, blend,
                                     extra_span);
}

// Attribute 6 carries projected XYZ and the signed height as one float4.
static_assert(offsetof(GPUVertex, actor_height) ==
              offsetof(GPUVertex, projected) + 3 * sizeof(float));
constexpr std::array<SDL_GPUVertexAttribute, 9> kPsxVertexAttribs = {{
    {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, x))},
    {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GPUVertex, u))},
    {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GPUVertex, clut))},
    {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, static_cast<Uint32>(offsetof(GPUVertex, r))},
    {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GPUVertex, twin))},
    {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GPUVertex, u_min))},
    {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, static_cast<Uint32>(offsetof(GPUVertex, projected))},
    {7, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GPUVertex, hidden))},
    {8, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GPUVertex, shadow))},
}};

GPUPipelineHandle
CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                  SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1,
                  PsxBlendMode blend = PsxBlendMode::Opaque,
                  SDL_GPUTextureFormat extra_color_format = SDL_GPU_TEXTUREFORMAT_INVALID)
{
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex),
                                  kPsxVertexAttribs, sample_count, PsxBlendStateFor(blend),
                                  extra_color_format);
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
    std::uint32_t storage_textures = 0U;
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
    GPUShaderHandle shader = CreateSpvShader({view.data, view.size, spec.stage, spec.samplers,
                                              spec.uniform_buffers, spec.storage_textures});
    if (!shader)
    {
        error_out = std::format(R"(failed to create shader "{}": {})", spec.stem, SDL_GetError());
    }
    return shader;
}

GPUShaderHandle CreateLazyShader(const SpvShaderDesc& desc)
{
    // Variants with different descriptor or attachment layouts need independent overrides.
    static constexpr std::pair<const std::uint8_t*, std::string_view> kShaders[] = {
        {kPsxVertSpv, "psx.vert"},
        {kPsxFragSpv, "psx.frag"},
        {kLightMaskSpv, "light_mask.frag"},
        {kBattleActorSpv, "battle_actor.frag"},
        {kBattleRevealSpv, "battle_reveal.frag"},
        {kMaterialNormalSpv, "material_normal.frag"},
        {kFieldEffectsSpv, "field_effects.frag"},
        {kLightSceneSpv, "light_scene.frag"},
        {kLightCascadeSpv, "light_cascade.frag"},
        {kLightAoSpv, "light_ao.frag"},
        {kAuraSeedSpv, "aura_seed.frag"},
        {kAuraFieldSpv, "aura_field.frag"},
        {kLightCompositeSpv, "light_composite.frag"},
        {kPsxMsaaBlendFragSpv, "psx_msaa_blend.frag"},
        {kLayerCompositeFragSpv, "layer_composite.frag"},
        {kFacetCompositeFragSpv, "facet_composite.frag"},
        {kWeatherParticleVertSpv, "weather_particle.vert"},
        {kWeatherParticleFragSpv, "weather_particle.frag"},
        {kClearVertSpv, "clear.vert"},
        {kClearFragSpv, "clear.frag"},
        {kPresentVertSpv, "present.vert"},
        {kPresentFragSpv, "present.frag"},
        {kPostFxaaFragSpv, "post_fxaa.frag"},
        {kPostCrtFragSpv, "post_crt.frag"},
        {kPostCrtHeavyFragSpv, "post_crt_heavy.frag"},
        {kPostNtscFragSpv, "post_ntsc.frag"},
        {kPostLcdFragSpv, "post_lcd.frag"},
        {kPostSelectiveGlowFragSpv, "post_selective_glow.frag"},
        {kPostCoolShadowsFragSpv, "post_cool_shadows.frag"},
        {kPostDebandFragSpv, "post_deband.frag"},
        {kPostChromaFragSpv, "post_chroma.frag"},
        {kPostDownsampleFragSpv, "post_downsample.frag"},
        {kPostFsrEasuFragSpv, "post_fsr_easu.frag"},
        {kPostFsrRcasFragSpv, "post_fsr_rcas.frag"},
        {kPostSmaaEdgeFragSpv, "post_smaa_edge.frag"},
        {kPostSmaaWeightFragSpv, "post_smaa_weight.frag"},
        {kPostSmaaBlendFragSpv, "post_smaa_blend.frag"},
        {kPostCmaa2EdgeFragSpv, "post_cmaa2_edge.frag"},
        {kPostCmaa2BlendFragSpv, "post_cmaa2_blend.frag"},
        {kPostBloomDownFragSpv, "post_bloom_down.frag"},
        {kPostBloomUpFragSpv, "post_bloom_up.frag"},
        {kPostDofFragSpv, "post_dof.frag"},
    };
    const auto& overrides = ActiveGPU().res.shader_overrides;
    std::size_t count = 0U;
    std::string error;
    for (const auto& [bytes, stem] : kShaders)
    {
        if (desc.spv == bytes)
        {
            auto shader =
                CreateResolvedShader({stem, bytes, desc.spv_len, desc.stage, desc.samplers,
                                      desc.uniform_buffers, desc.storage_textures},
                                     overrides ? &*overrides : nullptr, count, error);
            if (!shader)
            {
                core::Log::Error("psyz", "{}", error);
            }
            return shader;
        }
    }
    return CreateSpvShader(desc);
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
    res.psx_layer_pipes = {};
    res.clear_depth_pipe.Reset();
    res.weather_pipe.Reset();
    res.weather_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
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
    ActiveGPU().res.light_occupancy_pipe = {};
    ActiveGPU().res.sole_contact_pipe = {};
    ActiveGPU().tex_cache.upscale_compute_pipe = {};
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
    if constexpr (kCurrentGpuPlatformPolicy.force_vsync_present_mode)
    {
        (void)dev;
        (void)window;
        (void)enable;
        (void)allow_immediate;
        return SDL_GPU_PRESENTMODE_VSYNC;
    }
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
}

SDL_GPUSwapchainComposition SelectSwapchainComposition(SDL_GPUDevice* dev, SDL_Window* window,
                                                       const HdrConfig& hdr_cfg,
                                                       HdrSwapchainMode& hdr_mode)
{
    hdr_mode = HdrSwapchainMode::Sdr;
    const bool allow_hdr = kCurrentGpuPlatformPolicy.require_explicit_hdr
                               ? (hdr_cfg.mode == HdrMode::On)
                               : (hdr_cfg.mode != HdrMode::Off);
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
    ClearLightingGatherCache(ActiveGPU());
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
    ActiveGPU().targets.light_occupancy.Reset();
    ActiveGPU().targets.white_fallback_tex.Reset();
    ActiveGPU().res.light_occupancy_pipe = {};
    ActiveGPU().res.sole_contact_pipe = {};
    ActiveGPU().tex_cache.upscale_compute_pipe = {};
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
    ActiveGPU().targets.compare_ref_tex.Reset();
    ActiveGPU().targets.compare_ref_w = 0U;
    ActiveGPU().targets.compare_ref_h = 0U;
    ActiveGPU().targets.compare_ref_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    ActiveGPU().targets.compare_ref_capture_pending = false;
    ActiveGPU().targets.compare_split_active = false;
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
    ActiveGPU().res.shader_overrides.reset();
    ActiveGPU().res.linear_sampler.Reset();
    ActiveGPU().res.linear_aniso_sampler.Reset();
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
void ConfigureFramesInFlight(SDL_GPUDevice* dev) noexcept
{
    constexpr Uint32 kTargetFramesInFlight = kCurrentGpuPlatformPolicy.target_frames_in_flight;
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
    core::Log::Warn("psyz", "no swapchain, window presentation disabled: {}", SDL_GetError());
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
    ActiveGPU().res.policy = ResolveGpuExecutionPolicy(caps, SDL_GetSystemRAM());
    if (ActiveGPU().tex_cache.tex_scale_budget_bytes == kDefaultTexScaleCacheBudgetBytes)
    {
        ActiveGPU().tex_cache.tex_scale_budget_bytes = ActiveGPU().res.policy.texture_budget;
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
    // A hidden SDL surface can be claimed without acquiring swapchain
    // images. Continuous offscreen rendering needs the same frame limit
    // as a headless target, including on drivers with headless surfaces.
    if (ActiveGPU().res.window_claim && !ActiveGPU().present.continuous_offscreen)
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
    std::uint32_t samplers, std::uint32_t ubos = 1U,
    std::array<SDL_GPUTextureFormat, kMaxExtraColorTargets>* cached_extras = nullptr,
    std::span<const SDL_GPUTextureFormat> extra_fmts = {})
{
    if (!ActiveGPU().res.device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    std::array<SDL_GPUTextureFormat, kMaxExtraColorTargets> normalized_extras{};
    normalized_extras.fill(SDL_GPU_TEXTUREFORMAT_INVALID);
    const std::size_t extra_count = std::min(extra_fmts.size(), kMaxExtraColorTargets);
    for (std::size_t i = 0U; i < extra_count; ++i)
    {
        normalized_extras[i] = extra_fmts[i];
    }
    const bool same_spv = cached_spv == nullptr || *cached_spv == frag_spv;
    const bool same_extra = cached_extras == nullptr || *cached_extras == normalized_extras;
    if (pipe && cached_fmt == format && same_spv && same_extra)
    {
        return pipe.Get();
    }
    const GPUShaderHandle vs =
        CreateLazyShader({platform::gfx::kPresentVertSpv, platform::gfx::kPresentVertSpvLen,
                          SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GPUShaderHandle fs =
        CreateLazyShader({frag_spv, frag_spv_len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, ubos});
    pipe = (vs && fs) ? CreateGraphicsPipelineMrt(vs.Get(), fs.Get(), format,
                                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {},
                                                  SDL_GPU_SAMPLECOUNT_1, {}, normalized_extras)
                      : GPUPipelineHandle{};
    cached_fmt = pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    if (cached_extras != nullptr)
    {
        if (pipe)
        {
            *cached_extras = normalized_extras;
        }
        else
        {
            cached_extras->fill(SDL_GPU_TEXTUREFORMAT_INVALID);
        }
    }
    if (cached_spv != nullptr)
    {
        *cached_spv = pipe ? frag_spv : nullptr;
    }
    return pipe.Get();
}
}

PostPassResource& PostPass(PostSlot slot) noexcept
{
    return ActiveGPU().res.post_passes[static_cast<std::size_t>(slot)];
}

SDL_GPUGraphicsPipeline* EnsureLayerCompositePipeline(SDL_GPUTextureFormat format)
{
    constexpr Uint32 kLayerCompositeSamplers = 3U;
    return EnsurePostPipeline(PostPass(PostSlot::LayerComposite), kLayerCompositeFragSpv,
                              kLayerCompositeFragSpvLen, format, kLayerCompositeSamplers);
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

SDL_GPUGraphicsPipeline*
EnsurePostPipelineMrt(PostPassResource& slot, const std::uint8_t* spv, std::size_t spv_len,
                      SDL_GPUTextureFormat format, std::uint32_t samplers, std::uint32_t ubos,
                      std::span<const SDL_GPUTextureFormat> extra_color_formats)
{
    return EnsureCachedFullscreenPipeline(slot.pipe, slot.pipe_format, &slot.pipe_spv, spv, spv_len,
                                          format, samplers, ubos, &slot.pipe_extra_formats,
                                          extra_color_formats);
}

SDL_GPUGraphicsPipeline* EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv,
                                            std::size_t spv_len, SDL_GPUTextureFormat format,
                                            std::uint32_t samplers, std::uint32_t ubos,
                                            SDL_GPUTextureFormat extra_color_format)
{
    const std::array<SDL_GPUTextureFormat, 1> extras{extra_color_format};
    const std::span<const SDL_GPUTextureFormat> extra_span{
        extras.data(), extra_color_format != SDL_GPU_TEXTUREFORMAT_INVALID ? 1U : 0U};
    return EnsurePostPipelineMrt(slot, spv, spv_len, format, samplers, ubos, extra_span);
}

// Unified 2-MRT LightAo pipeline (SV_Target0 = gather, SV_Target1 = LightVis).
// Eliminates kLightAoSingleSpv while keeping 0 Vulkan VUIDs via a bound LightVis target.
SDL_GPUGraphicsPipeline* EnsureLightAoPipeline(bool /*visibility*/)
{
    auto& pass = PostPass(PostSlot::LightVis);
    return EnsurePostPipeline(pass, kLightAoSpv, kLightAoSpvLen, LightAoFormat(), kLightAoSamplers,
                              2U, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
}

SDL_GPUTexture* CreateFrameTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                     SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
                                     SDL_GPUTextureUsageFlags usage, unsigned levels)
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
    info.num_levels = levels;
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
           g.present.dither_setting != 0 || g.present.texture_scale > 1 ||
           g.present.PostNeedsCoverage();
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
    out.psx_vs =
        CreateLazyShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U});
    out.psx_fs = CreateLazyShader(
        {kPsxFragSpv, kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, kPsxFragSamplers, 1U});
    out.seed_vs =
        CreateLazyShader({kPresentVertSpv, kPresentVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 0U});
    out.seed_fs = CreateLazyShader(
        {kPresentFragSpv, kPresentFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 2U});
    return out.psx_vs && out.psx_fs && out.seed_vs && out.seed_fs;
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
    const GPUShaderHandle psx_msaa_blend_fs = CreateLazyShader(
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
    if (slot.target)
    {
        ClearLightingGatherCache(ActiveGPU(), slot.target.Get());
    }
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
    const std::uint64_t want = ComputeWantedPostSlotMask(ActiveGPU());
    if ((want & (std::uint64_t{1U} << static_cast<unsigned>(PostSlot::LightScene))) == 0U)
    {
        ActiveGPU().targets.light_occupancy.Reset();
    }
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        if ((want & (std::uint64_t{1U} << i)) == 0U && ActiveGPU().res.post_passes[i].target)
        {
            auto& slot = ActiveGPU().res.post_passes[i];
            ClearLightingGatherCache(ActiveGPU(), slot.target.Get());
            slot.ResetTarget();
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
    if (ActiveGPU().present.vsync_mode == VsyncMode::Off ||
        ActiveGPU().present.vsync_mode == VsyncMode::Limitless)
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
    if (ActiveGPU().present.vsync_mode != VsyncMode::On && !smooth_high_hz &&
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
    if (gpu.present.continuous_offscreen)
    {
        return;
    }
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
    if (!gpu.present.headless_drawable && gpu.res.window != nullptr)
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
        CreateLazyShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    gpu.targets.scene_depth_format = SelectSceneDepthFormat();
    gpu.targets.scene_depth_mrt_supported = false;
    if (!vs)
    {
        return;
    }
    if (gpu.targets.scene_depth_format != SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        if (const auto fs_mrt = CreateLazyShader(
                {kLightMaskSpv, kLightMaskSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 2}))
        {
            const std::array<SDL_GPUTextureFormat, 2> extras{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                             gpu.targets.scene_depth_format};
            slot.pipe = CreateGraphicsPipelineMrt(
                vs.Get(), fs_mrt.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex), kPsxVertexAttribs,
                SDL_GPU_SAMPLECOUNT_1, PsxBlendStateFor(PsxBlendMode::Opaque), extras);
            gpu.targets.scene_depth_mrt_supported = static_cast<bool>(slot.pipe);
        }
    }
    if (!slot.pipe)
    {
        if (const auto fs_mrt = CreateLazyShader(
                {kLightMaskSpv, kLightMaskSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 2}))
        {
            const std::array<SDL_GPUTextureFormat, 2> extras{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
            slot.pipe = CreateGraphicsPipelineMrt(
                vs.Get(), fs_mrt.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex), kPsxVertexAttribs,
                SDL_GPU_SAMPLECOUNT_1, PsxBlendStateFor(PsxBlendMode::Opaque), extras);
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
        CreateLazyShader({kClearVertSpv, kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto cfs =
        CreateLazyShader({kClearFragSpv, kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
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
        CreateLazyShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto fs = CreateLazyShader({spv, len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, ubos});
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

void ResetTransientSceneEffects(GPUContext& gpu) noexcept
{
    ClearBattleImpactPulses();
    ClearRenderLightImpulses();
    ResetLocalLightTracker();
    ResetAuraPresentationTracker();
    ClearParticles();
    gpu.present.cam_delta_valid = false;
    gpu.present.last_weather_tick.reset();
}

void ClearLightPages(bool preserve_overlays) noexcept
{
    ClearLightingGatherCache(ActiveGPU());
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
        CreateLazyShader({kPsxVertSpv, kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto fs =
        CreateLazyShader({kPsxFragSpv, kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 2});
    if (!vs || !fs)
    {
        return false;
    }
    const SDL_GPUTextureFormat layer_fmt = LinearLightFormat();
    for (std::size_t i = 0; i < res.psx_layer_pipes.size(); ++i)
    {
        res.psx_layer_pipes[i] = CreateGraphicsPipeline(
            vs.Get(), fs.Get(), layer_fmt, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex),
            kPsxVertexAttribs, SDL_GPU_SAMPLECOUNT_1, PsxLayerBlendState(i));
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

static bool EnsureParticlePipeline(SDL_GPUTextureFormat target_fmt)
{
    auto& res = ActiveGPU().res;
    if (!res.device)
    {
        return false;
    }
    if (res.weather_pipe && res.weather_pipe_format == target_fmt)
    {
        return true;
    }
    const auto vs = CreateLazyShader(
        {kWeatherParticleVertSpv, kWeatherParticleVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const auto fs = CreateLazyShader(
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
    blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    res.weather_pipe = CreateGraphicsPipeline(
        vs.Get(), fs.Get(), target_fmt, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        sizeof(WeatherParticleVertex), kAttribs, SDL_GPU_SAMPLECOUNT_1, blend);
    res.weather_pipe_format = res.weather_pipe ? target_fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    return static_cast<bool>(res.weather_pipe);
}

bool EnsureWeatherPipeline(SDL_GPUTextureFormat target_fmt)
{
    if (!EnsureParticlePipeline(target_fmt))
    {
        return false;
    }
    auto& res = ActiveGPU().res;
    EnsureWeatherVertexBuffers(res);
    return res.weather_vbuf && res.weather_ibuf && res.weather_vtx_transfer;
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

void SetGpuDebugOverride(bool enabled) noexcept
{
    s_gpu_debug_override.store(enabled ? 1 : 0, std::memory_order_relaxed);
}

std::uint64_t DisplayConfigGenerationValue() noexcept
{
    return s_display_config_gen.load(std::memory_order_acquire);
}

SDL_GPUComputePipeline* TextureComputePipeline::Resolve(std::string_view stem,
                                                        std::span<const std::uint8_t> shader,
                                                        Uint32 group_x, Uint32 group_y,
                                                        Uint32 uniforms, Uint32 samplers)
{
    if (attempted)
    {
        return pipeline.Get();
    }
    attempted = true;
    const auto& gpu = ActiveGPU();
    auto* dev = gpu.res.device.get();
    if (!dev || !gpu.present.feature_caps.supports_compute)
    {
        return nullptr;
    }
    const auto& overrides = gpu.res.shader_overrides;
    std::vector<std::uint8_t> bytes;
    ShaderSpvView spv{};
    std::string error;
    if (!ResolveShaderSpv(stem, shader.data(), shader.size(), bytes, spv, error,
                          overrides ? &*overrides : nullptr))
    {
        return nullptr;
    }
    const SDL_GPUComputePipelineCreateInfo info{
        .code_size = spv.size,
        .code = spv.data,
        .entrypoint = "main",
        .format = SDL_GPU_SHADERFORMAT_SPIRV,
        .num_samplers = samplers,
        .num_readonly_storage_textures = 0U,
        .num_readonly_storage_buffers = 0U,
        .num_readwrite_storage_textures = 1U,
        .num_readwrite_storage_buffers = 0U,
        .num_uniform_buffers = uniforms,
        .threadcount_x = group_x,
        .threadcount_y = group_y,
        .threadcount_z = 1U,
        .props = 0,
    };
    pipeline.Reset(dev, SDL_CreateGPUComputePipeline(dev, &info));
    return pipeline.Get();
}

} // namespace detail

void WarmConfiguredPipelines()
{
    using namespace platform::gfx::detail;
    const auto& gpu = ActiveGPU();
    const auto& present = gpu.present;
    if (!gpu.res.IsDeviceReady() ||
        !ShouldWarmDeferredPipelines(kCurrentGpuPlatformPolicy.is_android,
                                     present.feature_caps.tier))
    {
        return;
    }
    if (gpu.post_warm_fn)
    {
        gpu.post_warm_fn();
    }
    // Warm the render formats selected by the session. Targets and particle
    // buffers remain lazy until the corresponding draws have real work.
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    constexpr std::uint32_t kLightCompositeSamplers = 9U;
    constexpr std::uint32_t kLightCompositeUbos = 4U;
    constexpr std::uint32_t kModUbos = 2U;
    if (present.LayerIsolationEligible(false, true))
    {
        (void)EnsureLayerPipelines();
        (void)EnsureLayerCompositePipeline(post_fmt);
    }
    if (present.LightingEnabled() || present.BattleRevealEnabled())
    {
        PrepareLightPipeline(PostPass(PostSlot::LightMask));
    }
    if (present.SceneEffectsEnabled() || present.render_overrides_any)
    {
        (void)EnsurePostPipeline(PostPass(PostSlot::LightScene), kLightSceneSpv, kLightSceneSpvLen,
                                 LinearLightFormat(), kLightSceneSamplers, kModUbos);
        (void)EnsureLightAoPipeline(true);
        (void)EnsurePostPipeline(PostPass(PostSlot::LightComposite), kLightCompositeSpv,
                                 kLightCompositeSpvLen, post_fmt, kLightCompositeSamplers,
                                 kLightCompositeUbos, BloomMipFormat());
        if (present.radiance_cascades > 0)
        {
            (void)EnsurePostPipeline(PostPass(PostSlot::LightEven), kLightCascadeSpv,
                                     kLightCascadeSpvLen, CascadeFormat(), kLightCascadeSamplers);
        }
        if (present.field_effects.status_aura_fx > 0 && present.feature_caps.supports_hdr_float)
        {
            constexpr SDL_GPUTextureFormat kAuraFmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
            (void)EnsurePostPipeline(PostPass(PostSlot::AuraSeed), kAuraSeedSpv, kAuraSeedSpvLen,
                                     kAuraFmt, 4U, 1U);
            (void)EnsurePostPipeline(PostPass(PostSlot::AuraFieldH), kAuraFieldSpv,
                                     kAuraFieldSpvLen, kAuraFmt, 2U, 1U);
        }
    }
    const auto& field = present.field_effects;
    if (field.Enabled() || present.render_overrides_any)
    {
        (void)EnsurePostPipeline(PostPass(PostSlot::FieldEffects), kFieldEffectsSpv,
                                 kFieldEffectsSpvLen, post_fmt, kFieldEffectsSamplers,
                                 kFieldEffectsUbos);
    }
    if (field.ambient_particles || field.weather || field.combat_particles || field.spell_particles)
    {
        (void)EnsureParticlePipeline(post_fmt);
    }
    if (present.BattleRevealEnabled())
    {
        (void)EnsurePostPipeline(PostPass(PostSlot::BattleReveal), kBattleRevealSpv,
                                 kBattleRevealSpvLen, post_fmt, kBattleRevealSamplers, 1U);
    }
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
        ClearLightingGatherCache(ActiveGPU());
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
    ActiveGPU().res.shader_overrides = std::move(compiled_cache);
    ResetLazyPipelinesAfterReload();
    InvalidatePausedSceneCache();
    ActiveGPU().motion_state.replay_dirty = true;
    ClearLightingGatherCache(ActiveGPU());
    BumpShaderReloadGeneration();
    const std::size_t count =
        dir.empty() ? kCoreShaderCount : std::max(candidate.override_count, validated_count);
    return {.ok = true, .reloaded_count = count, .error = {}};
}

} // namespace platform::gfx
