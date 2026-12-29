#include "engine/ui/provider/overlay_provider.h"
#include "engine/ui/toolkit/canvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

namespace ui
{
namespace
{

#include "confirm_modal_rcss.inc"
#include "confirm_modal_rml.inc"

constexpr float kInvByte = 1.0F / 255.0F;
constexpr std::size_t kRgbaStride = 4U;
constexpr std::size_t kRgbaAlphaOffset = 3U;
constexpr std::size_t kVerticesPerTriangle = 3U;
constexpr long kMaxChannelLong = 255L;
constexpr float kLayoutFrameWidthFrac = 0.90F;
constexpr float kMinDpRatio = 0.25F;
constexpr float kMaxDpRatio = 8.0F;
constexpr float kMaxClientExtent = 32768.0F;

[[nodiscard]] float ClampDpRatio(float dp_ratio) noexcept
{
    return (dp_ratio > 0.0F && std::isfinite(dp_ratio))
               ? std::clamp(dp_ratio, kMinDpRatio, kMaxDpRatio)
               : 1.0F;
}

[[nodiscard]] float ClampClientExtent(float extent) noexcept
{
    return (extent > 0.0F && std::isfinite(extent)) ? std::clamp(extent, 1.0F, kMaxClientExtent)
                                                    : 1.0F;
}

[[nodiscard]] std::string HexRgb(Color4 c)
{
    const auto byte = [](float v) -> unsigned
    {
        const float clamped = std::clamp(v, 0.0F, 1.0F);
        return static_cast<unsigned>(std::lround(clamped * 255.0F));
    };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", byte(c.r), byte(c.g), byte(c.b));
    return std::string{buf};
}

[[nodiscard]] Color32 UnpremultiplyVertexColor(const OverlayVertex& v) noexcept
{
    const float a = static_cast<float>(v.a) * kInvByte;
    if (a <= 0.0F)
    {
        return Rgba32(0U, 0U, 0U, 0U);
    }
    const float inv_a = 1.0F / a;
    const auto ch = [inv_a](std::uint8_t raw) -> std::uint8_t
    {
        const float val = std::min(1.0F, (static_cast<float>(raw) * kInvByte) * inv_a);
        return static_cast<std::uint8_t>(
            std::clamp(std::lround(val * 255.0F), 0L, kMaxChannelLong));
    };
    return Rgba32(ch(v.r), ch(v.g), ch(v.b), v.a);
}

[[nodiscard]] std::vector<std::uint8_t> UnpremultiplyRgba(const OverlayTexture& tex)
{
    std::vector<std::uint8_t> out(tex.rgba.size(), 0U);
    for (std::size_t i = 0U; i + kRgbaAlphaOffset < tex.rgba.size(); i += kRgbaStride)
    {
        const std::uint8_t a = tex.rgba[i + kRgbaAlphaOffset];
        if (a == 0U)
        {
            continue;
        }
        if (a == 255U)
        {
            for (std::size_t c = 0U; c < kRgbaStride; ++c)
            {
                out[i + c] = tex.rgba[i + c];
            }
            continue;
        }
        const float inv_a = 255.0F / static_cast<float>(a);
        for (std::size_t c = 0U; c < kRgbaAlphaOffset; ++c)
        {
            out[i + c] = static_cast<std::uint8_t>(std::clamp(
                std::lround(static_cast<float>(tex.rgba[i + c]) * inv_a), 0L, kMaxChannelLong));
        }
        out[i + kRgbaAlphaOffset] = a;
    }
    return out;
}

[[nodiscard]] std::string_view LayoutClassName(UILayoutStyle style) noexcept
{
    switch (style)
    {
    case UILayoutStyle::Compact:
        return "layout-compact";
    case UILayoutStyle::Handheld:
        return "layout-handheld";
    case UILayoutStyle::Classic:
        return "layout-classic";
    case UILayoutStyle::Modern:
    default:
        return "layout-modern";
    }
}

[[nodiscard]] std::string_view ThemeClassName(UIThemeStyle style) noexcept
{
    switch (style)
    {
    case UIThemeStyle::ChrysmAzure:
        return "theme-chrysm-azure";
    case UIThemeStyle::WarmPaper:
        return "theme-warm-paper";
    case UIThemeStyle::HighContrast:
        return "theme-high-contrast";
    case UIThemeStyle::MidnightSlate:
    default:
        return "theme-midnight-slate";
    }
}

[[nodiscard]] std::string_view MotionClassName(UIMotionFeel feel) noexcept
{
    switch (feel)
    {
    case UIMotionFeel::Instant:
        return "motion-instant";
    case UIMotionFeel::Fluid:
        return "motion-fluid";
    case UIMotionFeel::Crisp:
    default:
        return "motion-crisp";
    }
}

} // namespace

std::string_view BuiltinConfirmModalRml() noexcept
{
    return kBuiltinConfirmModalRml;
}

std::string_view BuiltinConfirmModalRcss() noexcept
{
    return kBuiltinConfirmModalRcss;
}

OverlayResolutionSpec ResolveOverlayResolution(const UIFrame& frame) noexcept
{
    const float client_w = ClampClientExtent(frame.size.x);
    const float client_h = ClampClientExtent(frame.size.y);
    const float dp = ClampDpRatio(frame.dpi);
    return OverlayResolutionSpec{
        .platform_width = static_cast<std::int32_t>(std::max(1.0F, std::round(client_w * dp))),
        .platform_height = static_cast<std::int32_t>(std::max(1.0F, std::round(client_h * dp))),
        .client_width = client_w,
        .client_height = client_h,
        .dp_ratio = dp,
    };
}

bool RefreshOverlayBindingForFrame(OverlayStyleBinding& binding, const UIFrame& frame) noexcept
{
    const OverlayResolutionSpec next_res = ResolveOverlayResolution(frame);
    const bool classic = (binding.layout_style == UILayoutStyle::Classic);
    const Rect next_safe =
        ComputeMenuPanelRect(frame, binding.layout_style, classic, 1.0F, kLayoutFrameWidthFrac);
    const bool res_changed =
        binding.resolution.platform_width != next_res.platform_width ||
        binding.resolution.platform_height != next_res.platform_height ||
        std::fabs(binding.resolution.dp_ratio - next_res.dp_ratio) > 1e-4F ||
        std::fabs(binding.resolution.client_width - next_res.client_width) > 0.5F ||
        std::fabs(binding.resolution.client_height - next_res.client_height) > 0.5F;
    const bool safe_changed = std::fabs(binding.safe_panel.x0 - next_safe.x0) > 0.5F ||
                              std::fabs(binding.safe_panel.y0 - next_safe.y0) > 0.5F ||
                              std::fabs(binding.safe_panel.x1 - next_safe.x1) > 0.5F ||
                              std::fabs(binding.safe_panel.y1 - next_safe.y1) > 0.5F;
    if (!res_changed && !safe_changed)
    {
        return false;
    }
    binding.resolution = next_res;
    binding.safe_panel = next_safe;
    return true;
}

OverlayStyleBinding BuildOverlayStyleBinding(const runtime::UISettings& settings,
                                             const UIFrame& frame)
{
    OverlayStyleBinding out{};
    out.layout_style = ClampUILayoutStyle(settings.layout_style);
    out.theme_style = ClampUIThemeStyle(settings.theme_style);
    out.motion_feel = ClampUIMotionFeel(settings.motion_feel);
    out.flash_reduction = settings.flash_reduction;
    out.theme = MakeNeutralTheme();
    out.theme.flash_reduction = settings.flash_reduction;
    out.theme.motion_feel = out.motion_feel;
    ApplyLayoutStyle(out.theme, out.layout_style);
    ApplyThemeStyle(out.theme, out.theme_style);
    out.layout = ResolveLayoutSpec(out.layout_style);
    out.resolution = ResolveOverlayResolution(frame);
    const bool classic = (out.layout_style == UILayoutStyle::Classic);
    out.safe_panel =
        ComputeMenuPanelRect(frame, out.layout_style, classic, 1.0F, kLayoutFrameWidthFrac);
    out.layout_class = std::string{LayoutClassName(out.layout_style)};
    out.theme_class = std::string{ThemeClassName(out.theme_style)};
    out.motion_class = std::string{MotionClassName(out.motion_feel)};
    out.body_classes = "ui-root " + out.layout_class + " " + out.theme_class + " " +
                       out.motion_class + (out.flash_reduction ? " flash-reduction" : "");
    return out;
}

std::string BuildThemeTokensRcss(const OverlayStyleBinding& binding)
{
    std::string out;
    out.reserve(512U);
    out += "body {\n";
    out += "    color: " + HexRgb(binding.theme.text_primary) + ";\n";
    out += "}\n";
    out += ".ui-safe-zone {\n";
    char rect_buf[160];
    std::snprintf(rect_buf, sizeof(rect_buf),
                  "    left: %.1fdp;\n    top: %.1fdp;\n    width: %.1fdp;\n    height: %.1fdp;\n",
                  std::round(binding.safe_panel.x0), std::round(binding.safe_panel.y0),
                  std::round(binding.safe_panel.W()), std::round(binding.safe_panel.H()));
    out += rect_buf;
    out += "}\n";
    out += ".ui-confirm-modal {\n";
    out += "    background-color: " + HexRgb(binding.theme.card) + ";\n";
    out += "    border-color: " + HexRgb(binding.theme.border) + ";\n";
    out += "}\n";
    out += ".ui-modal-title {\n";
    out += "    color: " + HexRgb(binding.theme.text_primary) + ";\n";
    out += "}\n";
    out += ".ui-modal-body, .ui-modal-meta {\n";
    out += "    color: " + HexRgb(binding.theme.text_secondary) + ";\n";
    out += "}\n";
    out += ".ui-button-primary {\n";
    out += "    border-color: " + HexRgb(binding.theme.accent) + ";\n";
    out += "}\n";
    return out;
}

void OverlayTextureCache::Clear(Backend& backend) noexcept
{
    for (const Entry& entry : m_entries)
    {
        if (entry.handle != kInvalidTexture)
        {
            backend.DestroyTexture(entry.handle);
        }
    }
    m_entries.clear();
}

TextureHandle OverlayTextureCache::Resolve(Backend& backend, const OverlayTexture& tex)
{
    if (tex.id == 0U || tex.width <= 0 || tex.height <= 0 || tex.rgba.empty())
    {
        return kInvalidTexture;
    }
    for (Entry& entry : m_entries)
    {
        if (entry.overlay_id != tex.id)
        {
            continue;
        }
        if (entry.revision == tex.revision && entry.handle != kInvalidTexture)
        {
            return entry.handle;
        }
        if (entry.handle != kInvalidTexture)
        {
            backend.DestroyTexture(entry.handle);
        }
        const std::vector<std::uint8_t> straight = UnpremultiplyRgba(tex);
        entry.handle = backend.CreateTextureRgba8(
            tex.width, tex.height, straight, Backend::TexFilter::Linear, Backend::TexWrap::Clamp);
        entry.revision = tex.revision;
        return entry.handle;
    }
    const std::vector<std::uint8_t> straight = UnpremultiplyRgba(tex);
    const TextureHandle handle = backend.CreateTextureRgba8(
        tex.width, tex.height, straight, Backend::TexFilter::Linear, Backend::TexWrap::Clamp);
    if (handle != kInvalidTexture)
    {
        m_entries.push_back(Entry{
            .overlay_id = tex.id,
            .revision = tex.revision,
            .handle = handle,
        });
    }
    return handle;
}

void OverlayTextureCache::PruneMissing(Backend& backend, const OverlayFrameOutput& frame) noexcept
{
    std::erase_if(m_entries,
                  [&backend, &frame](const Entry& entry) noexcept
                  {
                      if (frame.FindTexture(entry.overlay_id) != nullptr)
                      {
                          return false;
                      }
                      if (entry.handle != kInvalidTexture)
                      {
                          backend.DestroyTexture(entry.handle);
                      }
                      return true;
                  });
}

void EmitOverlayFrameToBackend(const OverlayFrameOutput& overlay_frame, Backend& backend,
                               OverlayTextureCache& tex_cache, std::int32_t platform_width,
                               std::int32_t platform_height, float dp_ratio)
{
    if (platform_width <= 0 || platform_height <= 0)
    {
        return;
    }
    const float safe_dp = ClampDpRatio(dp_ratio);
    const float inv_dp = 1.0F / safe_dp;
    tex_cache.PruneMissing(backend, overlay_frame);
    std::vector<std::pair<std::uint64_t, TextureHandle>> resolved_textures;
    resolved_textures.reserve(overlay_frame.textures.size());
    for (const OverlayTexture& tex : overlay_frame.textures)
    {
        resolved_textures.emplace_back(tex.id, tex_cache.Resolve(backend, tex));
    }

    const auto find_tex = [&resolved_textures](std::uint64_t id) noexcept -> TextureHandle
    {
        for (const auto& [tex_id, handle] : resolved_textures)
        {
            if (tex_id == id)
            {
                return handle;
            }
        }
        return kInvalidTexture;
    };

    std::vector<DrawVertex> verts;
    std::vector<std::uint32_t> indices;
    const auto vw = static_cast<float>(platform_width);
    const auto vh = static_cast<float>(platform_height);

    for (const OverlayDrawCommand& cmd : overlay_frame.commands)
    {
        if (cmd.index_count < kVerticesPerTriangle || cmd.vertex_count == 0U)
        {
            continue;
        }
        if (cmd.vertex_offset + cmd.vertex_count > overlay_frame.vertices.size())
        {
            continue;
        }
        if (cmd.index_offset + cmd.index_count > overlay_frame.indices.size())
        {
            continue;
        }

        const bool clipped = cmd.scissor.enabled;
        if (clipped)
        {
            const float x0 = std::clamp(static_cast<float>(cmd.scissor.x), 0.0F, vw) * inv_dp;
            const float y0 = std::clamp(static_cast<float>(cmd.scissor.y), 0.0F, vh) * inv_dp;
            const float x1 =
                std::clamp(static_cast<float>(cmd.scissor.x + cmd.scissor.width), 0.0F, vw) *
                inv_dp;
            const float y1 =
                std::clamp(static_cast<float>(cmd.scissor.y + cmd.scissor.height), 0.0F, vh) *
                inv_dp;
            if (x1 <= x0 || y1 <= y0)
            {
                continue;
            }
            backend.PushClipRect({x0, y0, x1, y1}, true);
        }

        verts.clear();
        verts.reserve(cmd.vertex_count);
        for (std::size_t i = 0U; i < cmd.vertex_count; ++i)
        {
            const OverlayVertex& src = overlay_frame.vertices[cmd.vertex_offset + i];
            verts.push_back(DrawVertex{
                .x = (src.x + cmd.translate_x) * inv_dp,
                .y = (src.y + cmd.translate_y) * inv_dp,
                .u = src.u,
                .v = src.v,
                .col = UnpremultiplyVertexColor(src),
            });
        }
        indices.assign(overlay_frame.indices.begin() +
                           static_cast<std::ptrdiff_t>(cmd.index_offset),
                       overlay_frame.indices.begin() +
                           static_cast<std::ptrdiff_t>(cmd.index_offset + cmd.index_count));
        const TextureHandle tex = cmd.texture_id != 0U ? find_tex(cmd.texture_id) : kInvalidTexture;
        backend.AddIndexedTriangles(verts, indices, tex);

        if (clipped)
        {
            backend.PopClipRect();
        }
    }
}

bool EmitOverlayFrame(IOverlayHost& host, OverlayFrameOutput& cache, Backend& backend,
                      OverlayTextureCache& tex_cache, std::int32_t platform_width,
                      std::int32_t platform_height, float dp_ratio, bool has_focus)
{
    if (!host.IsInitialized() || platform_width <= 0 || platform_height <= 0)
    {
        return false;
    }
    const float safe_dp = ClampDpRatio(dp_ratio);
    const std::uint64_t generation = host.ContentGeneration();
    if (cache.IsCacheValidFor(platform_width, platform_height, safe_dp, has_focus, generation))
    {
        EmitOverlayFrameToBackend(cache, backend, tex_cache, platform_width, platform_height,
                                  safe_dp);
        return true;
    }
    host.Resize(platform_width, platform_height);
    if (std::fabs(host.DensityIndependentPixelRatio() - safe_dp) > 1e-4F)
    {
        host.SetDensityIndependentPixelRatio(safe_dp);
    }
    cache.InvalidateCache();
    host.UpdateAndRender(cache);
    cache.cached_dp_ratio = safe_dp;
    cache.cached_has_focus = has_focus;
    EmitOverlayFrameToBackend(cache, backend, tex_cache, platform_width, platform_height, safe_dp);
    return false;
}

NativeCanvasOverlayProvider::NativeCanvasOverlayProvider() = default;

void NativeCanvasOverlayProvider::SetFileLoader(OverlayFileLoader loader) noexcept
{
    m_loader = loader;
}

void NativeCanvasOverlayProvider::SetReplacementGate(OverlayReplacementGate gate) noexcept
{
    m_replacement_gate = gate;
    m_replacement_gate_active = true;
}

void NativeCanvasOverlayProvider::ClearReplacementGate() noexcept
{
    m_replacement_gate = OverlayReplacementGate{};
    m_replacement_gate_active = false;
}

void NativeCanvasOverlayProvider::SetVanillaMode(bool enabled) noexcept
{
    m_vanilla_mode = enabled;
}

bool NativeCanvasOverlayProvider::Initialize(const UIFrame& frame)
{
    m_binding = BuildOverlayStyleBinding(runtime::UISettings{}, frame);
    m_initialized = true;
    return true;
}

void NativeCanvasOverlayProvider::Shutdown() noexcept
{
    m_documents.clear();
    m_stack.Clear();
    m_last_frame.ClearFrame();
    m_initialized = false;
}

void NativeCanvasOverlayProvider::ApplySettings(const runtime::UISettings& settings,
                                                const UIFrame& frame)
{
    m_binding = BuildOverlayStyleBinding(settings, frame);
}

bool NativeCanvasOverlayProvider::LoadDocument(std::string_view document_path)
{
    if (!m_initialized || document_path.empty())
    {
        return false;
    }
    std::string content;
    if (m_loader.read != nullptr && m_loader.read(m_loader.ctx, document_path, content))
    {
        m_documents.push_back(std::move(content));
        return true;
    }
    if (document_path == kConfirmModalRmlPath)
    {
        m_documents.emplace_back(BuiltinConfirmModalRml());
        return true;
    }
    return false;
}

bool NativeCanvasOverlayProvider::LoadDocumentFromMemory(std::string_view document_markup)
{
    if (!m_initialized || document_markup.empty())
    {
        return false;
    }
    m_documents.emplace_back(document_markup);
    return true;
}

void NativeCanvasOverlayProvider::UnloadAllDocuments()
{
    m_documents.clear();
}

void NativeCanvasOverlayProvider::AdvanceClock(double dt_seconds) noexcept
{
    if (dt_seconds > 0.0)
    {
        m_elapsed += dt_seconds;
    }
}

void NativeCanvasOverlayProvider::Render(Backend& backend, const UIFrame& frame, bool has_focus)
{
    (void)has_focus;
    if (!m_initialized)
    {
        return;
    }
    (void)RefreshOverlayBindingForFrame(m_binding, frame);
    const bool stack_hidden = !m_stack.Empty() && m_stack.FocusedOverlay() == nullptr;
    const bool bypass = m_documents.empty() || stack_hidden || m_vanilla_mode ||
                        m_binding.layout_style == UILayoutStyle::Classic ||
                        (m_replacement_gate_active &&
                         !m_replacement_gate.AllowsRmlUiRender(m_binding.layout_style));
    if (bypass)
    {
        m_last_frame.ClearFrame();
        return;
    }
    Canvas canvas(&backend, frame);
    const Rect panel = m_binding.safe_panel.Empty() ? frame.Safe() : m_binding.safe_panel;
    const float modal_w = std::min(panel.W(), frame.Px(420.0F));
    const float modal_h = std::min(panel.H(), frame.Px(160.0F));
    const float x0 = panel.x0 + ((panel.W() - modal_w) * 0.5F);
    const float y0 = panel.y0 + ((panel.H() - modal_h) * 0.5F);
    const Rect card{x0, y0, x0 + modal_w, y0 + modal_h};
    canvas.Fill(card, Color(m_binding.theme.card), m_binding.theme.radius_md);
    canvas.Border(card, Color(m_binding.theme.accent),
                  m_binding.theme.strong_focus_outline ? 3.0F : 2.0F, m_binding.theme.radius_md);
    canvas.Text({x0 + frame.Px(18.0F), y0 + frame.Px(18.0F)}, frame.FontPx(18.0F),
                Color(m_binding.theme.text_primary), "Apply Display Changes?", true);
    canvas.Text({x0 + frame.Px(18.0F), y0 + frame.Px(54.0F)}, frame.FontPx(14.0F),
                Color(m_binding.theme.text_secondary),
                "Keep the updated layout, theme, and motion feel settings.", false);
    m_last_frame.valid = true;
    m_last_frame.cached_viewport_width = m_binding.resolution.platform_width;
    m_last_frame.cached_viewport_height = m_binding.resolution.platform_height;
    m_last_frame.cached_dp_ratio = m_binding.resolution.dp_ratio;
}

} // namespace ui
