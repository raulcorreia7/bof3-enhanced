#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/api/events.h"
#include "engine/platform/api/factories.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/ui2d_renderer.h"
#include "engine/platform/video/sdl/vulkan_device.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/ui2d_sdl3.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace platform
{
bool ReadPointerButtonEvent(const HostEvent& event, PointerButtonEvent& out) noexcept
{
    if (event.type != HostEventType::MouseButtonDown && event.type != HostEventType::MouseButtonUp)
    {
        return false;
    }
    out = PointerButtonEvent{
        .is_down = event.type == HostEventType::MouseButtonDown,
        .is_up = event.type == HostEventType::MouseButtonUp,
        .is_left = event.pointer.button == kMouseButtonLeft,
        .is_right = event.pointer.button == kMouseButtonRight,
        .x = event.pointer.x,
        .y = event.pointer.y,
    };
    return true;
}

} // namespace platform

namespace platform::gfx
{
namespace
{
using ShaderHandle = core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;

constexpr std::uint32_t kInitialVtxBytes = 65536U;
constexpr std::uint32_t kInitialIdxBytes = 32768U;
constexpr std::uint32_t kInitialTexTransferBytes = 65536U;
constexpr std::uint32_t kRgbaBytesPerPixel = 4U;

struct UI2dUbo
{
    float scale_x = 0.0F;
    float scale_y = 0.0F;
    float trans_x = 0.0F;
    float trans_y = 0.0F;
};

struct UI2dFragUbo
{
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    float mode = 0.0F;
    float pad = 0.0F;
};

ShaderHandle CreateSpvShader(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                             SDL_GPUShaderStage stage, std::uint32_t samplers,
                             std::uint32_t uniform_buffers)
{
    SDL_GPUShader* s =
        platform::gfx::detail::CreateSpvShaderRaw(dev, code, len, stage, samplers, uniform_buffers);
    return s != nullptr ? ShaderHandle{dev, s} : ShaderHandle{};
}

SDL_GPUColorTargetDescription MakeBlendTarget(SDL_GPUTextureFormat format, UI2dBlendMode blend)
{
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state.enable_blend = true;
    target.blend_state.src_color_blendfactor = blend == UI2dBlendMode::Premultiplied
                                                   ? SDL_GPU_BLENDFACTOR_ONE
                                                   : SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G |
                                          SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
    return target;
}

SDL_GPUGraphicsPipeline* CreateUIPipeline(SDL_GPUDevice* dev, SDL_GPUShader* vs, SDL_GPUShader* fs,
                                          SDL_GPUTextureFormat format,
                                          UI2dBlendMode blend = UI2dBlendMode::Straight)
{
    const SDL_GPUVertexBufferDescription vb_desc{
        .slot = 0,
        .pitch = sizeof(UI2dVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0,
    };
    const std::array<SDL_GPUVertexAttribute, 3> attribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<Uint32>(offsetof(UI2dVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<Uint32>(offsetof(UI2dVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(UI2dVertex, col))},
    }};
    SDL_GPUColorTargetDescription target = MakeBlendTarget(format, blend);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attribs.data();
    info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("ui2d", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
    }
    return pipe;
}

SDL_GPUSampler*
CreateSampler(SDL_GPUDevice* dev, SDL_GPUFilter filter,
              SDL_GPUSamplerAddressMode address_mode = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE)
{
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = filter == SDL_GPU_FILTER_NEAREST ? SDL_GPU_SAMPLERMIPMAPMODE_NEAREST
                                                        : SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    info.address_mode_u = address_mode;
    info.address_mode_v = address_mode;
    info.address_mode_w = address_mode;
    // Keep 2D UI samplers crisp without anisotropic blur across screen-aligned quads.
    info.enable_anisotropy = false;
    info.max_anisotropy = 1.0F;
    SDL_GPUSampler* sampler = SDL_CreateGPUSampler(dev, &info);
    if (sampler == nullptr)
    {
        core::Log::Error("ui2d", "SDL_CreateGPUSampler: {}", SDL_GetError());
    }
    return sampler;
}

std::uint32_t GrowCapacity(std::uint32_t current, std::uint32_t needed, std::uint32_t initial)
{
    std::uint32_t cap = std::max(current, initial);
    while (cap < needed)
    {
        cap *= 2U;
    }
    return cap;
}

bool ComputeScissor(const UI2dDrawCmd& cmd, float scale_x, float scale_y, int max_w, int max_h,
                    SDL_Rect& out)
{
    const auto lower = [&](float edge)
    { return static_cast<int>(cmd.shared_edges ? std::round(edge) : std::floor(edge)); };
    const auto upper = [&](float edge)
    { return static_cast<int>(cmd.shared_edges ? std::round(edge) : std::ceil(edge)); };
    const int x0 = core::math::Clamp(lower(cmd.clip_x0 * scale_x), 0, max_w);
    const int y0 = core::math::Clamp(lower(cmd.clip_y0 * scale_y), 0, max_h);
    const int x1 = core::math::Clamp(upper(cmd.clip_x1 * scale_x), 0, max_w);
    const int y1 = core::math::Clamp(upper(cmd.clip_y1 * scale_y), 0, max_h);
    if (x1 <= x0 || y1 <= y0)
    {
        return false;
    }
    out = SDL_Rect{x0, y0, x1 - x0, y1 - y0};
    return true;
}

bool UsesPixelArtAA(const UI2dDrawCmd& c)
{
    return c.filter == UITexFilter::PixelArtAA && c.tex_w > 0.0F && c.tex_h > 0.0F;
}

struct FragBindState
{
    SDL_GPUTexture* tex = nullptr;
    SDL_GPUSampler* samp = nullptr;
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    bool pixel_aa = false;
    bool has_ubo = false;

    void Apply(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, SDL_GPUTexture* next_tex,
               SDL_GPUSampler* next_samp, const UI2dDrawCmd& draw_cmd) noexcept
    {
        const bool next_aa = UsesPixelArtAA(draw_cmd);
        if (!has_ubo || draw_cmd.tex_w != tex_w || draw_cmd.tex_h != tex_h || next_aa != pixel_aa)
        {
            const UI2dFragUbo fubo{draw_cmd.tex_w, draw_cmd.tex_h, next_aa ? 1.0F : 0.0F, 0.0F};
            SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
            tex_w = draw_cmd.tex_w;
            tex_h = draw_cmd.tex_h;
            pixel_aa = next_aa;
            has_ubo = true;
        }
        if (next_tex != tex || next_samp != samp)
        {
            const SDL_GPUTextureSamplerBinding sbind{next_tex, next_samp};
            SDL_BindGPUFragmentSamplers(pass, 0, &sbind, 1);
            tex = next_tex;
            samp = next_samp;
        }
    }
};

} // namespace

struct UI2dBatcher::Impl
{
    using PipelineHandle = core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline,
                                                     SDL_ReleaseGPUGraphicsPipeline>;
    using SamplerHandle =
        core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
    using TextureHandle =
        core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
    using BufferHandle =
        core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
    using TransferHandle = core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer,
                                                     SDL_ReleaseGPUTransferBuffer>;

