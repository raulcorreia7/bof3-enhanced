#include "engine/platform/video/touch_overlay.h"

#include "engine/core/log/log.h"
#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/input/touch_pad.h"
#include "engine/platform/video/quad_geometry.h"
#include "engine/platform/video/sdl/vulkan_device.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "internal.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

namespace platform::gfx
{
namespace
{
using input::kTouchControlCount;
using input::TouchControl;
using input::TouchPadController;
using input::TouchStickMode;
using platform::gfx::detail::GPUBufferHandle;
using platform::gfx::detail::GPUPipelineHandle;
using platform::gfx::detail::GPUSamplerHandle;
using platform::gfx::detail::GPUShaderHandle;
using platform::gfx::detail::GPUTextureHandle;
using platform::gfx::detail::GPUTransferBufferHandle;
using psx::PadToken;

struct Vertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::uint32_t col = 0U;
};

struct VertexUbo
{
    float scale_x = 0.0F;
    float scale_y = 0.0F;
    float translate_x = 0.0F;
    float translate_y = 0.0F;
};

struct FragmentUbo
{
    float texture_w = 0.0F;
    float texture_h = 0.0F;
    float pixel_art = 0.0F;
    float pad = 0.0F;
};

constexpr std::size_t kTriangleCorners = 3U;
using TrianglePoints = std::array<core::math::Vec2, kTriangleCorners>;
constexpr float kCrossStrokeScale = 2.0F;

constexpr std::uint32_t kWhitePixel = 0xFFFFFFFFU;
constexpr std::uint32_t kMinBufferBytes = 16384U;
constexpr float kClipUnits = 2.0F;

constexpr std::uint32_t Rgba(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a)
{
    constexpr unsigned kGreenShift = 8U;
    constexpr unsigned kBlueShift = 16U;
    constexpr unsigned kAlphaShift = 24U;
    return r | (g << kGreenShift) | (b << kBlueShift) | (a << kAlphaShift);
}

constexpr std::uint32_t kPlate = Rgba(14U, 24U, 36U, 150U);
constexpr std::uint32_t kEdge = Rgba(212U, 187U, 134U, 210U);
constexpr std::uint32_t kGlyph = Rgba(242U, 234U, 216U, 235U);
constexpr std::uint32_t kPressedPlate = Rgba(212U, 187U, 134U, 225U);
constexpr std::uint32_t kPressedGlyph = Rgba(14U, 24U, 36U, 255U);
constexpr std::uint32_t kHiddenPlate = Rgba(14U, 24U, 36U, 70U);
constexpr std::uint32_t kHiddenGlyph = Rgba(242U, 234U, 216U, 120U);

constexpr float kMinVisibleAlpha = 0.01F;
constexpr std::uint32_t kAlphaChannelMask = 0xFFU;
constexpr std::uint32_t kRgbChannelMask = 0x00FFFFFFU;
constexpr unsigned kAlphaByteShift = 24U;
constexpr float kMenuBarGapShare = 0.22F;
constexpr float kFastHoldShiftShare = 0.55F;
constexpr float kFastHoldHalfWidthShare = 0.5F;

[[nodiscard]] std::uint32_t ScaleColorAlpha(std::uint32_t color, float opacity) noexcept
{
    const float clamped = core::math::Clamp(opacity, 0.0F, 1.0F);
    const auto base_alpha = static_cast<float>((color >> kAlphaByteShift) & kAlphaChannelMask);
    const auto scaled = static_cast<std::uint32_t>(std::lround(base_alpha * clamped));
    return (color & kRgbChannelMask) | (scaled << kAlphaByteShift);
}

constexpr int kCircleSegments = 32;
constexpr float kEdgeShare = 0.06F;
constexpr float kStrokeShare = 0.08F;
constexpr float kGlyphShare = 0.26F;
constexpr float kArmShare = 1.0F / 3.0F;
constexpr float kArrowShare = 0.18F;
constexpr float kDotShare = 0.07F;
constexpr float kDotSpacingShare = 0.22F;
constexpr float kStartShare = 0.18F;
constexpr float kSelectWidthShare = 0.16F;
constexpr float kSelectHeightShare = 0.22F;
constexpr float kSelectOffsetShare = 0.07F;
constexpr float kToggleShare = 0.16F;
constexpr float kHalf = 0.5F;
constexpr float kTriangleBaseShare = 0.87F;

core::math::Vec2 OnCircle(core::math::Vec2 centre, float radius, int segment)
{
    const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(segment) /
                        static_cast<float>(kCircleSegments);
    return centre + (core::math::Vec2{std::cos(angle), std::sin(angle)} * radius);
}

bool TokenHeld(const TouchPadController& pad, PadToken token) noexcept
{
    return pad.State().buttons[static_cast<std::size_t>(token)];
}

GPUShaderHandle CreateShader(SDL_GPUDevice* device, std::span<const std::uint8_t> code,
                             SDL_GPUShaderStage stage, std::uint32_t samplers)
{
    return {device, platform::gfx::detail::CreateSpvShaderRaw(device, code.data(), code.size(),
                                                              stage, samplers, 1U)};
}

SDL_GPUGraphicsPipeline* CreatePipeline(SDL_GPUDevice* device, SDL_GPUTextureFormat format)
{
    const GPUShaderHandle vs =
        CreateShader(device, {kUI2dVertSpv, kUI2dVertSpvLen}, SDL_GPU_SHADERSTAGE_VERTEX, 0U);
    const GPUShaderHandle fs =
        CreateShader(device, {kUI2dFragSpv, kUI2dFragSpvLen}, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U);
    if (!vs || !fs)
    {
        return nullptr;
    }
    const SDL_GPUVertexBufferDescription buffer{
        .slot = 0U,
        .pitch = sizeof(Vertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0U,
    };
    const std::array<SDL_GPUVertexAttribute, 3> attributes = {{
        {0U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, x)},
        {1U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, u)},
        {2U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(Vertex, col)},
    }};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state.enable_blend = true;
    target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs.Get();
    info.fragment_shader = fs.Get();
    info.vertex_input_state.vertex_buffer_descriptions = &buffer;
    info.vertex_input_state.num_vertex_buffers = 1U;
    info.vertex_input_state.vertex_attributes = attributes.data();
    info.vertex_input_state.num_vertex_attributes = static_cast<std::uint32_t>(attributes.size());
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1U;
    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
    if (pipeline == nullptr)
    {
        core::Log::Error("touch", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
    }
    return pipeline;
}

class TouchOverlay final : public IOverlayHooks
{
public:
    explicit TouchOverlay(const TouchPadController& pad) noexcept : m_pad(pad) {}

