#include "console/gpu/video.h"
#include "console/psyq/libgpu.h"

#include "base/log.h"
#include "base/os.h"
#include "gpu_sdl3_internal.h"
#include "platform/classic/video/psx_spv.h"
#include "platform/classic/video/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>

namespace platform
{
namespace gfx::detail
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
};

GPUShaderHandle CreateSpvShader(const SpvShaderDesc& desc)
{
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    if ((SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("psyz", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return {};
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = desc.stage;
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.code = desc.spv;
    info.code_size = desc.spv_len;
    info.entrypoint = "main";
    info.num_samplers = desc.samplers;
    info.num_uniform_buffers = desc.uniform_buffers;
    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
        return {};
    }
    return {dev, shader};
}

GPUPipelineHandle CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                         SDL_GPUTextureFormat format, SDL_GPUPrimitiveType prim,
                                         Uint32 pitch,
                                         std::span<const SDL_GPUVertexAttribute> attribs)
{
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    const SDL_GPUVertexBufferDescription vb_desc{.slot = 0,
                                                 .pitch = pitch,
                                                 .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                 .instance_step_rate = 0};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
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
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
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

GPUPipelineHandle CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 6> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GPUVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GPUVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GPUVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GPUVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GPUVertex, u_min))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GPUVertex), kAttribs);
}

GPUPipelineHandle CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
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