    SDL_GPUDevice* device = nullptr;
    SDL_GPUTextureFormat color_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    PipelineHandle pipeline;
    PipelineHandle premul_pipeline;
    SamplerHandle sampler;
    SamplerHandle nearest_sampler;
    SamplerHandle repeat_sampler;
    SamplerHandle nearest_repeat_sampler;
    TextureHandle white_tex;
    bool white_uploaded = false;
    BufferHandle vbuf;
    BufferHandle ibuf;
    TransferHandle transfer;
    TransferHandle tex_transfer;
    std::uint32_t vbuf_cap = 0U;
    std::uint32_t ibuf_cap = 0U;
    std::uint32_t transfer_cap = 0U;
    std::uint32_t tex_transfer_cap = 0U;

    bool EnsureTexTransferBuffer(std::uint32_t bytes)
    {
        if (bytes > tex_transfer_cap || !tex_transfer)
        {
            const std::uint32_t cap =
                GrowCapacity(tex_transfer_cap, bytes, kInitialTexTransferBytes);
            const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, cap, 0};
            tex_transfer.Reset(device, SDL_CreateGPUTransferBuffer(device, &info));
            tex_transfer_cap = tex_transfer ? cap : 0U;
        }
        return static_cast<bool>(tex_transfer);
    }

    bool EnsureGPUBuffer(BufferHandle& buf, std::uint32_t& cap_ref, std::uint32_t bytes,
                         std::uint32_t initial, SDL_GPUBufferUsageFlags usage) const
    {
        if (bytes > cap_ref)
        {
            const std::uint32_t cap = GrowCapacity(cap_ref, bytes, initial);
            const SDL_GPUBufferCreateInfo info{usage, cap, 0};
            buf.Reset(device, SDL_CreateGPUBuffer(device, &info));
            cap_ref = buf ? cap : 0U;
        }
        return static_cast<bool>(buf);
    }