    void OnInit(WindowHandle window, GpuDeviceHandle device) override;
    void OnPrepare(CommandBufferHandle cmd) override;
    void OnRender(CommandBufferHandle cmd, RenderPassHandle pass) override;

    void OnFrame() override {}

    void OnDestroy() override;

private:
    void EnsureSwapchainPipeline();
    [[nodiscard]] bool EnsureBuffers(std::uint32_t vertex_bytes, std::uint32_t index_bytes);
    void Build();
    void BuildControl(TouchControl control);
    void Fill(const core::math::Rect& r, std::uint32_t color);
    void Triangle(const TrianglePoints& points, std::uint32_t color);
    void Line(core::math::Vec2 from, core::math::Vec2 to, float width, std::uint32_t color);
    void Disc(core::math::Vec2 centre, float radius, std::uint32_t color);
    void Ring(core::math::Vec2 centre, float radius, float width, std::uint32_t color);
    void Pill(const core::math::Rect& r, std::uint32_t color);
    void Frame(const core::math::Rect& r, float width, std::uint32_t color);
    void Face(TouchControl control, const core::math::Rect& r);
    void DPad(const core::math::Rect& r);
    void Shoulder(TouchControl control, const core::math::Rect& r);
    void System(TouchControl control, const core::math::Rect& r);
    void Toggle(const core::math::Rect& r);
    void Menu(const core::math::Rect& r);
    void Wheel(const core::math::Rect& r);
    void FastHold(const core::math::Rect& r);

    const TouchPadController& m_pad;
    float m_opacity = 1.0F;
    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    GPUPipelineHandle m_pipeline;
    SDL_GPUTextureFormat m_pipeline_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    GPUSamplerHandle m_sampler;
    GPUTextureHandle m_white;
    GPUBufferHandle m_vertex_buffer;
    GPUBufferHandle m_index_buffer;
    GPUTransferBufferHandle m_transfer;
    std::uint32_t m_vertex_capacity = 0U;
    std::uint32_t m_index_capacity = 0U;
    bool m_white_uploaded = false;
    std::vector<Vertex> m_vertices;
    std::vector<std::uint32_t> m_indices;
};

void TouchOverlay::EnsureSwapchainPipeline()
{
    if (m_device == nullptr || m_window == nullptr)
    {
        return;
    }
    const SDL_GPUTextureFormat fmt = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
    if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID || (m_pipeline && fmt == m_pipeline_format))
    {
        return;
    }
    m_pipeline.Reset(m_device, CreatePipeline(m_device, fmt));
    m_pipeline_format = m_pipeline ? fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
}