bool CreatePipelines()
{
    const GPUShaderHandle psx_vs = CreateSpvShader(
        {platform::kPsxVertSpv, platform::kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GPUShaderHandle psx_fs = CreateSpvShader(
        {platform::kPsxFragSpv, platform::kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1});
    const GPUShaderHandle clr_vs = CreateSpvShader(
        {platform::kClearVertSpv, platform::kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GPUShaderHandle clr_fs = CreateSpvShader(
        {platform::kClearFragSpv, platform::kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (psx_vs && psx_fs && clr_vs && clr_fs)
    {
        ActiveGPU().psx_pipe = CreatePsxPipeline(psx_vs.Get(), psx_fs.Get());
        ActiveGPU().clear_pipe = CreateClearPipeline(clr_vs.Get(), clr_fs.Get());
    }
    return ActiveGPU().psx_pipe && ActiveGPU().clear_pipe;
}

void ReleaseGPUResources()
{
    SubmitCmd();
    SDL_WaitForGPUIdle(ActiveGPU().device.get());
    for (GPUFenceHandle& fence : ActiveGPU().frame_fences)
    {
        fence.Reset();
    }
    ActiveGPU().readback_fence.Reset();
    ActiveGPU().readback_count = 0;
    ActiveGPU().readback_used = 0;
    ActiveGPU().psx_pipe.Reset();
    ActiveGPU().clear_pipe.Reset();
    ActiveGPU().present_pipe.Reset();
    ActiveGPU().present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    ActiveGPU().rgb24_tex.Reset();
    ActiveGPU().rgb24_tex_w = 0;
    ActiveGPU().rgb24_tex_h = 0;
    ActiveGPU().vram_1x.Reset();
    ActiveGPU().vram_sample.Reset();
    ActiveGPU().sampler.Reset();
    ActiveGPU().vbuf.Reset();
    ActiveGPU().ibuf.Reset();
    ActiveGPU().clear_vbuf.Reset();
    ActiveGPU().vtx_transfer.Reset();
    ActiveGPU().upload_transfer.Reset();
    ActiveGPU().download_transfer.Reset();
    ActiveGPU().upload_used = 0;
    ActiveGPU().upload_needs_cycle = true;
    ActiveGPU().vtx_transfer_used = 0;
    ActiveGPU().vtx_transfer_cycle = true;
    ActiveGPU().vbuf_used = 0;
    ActiveGPU().vbuf_cycle = true;
    ActiveGPU().ibuf_used = 0;
    ActiveGPU().ibuf_cycle = true;
    ReleaseRgb24Shadow();
}

struct VulkanProfile
{
    std::uint32_t api_major = 1U;
    std::uint32_t api_minor = 0U;
    bool anisotropy = false;
    bool use_vulkan_options = true;
};

constexpr std::uint32_t MakeVulkanApiVersion(std::uint32_t major, std::uint32_t minor,
                                             std::uint32_t patch = 0U) noexcept
{
    constexpr std::uint32_t kMajorShift = 22U;
    constexpr std::uint32_t kMinorShift = 12U;
    return (major << kMajorShift) | (minor << kMinorShift) | patch;
}

// Upgrade rule: bump profile/options (including SDL_GPUVulkanOptions::feature_list for Vulkan
// 1.1/1.2/1.3 features) only when adding rendering passes that consume them.
constexpr std::array<VulkanProfile, 6> kVulkanProfiles{{
    {.api_major = 1U, .api_minor = 3U, .anisotropy = true},
    {.api_major = 1U, .api_minor = 1U, .anisotropy = true},
    {.api_major = 1U, .api_minor = 1U, .anisotropy = false},
    {.api_major = 1U, .api_minor = 0U, .anisotropy = true},
    {.api_major = 1U, .api_minor = 0U, .anisotropy = false},
    {.api_major = 1U, .api_minor = 0U, .anisotropy = false, .use_vulkan_options = false},
}};

SDL_GPUDevice* TryCreateVulkanDeviceWithProfile(bool debug_mode, const VulkanProfile& profile)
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
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(
        props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN,
                           profile.anisotropy);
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

SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode, VulkanProfile* negotiated_out)
{
    for (const VulkanProfile& profile : kVulkanProfiles)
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
                .api_major = 1U, .api_minor = 0U, .anisotropy = false, .use_vulkan_options = false};
        }
        return dev;
    }
    if (negotiated_out != nullptr)
    {
        *negotiated_out = {};
    }
    return nullptr;
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const char* debug_env = core::GetEnv("BOF3_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    VulkanProfile negotiated{};
    ActiveGPU().device.reset(CreateVulkanGpuDevice(debug_mode, &negotiated));
    if (!ActiveGPU().device)
    {
        SetHostInitError(std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            SDL_GetError()));
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {} api={}.{} aniso={}",
                    SDL_GetGPUDeviceDriver(ActiveGPU().device.get()), negotiated.api_major,
                    negotiated.api_minor, negotiated.anisotropy);

    ActiveGPU().headless_mode = headless;
    ActiveGPU().window = headless ? nullptr : window;
    ActiveGPU().window_claim.Reset();
    if (ActiveGPU().window == nullptr)
    {
        return true;
    }
    if (SDL_ClaimWindowForGPUDevice(ActiveGPU().device.get(), ActiveGPU().window))
    {
        ActiveGPU().window_claim.Reset(ActiveGPU().device.get(), ActiveGPU().window);
        return true;
    }
    SetHostInitError(std::format("Vulkan presentation failed ({}).", SDL_GetError()));
    return false;
}

void ResetSubmittedCmd()
{
    ActiveGPU().cmd = nullptr;
    ActiveGPU().upload_used = 0;
    ActiveGPU().upload_needs_cycle = true;
    ActiveGPU().vtx_transfer_used = 0;
    ActiveGPU().vtx_transfer_cycle = true;
    ActiveGPU().vbuf_used = 0;
    ActiveGPU().vbuf_cycle = true;
    ActiveGPU().ibuf_used = 0;
    ActiveGPU().ibuf_cycle = true;
}

void WaitFence(SDL_GPUDevice* dev, const GPUFenceHandle& fence)
{
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1);
    }
}

}

GPUContext& ActiveGPU()
{
    return s_active_gpu;
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (ActiveGPU().cmd == nullptr && ActiveGPU().device)
    {
        ActiveGPU().cmd = SDL_AcquireGPUCommandBuffer(ActiveGPU().device.get());
        if (ActiveGPU().cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return ActiveGPU().cmd;
}

void SubmitCmd()
{
    if (ActiveGPU().cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(ActiveGPU().cmd);
        ResetSubmittedCmd();
    }
}

void SubmitCmdAndWait()
{
    if (ActiveGPU().cmd == nullptr)
    {
        return;
    }
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    const GPUFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().cmd));
    ResetSubmittedCmd();
    WaitFence(dev, fence);
}