    bool EnsureGeometryBuffers(std::uint32_t vtx_bytes, std::uint32_t idx_bytes)
    {
        const bool ok_v = EnsureGPUBuffer(vbuf, vbuf_cap, vtx_bytes, kInitialVtxBytes,
                                          SDL_GPU_BUFFERUSAGE_VERTEX);
        const bool ok_i =
            EnsureGPUBuffer(ibuf, ibuf_cap, idx_bytes, kInitialIdxBytes, SDL_GPU_BUFFERUSAGE_INDEX);
        const std::uint32_t total = vtx_bytes + idx_bytes;
        if (total > transfer_cap)
        {
            const std::uint32_t cap =
                GrowCapacity(transfer_cap, total, kInitialVtxBytes + kInitialIdxBytes);
            const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, cap, 0};
            transfer.Reset(device, SDL_CreateGPUTransferBuffer(device, &info));
            transfer_cap = transfer ? cap : 0U;
        }
        return ok_v && ok_i && transfer;
    }

    void UploadWhiteTextureIfNeeded(UI2dBatcher& owner, SDL_GPUCommandBuffer* cmd)
    {
        if (white_uploaded || !white_tex)
        {
            return;
        }
        constexpr std::uint8_t kMaxByte = 255U;
        static constexpr std::array<std::uint8_t, kRgbaBytesPerPixel> kWhitePx = {
            kMaxByte, kMaxByte, kMaxByte, kMaxByte};
        owner.UploadTextureRgba8(CommandBufferHandle{cmd}, GpuTextureHandle{white_tex.Get()}, 1, 1,
                                 kWhitePx);
        white_uploaded = true;
    }