void TouchOverlay::OnInit(WindowHandle window, GpuDeviceHandle device)
{
    OnDestroy();
    m_window = static_cast<SDL_Window*>(window.value);
    m_device = static_cast<SDL_GPUDevice*>(device.value);
    EnsureSwapchainPipeline();
    const SDL_GPUSamplerCreateInfo sampler{};
    m_sampler.Reset(m_device, SDL_CreateGPUSampler(m_device, &sampler));
    m_white.Reset(m_device, platform::gfx::detail::CreateTexture2D(
                                m_device, 1U, 1U, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                SDL_GPU_TEXTUREUSAGE_SAMPLER));
}

bool TouchOverlay::EnsureBuffers(std::uint32_t vertex_bytes, std::uint32_t index_bytes)
{
    const auto ensure = [this](GPUBufferHandle& buffer, std::uint32_t& capacity,
                               std::uint32_t bytes, SDL_GPUBufferUsageFlags usage)
    {
        if (bytes > capacity)
        {
            capacity = std::bit_ceil(core::math::Max(bytes, kMinBufferBytes));
            const SDL_GPUBufferCreateInfo info{.usage = usage, .size = capacity, .props = 0U};
            buffer.Reset(m_device, SDL_CreateGPUBuffer(m_device, &info));
            m_transfer = {};
        }
        return static_cast<bool>(buffer);
    };
    const bool buffers =
        ensure(m_vertex_buffer, m_vertex_capacity, vertex_bytes, SDL_GPU_BUFFERUSAGE_VERTEX) &&
        ensure(m_index_buffer, m_index_capacity, index_bytes, SDL_GPU_BUFFERUSAGE_INDEX);
    if (buffers && !m_transfer)
    {
        const SDL_GPUTransferBufferCreateInfo info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
            .size = static_cast<std::uint32_t>(sizeof(kWhitePixel)) + m_vertex_capacity +
                    m_index_capacity,
            .props = 0U,
        };
        m_transfer.Reset(m_device, SDL_CreateGPUTransferBuffer(m_device, &info));
    }
    return buffers && m_transfer;
}

void TouchOverlay::OnPrepare(CommandBufferHandle cmd_handle)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value);
    EnsureSwapchainPipeline();
    Build();
    const auto vertex_bytes = static_cast<std::uint32_t>(std::span(m_vertices).size_bytes());
    const auto index_bytes = static_cast<std::uint32_t>(std::span(m_indices).size_bytes());
    if (!m_pipeline || !m_sampler || !m_white || m_indices.empty() ||
        !EnsureBuffers(vertex_bytes, index_bytes))
    {
        m_indices.clear();
        return;
    }
    auto* mapped =
        static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, m_transfer.Get(), true));
    if (mapped == nullptr)
    {
        m_indices.clear();
        return;
    }
    constexpr std::uint32_t kVertexOffset = sizeof(kWhitePixel);
    const std::uint32_t index_offset = kVertexOffset + vertex_bytes;
    std::memcpy(mapped, &kWhitePixel, sizeof(kWhitePixel));
    std::memcpy(mapped + kVertexOffset, m_vertices.data(), vertex_bytes);
    std::memcpy(mapped + index_offset, m_indices.data(), index_bytes);
    SDL_UnmapGPUTransferBuffer(m_device, m_transfer.Get());
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (copy == nullptr)
    {
        m_indices.clear();
        return;
    }
    if (!m_white_uploaded)
    {
        const SDL_GPUTextureTransferInfo source{m_transfer.Get(), 0U, 1U, 1U};
        const SDL_GPUTextureRegion region{m_white.Get(), 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U};
        SDL_UploadToGPUTexture(copy, &source, &region, false);
        m_white_uploaded = true;
    }
    const SDL_GPUTransferBufferLocation vertex_source{m_transfer.Get(), kVertexOffset};
    const SDL_GPUBufferRegion vertex_region{m_vertex_buffer.Get(), 0U, vertex_bytes};
    SDL_UploadToGPUBuffer(copy, &vertex_source, &vertex_region, true);
    const SDL_GPUTransferBufferLocation index_source{m_transfer.Get(), index_offset};
    const SDL_GPUBufferRegion index_region{m_index_buffer.Get(), 0U, index_bytes};
    SDL_UploadToGPUBuffer(copy, &index_source, &index_region, true);
    SDL_EndGPUCopyPass(copy);
}