void SubmitFrame()
{
    if (ActiveGPU().cmd == nullptr)
    {
        return;
    }
    if (ActiveGPU().window_claim)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    GPUFenceHandle& fence = ActiveGPU().frame_fences[ActiveGPU().frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().cmd));
    ResetSubmittedCmd();
    ActiveGPU().frame_fence_idx = (ActiveGPU().frame_fence_idx + 1) % kMaxFramesInFlight;
}

SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    if (!ActiveGPU().device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (ActiveGPU().present_pipe && ActiveGPU().present_pipe_format == format)
    {
        return ActiveGPU().present_pipe.Get();
    }
    const GPUShaderHandle vs =
        CreateSpvShader({platform::kPresentVertSpv, platform::kPresentVertSpvLen,
                         SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GPUShaderHandle fs =
        CreateSpvShader({platform::kPresentFragSpv, platform::kPresentFragSpvLen,
                         SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1});
    ActiveGPU().present_pipe =
        (vs && fs) ? CreateGraphicsPipeline(vs.Get(), fs.Get(), format,
                                            SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {})
                   : GPUPipelineHandle{};
    ActiveGPU().present_pipe_format =
        ActiveGPU().present_pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return ActiveGPU().present_pipe.Get();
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

void ConfigureVSync()
{
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    if (dev == nullptr || !ActiveGPU().window_claim || ActiveGPU().window == nullptr)
    {
        return;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
#ifndef __ANDROID__
    if (SDL_WindowSupportsGPUPresentMode(dev, ActiveGPU().window, SDL_GPU_PRESENTMODE_MAILBOX))
    {
        mode = SDL_GPU_PRESENTMODE_MAILBOX;
    }
    else if (SDL_WindowSupportsGPUPresentMode(dev, ActiveGPU().window,
                                              SDL_GPU_PRESENTMODE_IMMEDIATE))
    {
        mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
    }
#endif
    if (static_cast<int>(mode) == ActiveGPU().applied_present_mode)
    {
        return;
    }
    if (SDL_SetGPUSwapchainParameters(dev, ActiveGPU().window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                      mode))
    {
        ActiveGPU().applied_present_mode = static_cast<int>(mode);
    }
}

bool InitGPUDevice(SDL_Window* window, bool headless)
{
    if (ActiveGPU().initialized)
    {
        return ActiveGPU().init_ok;
    }
    ActiveGPU().initialized = true;
    if (!CreateDeviceAndSwapchain(window, headless) || !CreateBuffersAndTextures() ||
        !CreatePipelines())
    {
        return false;
    }
    ConfigureVSync();
    ActiveGPU().init_ok = true;
    return true;
}

void ShutdownGPUDevice()
{
    if (ActiveGPU().device)
    {
        ReleaseGPUResources();
        ActiveGPU().window_claim.Reset();
        ActiveGPU().device.reset();
    }
    ActiveGPU().window = nullptr;
    ActiveGPU().initialized = false;
    ActiveGPU().init_ok = false;
    ActiveGPU().swapchain_acquire_warned = false;
    ActiveGPU().applied_present_mode = -1;
    ClearUploadCache();
}

void ResetGPUState()
{
    GPUContext& gpu = ActiveGPU();
    gpu.cur_tpage = 0;
    gpu.vram_dirty = {0, 0, 0, 0};
    gpu.vram_dirty_tiles.fill(0ULL);
    gpu.batch_sample_tiles.fill(0ULL);
    ClearUploadCache();
}

void GPUNotifyWindowResized(int width, int height)
{
    ActiveGPU().win_w = width;
    ActiveGPU().win_h = height;
}

void GPUNotifyDisplayChanged()
{
    if (ActiveGPU().init_ok)
    {
        ActiveGPU().applied_present_mode = -1;
        ConfigureVSync();
    }
}

void GPUPrepareForSurfaceChange()
{
    if (!ActiveGPU().device || !ActiveGPU().init_ok)
    {
        return;
    }
    Classic_Draw_FlushBuffer();
    SubmitCmd();
    SDL_WaitForGPUIdle(ActiveGPU().device.get());
}

}

using namespace platform::gfx::detail;

psx::FrameInfo GetFrameInfo()
{
    const GPUContext& gpu = ActiveGPU();
    return psx::FrameInfo{
        .display_x = gpu.disp_x,
        .display_y = gpu.disp_y,
        .display_w = gpu.disp_w,
        .display_h = gpu.disp_h,
        .color_24bit = gpu.display_rgb24,
        .display_on = gpu.disp_on,
        .vsync = 0,
    };
}

bool IsDriverVsyncActive() noexcept
{
    return false;
}

void ResetGPUForSoftReset()
{
    Classic_Draw_Reset();
    ClearUploadCache();
    ActiveGPU().disp_on = false;
    ActiveGPU().display_rgb24 = false;
    ActiveGPU().rgb24_dirty = true;
    ReleaseRgb24Shadow();
    ActiveGPU().draw_offset_x = 0;
    ActiveGPU().draw_offset_y = 0;
    ActiveGPU().area_start_x = 0;
    ActiveGPU().area_start_y = 0;
    ActiveGPU().area_end_x = kVRAMWidth - 1;
    ActiveGPU().area_end_y = kVRAMHeight - 1;
    ActiveGPU().scissor = {0, 0, kVRAMWidth, kVRAMHeight};
    if (ActiveGPU().init_ok && ActiveGPU().vram_1x)
    {
        const SDL_Rect full{0, 0, kVRAMWidth, kVRAMHeight};
        FillTargetRect(ActiveGPU().vram_1x.Get(), kVRAMWidth, kVRAMHeight, full, 0, 0, 0);
        MarkVRAMDirty(full);
    }
}

void CSDL3Video::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void CSDL3Video::Reset()
{
    Classic_Draw_Reset();
}

void CSDL3Video::HardReset()
{
    ResetGPUForSoftReset();
}

void CSDL3Video::DisplayEnable(bool on)
{
    Classic_Draw_DisplayEnable(on ? 1U : 0U);
}

void CSDL3Video::DisplayArea(unsigned int x, unsigned int y)
{
    Classic_Draw_DisplayArea(x, y);
}

void CSDL3Video::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    Classic_Draw_DisplayHorizontalRange(start, end);
}

void CSDL3Video::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    Classic_Draw_DisplayVerticalRange(start, end);
}

void CSDL3Video::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    Classic_Draw_SetDisplayMode(&mode);
}