    SDL_GPUGraphicsPipeline* EnsurePremulPipeline()
    {
        if (premul_pipeline)
        {
            return premul_pipeline.Get();
        }
        if (device == nullptr || color_format == SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            return nullptr;
        }
        const ShaderHandle vs = CreateSpvShader(device, kUI2dVertSpv, kUI2dVertSpvLen,
                                                SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
        const ShaderHandle fs = CreateSpvShader(device, kUI2dFragSpv, kUI2dFragSpvLen,
                                                SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
        if (!vs || !fs)
        {
            return nullptr;
        }
        premul_pipeline.Reset(device, CreateUIPipeline(device, vs.Get(), fs.Get(), color_format,
                                                       UI2dBlendMode::Premultiplied));
        return premul_pipeline.Get();
    }
};

UI2dBatcher::UI2dBatcher() : m_impl(std::make_unique<Impl>()) {}

UI2dBatcher::~UI2dBatcher()
{
    Shutdown();
}

bool UI2dBatcher::Init(GpuDeviceHandle device_handle, TextureFormat color_format)
{
    Shutdown();
    if (!device_handle || device_handle.kind != GpuDeviceHandle::Kind::Gpu)
    {
        return false;
    }
    auto* device = static_cast<SDL_GPUDevice*>(device_handle.value);
    m_impl->device = device;
    const ShaderHandle vs =
        CreateSpvShader(device, kUI2dVertSpv, kUI2dVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const ShaderHandle fs =
        CreateSpvShader(device, kUI2dFragSpv, kUI2dFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if (!vs || !fs)
    {
        Shutdown();
        return false;
    }
    // Offscreen captures use an RGBA8 target when there is no window swapchain.
    const auto fmt = color_format == kTextureFormatInvalid
                         ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
                         : static_cast<SDL_GPUTextureFormat>(color_format);
    m_impl->pipeline.Reset(device, CreateUIPipeline(device, vs.Get(), fs.Get(), fmt));
    m_impl->color_format = m_impl->pipeline ? fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    m_impl->sampler.Reset(device, CreateSampler(device, SDL_GPU_FILTER_LINEAR));
    m_impl->nearest_sampler.Reset(device, CreateSampler(device, SDL_GPU_FILTER_NEAREST));
    m_impl->repeat_sampler.Reset(
        device, CreateSampler(device, SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_REPEAT));
    m_impl->nearest_repeat_sampler.Reset(
        device, CreateSampler(device, SDL_GPU_FILTER_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_REPEAT));
    m_impl->white_tex.Reset(device, static_cast<SDL_GPUTexture*>(CreateRgba8Texture(1, 1).value));
    m_impl->white_uploaded = false;
    if (!m_impl->pipeline || !m_impl->sampler || !m_impl->nearest_sampler ||
        !m_impl->repeat_sampler || !m_impl->nearest_repeat_sampler || !m_impl->white_tex)
    {
        Shutdown();
        return false;
    }
    return true;
}

bool UI2dBatcher::EnsureSwapchainFormat(TextureFormat color_format)
{
    if (!m_impl || m_impl->device == nullptr)
    {
        return false;
    }
    const auto fmt = static_cast<SDL_GPUTextureFormat>(color_format);
    if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return false;
    }
    if (m_impl->pipeline && fmt == m_impl->color_format)
    {
        return true;
    }
    const ShaderHandle vs = CreateSpvShader(m_impl->device, kUI2dVertSpv, kUI2dVertSpvLen,
                                            SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const ShaderHandle fs = CreateSpvShader(m_impl->device, kUI2dFragSpv, kUI2dFragSpvLen,
                                            SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if (!vs || !fs)
    {
        return false;
    }
    Impl::PipelineHandle next;
    next.Reset(m_impl->device, CreateUIPipeline(m_impl->device, vs.Get(), fs.Get(), fmt));
    if (!next)
    {
        return false;
    }
    m_impl->pipeline = std::move(next);
    m_impl->premul_pipeline.Reset();
    m_impl->color_format = fmt;
    return true;
}

void UI2dBatcher::Shutdown()
{
    if (m_impl)
    {
        *m_impl = Impl{};
    }
}

GpuTextureHandle UI2dBatcher::CreateRgba8Texture(int width, int height)
{
    if (m_impl->device == nullptr || width <= 0 || height <= 0)
    {
        return {};
    }
    return GpuTextureHandle{platform::gfx::detail::CreateTexture2D(
        m_impl->device, static_cast<unsigned>(width), static_cast<unsigned>(height),
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER)};
}

void UI2dBatcher::ReleaseTexture(GpuTextureHandle tex_handle)
{
    auto* tex = static_cast<SDL_GPUTexture*>(tex_handle.value);
    if (m_impl->device != nullptr && tex != nullptr)
    {
        SDL_ReleaseGPUTexture(m_impl->device, tex);
    }
}

namespace
{

void CopyTextureSubRect(std::uint8_t* dst, std::span<const std::uint8_t> rgba, int x, int y, int w,
                        int h, int full_w, std::size_t row_bytes, std::size_t stride_bytes)
{
    if (x == 0 && y == 0 && w == full_w)
    {
        std::memcpy(dst, rgba.data(), row_bytes * static_cast<std::size_t>(h));
        return;
    }
    const std::size_t x_off = static_cast<std::size_t>(x) * kRgbaBytesPerPixel;
    for (int row = 0; row < h; ++row)
    {
        const std::size_t src_off = (static_cast<std::size_t>(y + row) * stride_bytes) + x_off;
        std::memcpy(dst + (static_cast<std::size_t>(row) * row_bytes), rgba.data() + src_off,
                    row_bytes);
    }
}

struct ResolvedUploadRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    std::size_t row_bytes = 0U;
    std::size_t stride_bytes = 0U;
    std::size_t byte_count = 0U;
};

bool ResolveUploadRect(int width, int height, std::span<const std::uint8_t> rgba,
                       UI2dSubRect region, ResolvedUploadRect& out) noexcept
{
    const bool sub = region.width > 0 && region.height > 0;
    out.x = sub ? region.x : 0;
    out.y = sub ? region.y : 0;
    out.w = sub ? region.width : width;
    out.h = sub ? region.height : height;
    out.row_bytes = static_cast<std::size_t>(out.w) * kRgbaBytesPerPixel;
    out.stride_bytes = static_cast<std::size_t>(width) * kRgbaBytesPerPixel;
    const auto min_src = (static_cast<std::size_t>(out.y + out.h - 1) * out.stride_bytes) +
                         (static_cast<std::size_t>(out.x) * kRgbaBytesPerPixel) + out.row_bytes;
    out.byte_count = out.row_bytes * static_cast<std::size_t>(out.h);
    return out.x >= 0 && out.y >= 0 && out.x + out.w <= width && out.y + out.h <= height &&
           rgba.size() >= min_src &&
           out.byte_count <= static_cast<std::size_t>(std::numeric_limits<Uint32>::max());
}

// The compatibility renderer uses the same atlas, indexed geometry and clip list as SDL_GPU.
class Renderer2d final : public IUi2dRenderer
{
public:
    bool Init(GpuDeviceHandle device, TextureFormat) override
    {
        m_renderer = device.kind == GpuDeviceHandle::Kind::Renderer2D
                         ? static_cast<SDL_Renderer*>(device.value)
                         : nullptr;
        return m_renderer != nullptr;
    }

    bool EnsureSwapchainFormat(TextureFormat) override { return true; }

    void Shutdown() override
    {
        m_renderer = nullptr;
        m_vertices = {};
        m_indices = {};
    }

    GpuTextureHandle CreateRgba8Texture(int width, int height) override
    {
        return {SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                  width, height)};
    }

    void ReleaseTexture(GpuTextureHandle texture) override
    {
        if (texture)
        {
            SDL_DestroyTexture(static_cast<SDL_Texture*>(texture.value));
        }
    }

    void UploadTextureRgba8(CommandBufferHandle, GpuTextureHandle texture, int width, int height,
                            std::span<const std::uint8_t> rgba, UI2dSubRect region) override
    {
        ResolvedUploadRect rect{};
        if (!texture || !ResolveUploadRect(width, height, rgba, region, rect))
        {
            return;
        }
        const SDL_Rect dst{rect.x, rect.y, rect.w, rect.h};
        const auto offset = static_cast<std::size_t>(rect.y) * rect.stride_bytes +
                            static_cast<std::size_t>(rect.x) * kRgbaBytesPerPixel;
        if (!SDL_UpdateTexture(static_cast<SDL_Texture*>(texture.value), &dst, rgba.data() + offset,
                               static_cast<int>(rect.stride_bytes)))
        {
            core::Log::Error("ui2d", "SDL_UpdateTexture: {}", SDL_GetError());
        }
    }

    void Prepare(CommandBufferHandle, std::span<const UI2dVertex> vertices,
                 std::span<const std::uint32_t> indices) override
    {
        m_vertices = vertices;
        m_indices = indices;
    }

    void Render(CommandBufferHandle, RenderPassHandle, float display_w, float display_h, float fb_w,
                float fb_h, std::span<const UI2dDrawCmd> commands) override
    {
        if (commands.empty() || !m_renderer || display_w <= 0.0F || display_h <= 0.0F)
        {
            return;
        }
        const float sx = fb_w / display_w;
        const float sy = fb_h / display_h;
        m_draw.clear();
        m_draw.reserve(m_vertices.size());
        for (const auto& v : m_vertices)
        {
            constexpr auto channel = [](std::uint32_t c)
            { return static_cast<float>(c & 0xFFU) / 255.0F; };
            m_draw.push_back({{v.x * sx, v.y * sy},
                              {channel(v.col), channel(v.col >> 8U), channel(v.col >> 16U),
                               channel(v.col >> 24U)},
                              {v.u, v.v}});
        }
        for (const auto& cmd : commands)
        {
            SDL_Rect clip{};
            if (cmd.elem_count > 0U && cmd.vtx_offset < m_draw.size() &&
                ComputeScissor(cmd, sx, sy, static_cast<int>(fb_w), static_cast<int>(fb_h), clip))
            {
                Draw(cmd, clip);
            }
        }
        SDL_SetRenderClipRect(m_renderer, nullptr);
        SDL_SetRenderTextureAddressMode(m_renderer, SDL_TEXTURE_ADDRESS_AUTO,
                                        SDL_TEXTURE_ADDRESS_AUTO);
    }

private:
    void Draw(const UI2dDrawCmd& cmd, const SDL_Rect& clip)
    {
        SDL_SetRenderClipRect(m_renderer, &clip);
        auto* texture = static_cast<SDL_Texture*>(cmd.texture.value);
        const auto blend = cmd.blend == UI2dBlendMode::Premultiplied
                               ? SDL_BLENDMODE_BLEND_PREMULTIPLIED
                               : SDL_BLENDMODE_BLEND;
        if (texture)
        {
            const auto address = cmd.repeat ? SDL_TEXTURE_ADDRESS_WRAP : SDL_TEXTURE_ADDRESS_CLAMP;
            SDL_SetRenderTextureAddressMode(m_renderer, address, address);
            SDL_SetTextureBlendMode(texture, blend);
            SDL_SetTextureScaleMode(texture, cmd.filter == UITexFilter::Linear
                                                 ? SDL_SCALEMODE_LINEAR
                                                 : SDL_SCALEMODE_NEAREST);
        }
        else
        {
            SDL_SetRenderDrawBlendMode(m_renderer, blend);
        }
        const auto* v = m_draw.data() + cmd.vtx_offset;
        constexpr int stride = sizeof(SDL_Vertex);
        if (!SDL_RenderGeometryRaw(m_renderer, texture, &v->position.x, stride, &v->color, stride,
                                   &v->tex_coord.x, stride,
                                   static_cast<int>(m_draw.size() - cmd.vtx_offset),
                                   m_indices.data() + cmd.idx_offset,
                                   static_cast<int>(cmd.elem_count), sizeof(std::uint32_t)))
        {
            core::Log::Error("ui2d", "SDL_RenderGeometryRaw: {}", SDL_GetError());
        }
    }

    SDL_Renderer* m_renderer = nullptr;
    std::span<const UI2dVertex> m_vertices;
    std::span<const std::uint32_t> m_indices;
    std::vector<SDL_Vertex> m_draw;
};

} // namespace

void UI2dBatcher::UploadTextureRgba8(CommandBufferHandle cmd_handle, GpuTextureHandle tex_handle,
                                     int width, int height, std::span<const std::uint8_t> rgba,
                                     UI2dSubRect region)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value);
    auto* tex = static_cast<SDL_GPUTexture*>(tex_handle.value);
    if (m_impl->device == nullptr || cmd == nullptr || tex == nullptr || width <= 0 || height <= 0)
    {
        return;
    }
    ResolvedUploadRect rect{};
    if (!ResolveUploadRect(width, height, rgba, region, rect) ||
        !m_impl->EnsureTexTransferBuffer(static_cast<std::uint32_t>(rect.byte_count)))
    {
        return;
    }
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(m_impl->device, m_impl->tex_transfer.Get(), true));
    if (mapped == nullptr)
    {
        return;
    }
    CopyTextureSubRect(mapped, rgba, rect.x, rect.y, rect.w, rect.h, width, rect.row_bytes,
                       rect.stride_bytes);
    SDL_UnmapGPUTransferBuffer(m_impl->device, m_impl->tex_transfer.Get());
    if (SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd))
    {
        const SDL_GPUTextureTransferInfo src{m_impl->tex_transfer.Get(), 0,
                                             static_cast<Uint32>(rect.w),
                                             static_cast<Uint32>(rect.h)};
        const SDL_GPUTextureRegion dst{tex,
                                       0,
                                       0,
                                       static_cast<Uint32>(rect.x),
                                       static_cast<Uint32>(rect.y),
                                       0,
                                       static_cast<Uint32>(rect.w),
                                       static_cast<Uint32>(rect.h),
                                       1};
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
}