void TouchOverlay::OnRender(CommandBufferHandle cmd_handle, RenderPassHandle pass_handle)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value);
    auto* pass = static_cast<SDL_GPURenderPass*>(pass_handle.value);
    int width = 0;
    int height = 0;
    int pixel_width = 0;
    int pixel_height = 0;
    if (m_indices.empty() || m_window == nullptr || !m_pipeline ||
        !SDL_GetWindowSize(m_window, &width, &height) ||
        !SDL_GetWindowSizeInPixels(m_window, &pixel_width, &pixel_height) || width <= 0 ||
        height <= 0)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, m_pipeline.Get());
    const SDL_GPUViewport viewport{
        0.0F, 0.0F, static_cast<float>(pixel_width), static_cast<float>(pixel_height), 0.0F, 1.0F};
    SDL_SetGPUViewport(pass, &viewport);
    const SDL_Rect scissor{0, 0, pixel_width, pixel_height};
    SDL_SetGPUScissor(pass, &scissor);
    const VertexUbo vertex_ubo{kClipUnits / static_cast<float>(width),
                               -kClipUnits / static_cast<float>(height), -1.0F, 1.0F};
    SDL_PushGPUVertexUniformData(cmd, 0U, &vertex_ubo, sizeof(vertex_ubo));
    const FragmentUbo fragment_ubo{};
    SDL_PushGPUFragmentUniformData(cmd, 0U, &fragment_ubo, sizeof(fragment_ubo));
    const SDL_GPUBufferBinding vertices{m_vertex_buffer.Get(), 0U};
    SDL_BindGPUVertexBuffers(pass, 0U, &vertices, 1U);
    const SDL_GPUBufferBinding indices{m_index_buffer.Get(), 0U};
    SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    const SDL_GPUTextureSamplerBinding white{m_white.Get(), m_sampler.Get()};
    SDL_BindGPUFragmentSamplers(pass, 0U, &white, 1U);
    SDL_DrawGPUIndexedPrimitives(pass, static_cast<std::uint32_t>(m_indices.size()), 1U, 0U, 0, 0U);
}

void TouchOverlay::OnDestroy()
{
    m_pipeline = {};
    m_pipeline_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    m_sampler = {};
    m_white = {};
    m_vertex_buffer = {};
    m_index_buffer = {};
    m_transfer = {};
    m_vertex_capacity = 0U;
    m_index_capacity = 0U;
    m_white_uploaded = false;
}

void TouchOverlay::Build()
{
    m_vertices.clear();
    m_indices.clear();
    m_opacity = core::math::Clamp(m_pad.EffectiveOpacity(), 0.0F, 1.0F);
    if (m_opacity <= kMinVisibleAlpha)
    {
        return;
    }
    for (std::size_t i = 0U; i < kTouchControlCount; ++i)
    {
        const auto control = static_cast<TouchControl>(i);
        if (m_pad.Visible(control))
        {
            BuildControl(control);
        }
    }
}

void TouchOverlay::BuildControl(TouchControl control)
{
    const core::math::Rect& r = m_pad.Layout().Rect(control);
    switch (control)
    {
    case TouchControl::Triangle:
    case TouchControl::Square:
    case TouchControl::Circle:
    case TouchControl::Cross:
        Face(control, r);
        break;
    case TouchControl::DPad:
        DPad(r);
        break;
    case TouchControl::L1:
    case TouchControl::L2:
    case TouchControl::R1:
    case TouchControl::R2:
        Shoulder(control, r);
        break;
    case TouchControl::Select:
    case TouchControl::Start:
        System(control, r);
        break;
    case TouchControl::FastHold:
        FastHold(r);
        break;
    case TouchControl::Menu:
        Menu(r);
        break;
    case TouchControl::Wheel:
        Wheel(r);
        break;
    case TouchControl::Toggle:
        Toggle(r);
        break;
    default:
        break;
    }
}