void CSDL3Video::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    Classic_Draw_SetTexpageMode(&mode);
}

void CSDL3Video::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y)
{
    Classic_Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void CSDL3Video::SetAreaStart(int x, int y)
{
    Classic_Draw_SetAreaStart(x, y);
}

void CSDL3Video::SetAreaEnd(int x, int y)
{
    Classic_Draw_SetAreaEnd(x, y);
}

void CSDL3Video::SetOffset(int x, int y)
{
    Classic_Draw_SetOffset(x, y);
}

void CSDL3Video::SetMask(int set_mask, int check_mask)
{
    Classic_Draw_SetMask(set_mask, check_mask);
}

void CSDL3Video::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Classic_Draw_ClearImage(&raw, r, g, b);
}

void CSDL3Video::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Classic_Draw_LoadImage(&raw, pixels);
}

void CSDL3Video::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Classic_Draw_StoreImage(&raw, pixels);
}

void CSDL3Video::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Classic_Draw_MoveImage(&raw, dst_x, dst_y);
}

int CSDL3Video::PushPrim(const std::uint32_t* packets, int max_len)
{
    return Classic_Draw_PushPrim(packets, max_len);
}

void CSDL3Video::FlushBuffer()
{
    Classic_Draw_FlushBuffer();
}

int CSDL3Video::ExequeSync()
{
    return Classic_Draw_ExequeSync();
}

psx::FrameInfo CSDL3Video::GetFrameInfo() const
{
    return platform::GetFrameInfo();
}

CSDL3Video& DefaultVideo() noexcept
{
    static CSDL3Video s_video;
    return s_video;
}

}