void UI2dBatcher::Prepare(CommandBufferHandle cmd_handle, std::span<const UI2dVertex> vertices,
                          std::span<const std::uint32_t> indices)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value);
    if (m_impl->device == nullptr || cmd == nullptr)
    {
        return;
    }
    m_impl->UploadWhiteTextureIfNeeded(*this, cmd);
    if (vertices.empty() || indices.empty())
    {
        return;
    }
    const auto vtx_bytes = static_cast<std::uint32_t>(vertices.size() * sizeof(UI2dVertex));
    const auto idx_bytes = static_cast<std::uint32_t>(indices.size() * sizeof(std::uint32_t));
    if (!m_impl->EnsureGeometryBuffers(vtx_bytes, idx_bytes))
    {
        return;
    }
    if (auto* mapped = static_cast<std::uint8_t*>(
            SDL_MapGPUTransferBuffer(m_impl->device, m_impl->transfer.Get(), true)))
    {
        std::memcpy(mapped, vertices.data(), vtx_bytes);
        std::memcpy(mapped + vtx_bytes, indices.data(), idx_bytes);
        SDL_UnmapGPUTransferBuffer(m_impl->device, m_impl->transfer.Get());
        if (SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd))
        {
            const SDL_GPUTransferBufferLocation vsrc{m_impl->transfer.Get(), 0};
            const SDL_GPUBufferRegion vdst{m_impl->vbuf.Get(), 0, vtx_bytes};
            SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, true);
            const SDL_GPUTransferBufferLocation isrc{m_impl->transfer.Get(), vtx_bytes};
            const SDL_GPUBufferRegion idst{m_impl->ibuf.Get(), 0, idx_bytes};
            SDL_UploadToGPUBuffer(copy, &isrc, &idst, true);
            SDL_EndGPUCopyPass(copy);
        }
    }
}