void TouchOverlay::Fill(const core::math::Rect& r, std::uint32_t color)
{
    const std::uint32_t scaled = ScaleColorAlpha(color, m_opacity);
    const auto base = static_cast<std::uint32_t>(m_vertices.size());
    m_vertices.push_back({.x = r.x0, .y = r.y0, .col = scaled});
    m_vertices.push_back({.x = r.x1, .y = r.y0, .col = scaled});
    m_vertices.push_back({.x = r.x1, .y = r.y1, .col = scaled});
    m_vertices.push_back({.x = r.x0, .y = r.y1, .col = scaled});
    for (const std::uint16_t corner : kQuadLoopIndices)
    {
        m_indices.push_back(base + static_cast<std::uint32_t>(corner));
    }
}

void TouchOverlay::Triangle(const TrianglePoints& points, std::uint32_t color)
{
    const std::uint32_t scaled = ScaleColorAlpha(color, m_opacity);
    const auto base = static_cast<std::uint32_t>(m_vertices.size());
    for (const core::math::Vec2 p : points)
    {
        m_vertices.push_back({.x = p.x, .y = p.y, .col = scaled});
    }
    m_indices.insert(m_indices.end(), {base, base + 1U, base + 2U});
}

void TouchOverlay::Line(core::math::Vec2 from, core::math::Vec2 to, float width,
                        std::uint32_t color)
{
    const core::math::Vec2 along = to - from;
    const float length = along.Length();
    if (length <= 0.0F)
    {
        return;
    }
    const std::uint32_t scaled = ScaleColorAlpha(color, m_opacity);
    const core::math::Vec2 side = core::math::Vec2{-along.y, along.x} * (width * kHalf / length);
    const auto base = static_cast<std::uint32_t>(m_vertices.size());
    for (const core::math::Vec2 p : {from + side, to + side, to - side, from - side})
    {
        m_vertices.push_back({.x = p.x, .y = p.y, .col = scaled});
    }
    for (const std::uint16_t corner : kQuadLoopIndices)
    {
        m_indices.push_back(base + static_cast<std::uint32_t>(corner));
    }
}

void TouchOverlay::Disc(core::math::Vec2 centre, float radius, std::uint32_t color)
{
    const std::uint32_t scaled = ScaleColorAlpha(color, m_opacity);
    const auto hub = static_cast<std::uint32_t>(m_vertices.size());
    m_vertices.push_back({.x = centre.x, .y = centre.y, .col = scaled});
    for (int i = 0; i <= kCircleSegments; ++i)
    {
        const core::math::Vec2 p = OnCircle(centre, radius, i);
        m_vertices.push_back({.x = p.x, .y = p.y, .col = scaled});
        if (i > 0)
        {
            const auto rim = static_cast<std::uint32_t>(m_vertices.size()) - 1U;
            m_indices.insert(m_indices.end(), {hub, rim - 1U, rim});
        }
    }
}

void TouchOverlay::Ring(core::math::Vec2 centre, float radius, float width, std::uint32_t color)
{
    const std::uint32_t scaled = ScaleColorAlpha(color, m_opacity);
    const float inner = core::math::Max(0.0F, radius - width);
    const auto base = static_cast<std::uint32_t>(m_vertices.size());
    for (int i = 0; i <= kCircleSegments; ++i)
    {
        const core::math::Vec2 outer_point = OnCircle(centre, radius, i);
        const core::math::Vec2 inner_point = OnCircle(centre, inner, i);
        m_vertices.push_back({.x = outer_point.x, .y = outer_point.y, .col = scaled});
        m_vertices.push_back({.x = inner_point.x, .y = inner_point.y, .col = scaled});
        if (i > 0)
        {
            const std::uint32_t k = base + (2U * static_cast<std::uint32_t>(i));
            m_indices.insert(m_indices.end(), {k - 2U, k, k + 1U, k - 2U, k + 1U, k - 1U});
        }
    }
}

void TouchOverlay::Pill(const core::math::Rect& r, std::uint32_t color)
{
    const float radius = core::math::Min(r.W(), r.H()) * kHalf;
    Fill({r.x0 + radius, r.y0, r.x1 - radius, r.y1}, color);
    Disc({r.x0 + radius, r.Centre().y}, radius, color);
    Disc({r.x1 - radius, r.Centre().y}, radius, color);
}

