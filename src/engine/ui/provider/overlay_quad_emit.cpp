#include "engine/ui/provider/overlay_provider.h"
#include "engine/ui/toolkit/canvas.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ui
{
namespace
{

#include "confirm_modal_rml.inc"
#include "overlay_skin_rcss.inc"
#include "settings_overlay_rml.inc"

constexpr float kInvByte = 1.0F / 255.0F;
constexpr std::size_t kRgbaStride = 4U;
constexpr std::size_t kRgbaAlphaOffset = 3U;
constexpr std::size_t kVerticesPerTriangle = 3U;
constexpr long kMaxChannelLong = 255L;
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

} // namespace

std::string_view BuiltinOverlaySkinRcss() noexcept
{
    return kBuiltinOverlaySkinRcss;
}

std::string_view BuiltinConfirmModalRml() noexcept
{
    return kBuiltinConfirmModalRml;
}

std::string_view BuiltinSettingsOverlayRml() noexcept
{
    return kBuiltinSettingsOverlayRml;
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
    const Backend::TexFilter filter =
        tex.pixel_art ? Backend::TexFilter::PixelArtAA : Backend::TexFilter::Linear;
    const Backend::TexWrap wrap = tex.repeat ? Backend::TexWrap::Repeat : Backend::TexWrap::Clamp;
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
        entry.handle = backend.CreateTextureRgba8(tex.width, tex.height, straight, filter, wrap);
        entry.revision = tex.revision;
        return entry.handle;
    }
    const std::vector<std::uint8_t> straight = UnpremultiplyRgba(tex);
    const TextureHandle handle =
        backend.CreateTextureRgba8(tex.width, tex.height, straight, filter, wrap);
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

} // namespace ui