void UI2dBatcher::Render(CommandBufferHandle cmd_handle, RenderPassHandle pass_handle,
                         float display_w, float display_h, float fb_w, float fb_h,
                         std::span<const UI2dDrawCmd> cmds)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value);
    auto* pass = static_cast<SDL_GPURenderPass*>(pass_handle.value);
    if (!m_impl->pipeline || !m_impl->vbuf || !m_impl->ibuf || cmds.empty() || display_w <= 0.0F ||
        display_h <= 0.0F || fb_w <= 0.0F || fb_h <= 0.0F)
    {
        return;
    }
    SDL_GPUGraphicsPipeline* bound_pipe = m_impl->pipeline.Get();
    SDL_BindGPUGraphicsPipeline(pass, bound_pipe);
    const SDL_GPUViewport vp{0.0F, 0.0F, fb_w, fb_h, 0.0F, 1.0F};
    SDL_SetGPUViewport(pass, &vp);
    constexpr float kTwo = 2.0F;
    const UI2dUbo ubo{kTwo / display_w, -kTwo / display_h, -1.0F, 1.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vbind{m_impl->vbuf.Get(), 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vbind, 1);
    const SDL_GPUBufferBinding ibind{m_impl->ibuf.Get(), 0};
    SDL_BindGPUIndexBuffer(pass, &ibind, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    const float sx = fb_w / display_w;
    const float sy = fb_h / display_h;
    const int max_w = static_cast<int>(fb_w);
    const int max_h = static_cast<int>(fb_h);
    FragBindState frag_state{};
    bool has_scissor = false;
    SDL_Rect last_scissor{};
    for (const UI2dDrawCmd& c : cmds)
    {
        SDL_Rect scissor{};
        if (c.elem_count == 0U || !ComputeScissor(c, sx, sy, max_w, max_h, scissor))
        {
            continue;
        }
        SDL_GPUGraphicsPipeline* want_pipe = c.blend == UI2dBlendMode::Premultiplied
                                                 ? m_impl->EnsurePremulPipeline()
                                                 : m_impl->pipeline.Get();
        if (want_pipe == nullptr)
        {
            want_pipe = m_impl->pipeline.Get();
        }
        if (want_pipe != bound_pipe)
        {
            SDL_BindGPUGraphicsPipeline(pass, want_pipe);
            bound_pipe = want_pipe;
        }
        if (!has_scissor || scissor.x != last_scissor.x || scissor.y != last_scissor.y ||
            scissor.w != last_scissor.w || scissor.h != last_scissor.h)
        {
            SDL_SetGPUScissor(pass, &scissor);
            last_scissor = scissor;
            has_scissor = true;
        }
        SDL_GPUTexture* tex =
            c.texture ? static_cast<SDL_GPUTexture*>(c.texture.value) : m_impl->white_tex.Get();
        SDL_GPUSampler* samp =
            c.repeat ? (c.filter == UITexFilter::Nearest ? m_impl->nearest_repeat_sampler.Get()
                                                         : m_impl->repeat_sampler.Get())
                     : (c.filter == UITexFilter::Nearest ? m_impl->nearest_sampler.Get()
                                                         : m_impl->sampler.Get());
        frag_state.Apply(cmd, pass, tex, samp, c);
        SDL_DrawGPUIndexedPrimitives(pass, c.elem_count, 1, c.idx_offset,
                                     static_cast<Sint32>(c.vtx_offset), 0);
    }
}

} // namespace platform::gfx

namespace platform
{
std::unique_ptr<gfx::IUi2dRenderer> CreateUi2dRenderer()
{
    return std::make_unique<gfx::UI2dBatcher>();
}

std::unique_ptr<gfx::IUi2dRenderer> OpenUi2dRenderer(GpuDeviceHandle device,
                                                     TextureFormat color_format)
{
    auto renderer = device.kind == GpuDeviceHandle::Kind::Renderer2D
                        ? std::make_unique<gfx::Renderer2d>()
                        : CreateUi2dRenderer();
    if (!renderer->Init(device, color_format))
    {
        return {};
    }
    return renderer;
}
} // namespace platform