void TouchOverlay::Frame(const core::math::Rect& r, float width, std::uint32_t color)
{
    Fill({r.x0, r.y0, r.x1, r.y0 + width}, color);
    Fill({r.x0, r.y1 - width, r.x1, r.y1}, color);
    Fill({r.x0, r.y0 + width, r.x0 + width, r.y1 - width}, color);
    Fill({r.x1 - width, r.y0 + width, r.x1, r.y1 - width}, color);
}

void TouchOverlay::Face(TouchControl control, const core::math::Rect& r)
{
    const bool pressed = m_pad.Pressed(control);
    const float size = r.W();
    const core::math::Vec2 c = r.Centre();
    const float stroke = size * kStrokeShare;
    const float glyph = size * kGlyphShare;
    const std::uint32_t ink = pressed ? kPressedGlyph : kGlyph;
    Disc(c, size * kHalf, pressed ? kPressedPlate : kPlate);
    Ring(c, size * kHalf, size * kEdgeShare, kEdge);
    if (control == TouchControl::Triangle)
    {
        const float half = glyph * kTriangleBaseShare;
        const core::math::Vec2 top = c + core::math::Vec2{0.0F, -glyph};
        const core::math::Vec2 right = c + core::math::Vec2{half, glyph * kHalf};
        const core::math::Vec2 left = c + core::math::Vec2{-half, glyph * kHalf};
        Line(top, right, stroke, ink);
        Line(right, left, stroke, ink);
        Line(left, top, stroke, ink);
    }
    else if (control == TouchControl::Square)
    {
        Frame({c.x - glyph, c.y - glyph, c.x + glyph, c.y + glyph}, stroke, ink);
    }
    else if (control == TouchControl::Circle)
    {
        Ring(c, glyph, stroke, ink);
    }
    else
    {
        Line(c + core::math::Vec2{-glyph, -glyph}, c + core::math::Vec2{glyph, glyph}, stroke, ink);
        Line(c + core::math::Vec2{-glyph, glyph}, c + core::math::Vec2{glyph, -glyph}, stroke, ink);
    }
}

void TouchOverlay::DPad(const core::math::Rect& r)
{
    const float arm = r.W() * kArmShare;
    const float tip = arm * kArrowShare;
    const float spread = 2.0F * tip;
    const core::math::Rect hub{r.x0 + arm, r.y0 + arm, r.x1 - arm, r.y1 - arm};
    const core::math::Vec2 c = r.Centre();

    struct Arm
    {
        PadToken token;
        core::math::Rect rect;
        TrianglePoints arrow;
    };

    const std::array<Arm, 4> arms = {{
        {PadToken::DpadUp,
         {hub.x0, r.y0, hub.x1, hub.y0},
         {{{c.x, r.y0 + tip}, {c.x + spread, hub.y0 - tip}, {c.x - spread, hub.y0 - tip}}}},
        {PadToken::DpadRight,
         {hub.x1, hub.y0, r.x1, hub.y1},
         {{{r.x1 - tip, c.y}, {hub.x1 + tip, c.y - spread}, {hub.x1 + tip, c.y + spread}}}},
        {PadToken::DpadDown,
         {hub.x0, hub.y1, hub.x1, r.y1},
         {{{c.x, r.y1 - tip}, {c.x - spread, hub.y1 + tip}, {c.x + spread, hub.y1 + tip}}}},
        {PadToken::DpadLeft,
         {r.x0, hub.y0, hub.x0, hub.y1},
         {{{r.x0 + tip, c.y}, {hub.x0 - tip, c.y + spread}, {hub.x0 - tip, c.y - spread}}}},
    }};
    Fill(hub, kPlate);
    for (const Arm& a : arms)
    {
        const bool pressed = TokenHeld(m_pad, a.token);
        Fill(a.rect, pressed ? kPressedPlate : kPlate);
        Frame(a.rect, arm * kEdgeShare, kEdge);
        Triangle(a.arrow, pressed ? kPressedGlyph : kGlyph);
    }
}

void TouchOverlay::Shoulder(TouchControl control, const core::math::Rect& r)
{
    const bool pressed = m_pad.Pressed(control);
    const float size = r.H();
    const core::math::Vec2 c = r.Centre();
    const std::uint32_t ink = pressed ? kPressedGlyph : kGlyph;
    Pill(r, pressed ? kPressedPlate : kPlate);
    const float radius = size * kDotShare;
    if (control == TouchControl::L2 || control == TouchControl::R2)
    {
        const core::math::Vec2 apart{size * kDotSpacingShare * kHalf, 0.0F};
        Disc(c - apart, radius, ink);
        Disc(c + apart, radius, ink);
    }
    else
    {
        Disc(c, radius, ink);
    }
    const float edge = size * kEdgeShare;
    Line({r.x0 + (size * kHalf), r.y1 - edge}, {r.x1 - (size * kHalf), r.y1 - edge}, edge, kEdge);
}

void TouchOverlay::System(TouchControl control, const core::math::Rect& r)
{
    const bool pressed = m_pad.Pressed(control);
    const float size = r.H();
    const core::math::Vec2 c = r.Centre();
    const std::uint32_t ink = pressed ? kPressedGlyph : kGlyph;
    Pill(r, pressed ? kPressedPlate : kPlate);
    if (control == TouchControl::Start)
    {
        const float half = size * kStartShare;
        Triangle({{{c.x - half, c.y - half}, {c.x + half, c.y}, {c.x - half, c.y + half}}}, ink);
        return;
    }
    const core::math::Vec2 extent{size * kSelectWidthShare, size * kSelectHeightShare * kHalf};
    const core::math::Vec2 shift{size * kSelectOffsetShare, size * kSelectOffsetShare};
    const float stroke = size * kEdgeShare;
    for (const core::math::Vec2 centre : {c - shift, c + shift})
    {
        const core::math::Vec2 lo = centre - extent;
        const core::math::Vec2 hi = centre + extent;
        Frame({lo.x, lo.y, hi.x, hi.y}, stroke, ink);
    }
}

void TouchOverlay::Toggle(const core::math::Rect& r)
{
    const float size = r.H();
    const float half = size * kToggleShare;
    const float stroke = size * kEdgeShare;
    const bool shown = m_pad.Shown();
    const core::math::Vec2 c = r.Centre();
    Pill(r, shown ? kPlate : kHiddenPlate);
    const std::uint32_t ink = shown ? kGlyph : kHiddenGlyph;
    Line(c - core::math::Vec2{half, 0.0F}, c + core::math::Vec2{half, 0.0F},
         stroke * kCrossStrokeScale, ink);
    Line(c - core::math::Vec2{0.0F, half}, c + core::math::Vec2{0.0F, half},
         stroke * kCrossStrokeScale, ink);
}

void TouchOverlay::Menu(const core::math::Rect& r)
{
    const bool pressed = m_pad.Pressed(TouchControl::Menu);
    const float size = r.H();
    const core::math::Vec2 c = r.Centre();
    const float stroke = size * kEdgeShare;
    const float bar_half = size * kToggleShare;
    const float bar_gap = size * kMenuBarGapShare;
    Pill(r, pressed ? kPressedPlate : kPlate);
    const std::uint32_t ink = pressed ? kPressedGlyph : kGlyph;
    for (const float dy : {-bar_gap, 0.0F, bar_gap})
    {
        Line({c.x - bar_half, c.y + dy}, {c.x + bar_half, c.y + dy}, stroke, ink);
    }
}

void TouchOverlay::Wheel(const core::math::Rect& r)
{
    const bool pressed = m_pad.Pressed(TouchControl::Wheel);
    const float size = r.H();
    const core::math::Vec2 c = r.Centre();
    const float stroke = size * kEdgeShare;
    Pill(r, pressed ? kPressedPlate : kPlate);
    const std::uint32_t ink = pressed ? kPressedGlyph : kGlyph;
    Ring(c, size * kToggleShare, stroke, ink);
    Disc(c, stroke, ink);
}

void TouchOverlay::FastHold(const core::math::Rect& r)
{
    const bool pressed = m_pad.Pressed(TouchControl::FastHold);
    const float size = r.H();
    const core::math::Vec2 c = r.Centre();
    const float half = size * kStartShare;
    const float shift = half * kFastHoldShiftShare;
    const float tip_half = half * kFastHoldHalfWidthShare;
    const std::uint32_t ink = pressed ? kPressedGlyph : kGlyph;
    Pill(r, pressed ? kPressedPlate : kPlate);
    for (const float dx : {-shift, shift})
    {
        Triangle({{{c.x + dx - tip_half, c.y - half},
                   {c.x + dx + tip_half, c.y},
                   {c.x + dx - tip_half, c.y + half}}},
                 ink);
    }
}

} // namespace

std::unique_ptr<IOverlayHooks> MakeTouchOverlay(const TouchPadController& pad)
{
    return std::make_unique<TouchOverlay>(pad);
}

} // namespace platform::gfx
