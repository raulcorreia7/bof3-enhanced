#include "engine/core/log/log.h"
#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_rml_internal.h"

#include <algorithm>
#include <cmath>
#include <utility>

#if defined(UI_HAS_RMLUI)

namespace ui::detail
{

double RmlSystemBackend::GetElapsedTime()
{
    return m_elapsed;
}

void RmlSystemBackend::JoinPath(Rml::String& translated_path, const Rml::String& document_path,
                                const Rml::String& path)
{
    if (std::string_view{path}.starts_with(kGameUiUriPrefix))
    {
        translated_path = path;
        return;
    }
    Rml::SystemInterface::JoinPath(translated_path, document_path, path);
}

bool RmlSystemBackend::LogMessage(Rml::Log::Type type, const Rml::String& message)
{
    if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)
    {
        core::Log::Error("rmlui", "{}", message);
    }
    else if (type == Rml::Log::LT_WARNING)
    {
        core::Log::Warn("rmlui", "{}", message);
    }
    return true;
}

void RmlRenderBackend::BeginFrame(OverlayFrameOutput& out_frame) noexcept
{
    m_frame = &out_frame;
    m_frame->ClearFrame();
    m_scissor = OverlayScissorRect{};
    m_has_transform = false;
    m_transform = Rml::Matrix4f::Identity();
}

void RmlRenderBackend::EndFrame(std::int32_t viewport_w, std::int32_t viewport_h,
                                std::uint64_t content_generation)
{
    if (m_frame != nullptr)
    {
        m_frame->compiled_geometry_count = static_cast<std::uint64_t>(m_geometries.size());
        m_frame->active_texture_count = static_cast<std::uint64_t>(m_textures.size());
        m_frame->cached_viewport_width = viewport_w;
        m_frame->cached_viewport_height = viewport_h;
        m_frame->cached_content_generation = content_generation;
        CollectReferencedTextures(*m_frame);
        m_frame->valid = true;
    }
    m_frame = nullptr;
}

void RmlRenderBackend::Reset()
{
    m_frame = nullptr;
    m_texture_bridge = nullptr;
    m_scissor = OverlayScissorRect{};
    m_has_transform = false;
    m_transform = Rml::Matrix4f::Identity();
    m_next_geometry_id = 1U;
    m_next_texture_id = 1U;
    m_next_texture_revision = 1U;
    m_geometries.clear();
    m_textures.clear();
    m_seen_textures.clear();
}

Rml::CompiledGeometryHandle RmlRenderBackend::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                              Rml::Span<const int> indices)
{
    StoredGeometry geom{};
    geom.vertices.reserve(vertices.size());
    for (const Rml::Vertex& v : vertices)
    {
        geom.vertices.push_back(OverlayVertex{
            .x = v.position.x,
            .y = v.position.y,
            .u = v.tex_coord.x,
            .v = v.tex_coord.y,
            .r = v.colour.red,
            .g = v.colour.green,
            .b = v.colour.blue,
            .a = v.colour.alpha,
        });
    }
    geom.indices.reserve(indices.size());
    for (const int idx : indices)
    {
        geom.indices.push_back(idx >= 0 ? static_cast<std::uint32_t>(idx) : 0U);
    }
    const std::uint64_t id = m_next_geometry_id++;
    m_geometries.emplace(id, std::move(geom));
    return static_cast<Rml::CompiledGeometryHandle>(id);
}

void RmlRenderBackend::RenderGeometry(Rml::CompiledGeometryHandle geometry,
                                      Rml::Vector2f translation, Rml::TextureHandle texture)
{
    if (m_frame == nullptr)
    {
        return;
    }
    const auto it = m_geometries.find(static_cast<std::uint64_t>(geometry));
    if (it == m_geometries.end())
    {
        return;
    }

    const StoredGeometry& geom = it->second;
    OverlayDrawCommand cmd{};
    cmd.geometry_id = static_cast<std::uint64_t>(geometry);
    cmd.texture_id = static_cast<std::uint64_t>(texture);
    cmd.translate_x = m_has_transform ? 0.0F : translation.x;
    cmd.translate_y = m_has_transform ? 0.0F : translation.y;
    cmd.scissor = m_scissor;
    cmd.vertex_offset = m_frame->vertices.size();
    cmd.vertex_count = geom.vertices.size();
    cmd.index_offset = m_frame->indices.size();
    cmd.index_count = geom.indices.size();

    if (m_has_transform)
    {
        m_frame->vertices.reserve(m_frame->vertices.size() + geom.vertices.size());
        for (OverlayVertex v : geom.vertices)
        {
            Rml::Vector4f p =
                m_transform * Rml::Vector4f{v.x + translation.x, v.y + translation.y, 0.0F, 1.0F};
            if (std::fabs(p.w) > 1e-6F)
            {
                p.x /= p.w;
                p.y /= p.w;
            }
            v.x = p.x;
            v.y = p.y;
            m_frame->vertices.push_back(v);
        }
    }
    else
    {
        m_frame->vertices.insert(m_frame->vertices.end(), geom.vertices.begin(),
                                 geom.vertices.end());
    }
    m_frame->indices.insert(m_frame->indices.end(), geom.indices.begin(), geom.indices.end());
    m_frame->commands.push_back(cmd);
}

void RmlRenderBackend::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
{
    m_geometries.erase(static_cast<std::uint64_t>(geometry));
}

Rml::TextureHandle RmlRenderBackend::LoadTexture(Rml::Vector2i& texture_dimensions,
                                                 const Rml::String& source)
{
    if (m_texture_bridge != nullptr)
    {
        if (auto resolved = m_texture_bridge->ResolveUri(source); resolved && resolved->Valid())
        {
            const auto token = ParseGameUiTextureUri(source);
            const bool repeat = token.has_value() && *token == GameUiTextureToken::PanelTile;
            texture_dimensions = Rml::Vector2i{resolved->width, resolved->height};
            StoredTexture tex{
                .width = resolved->width,
                .height = resolved->height,
                .revision = m_next_texture_revision++,
                .repeat = repeat,
                .pixel_art = true,
                .rgba =
                    std::make_shared<const std::vector<std::uint8_t>>(std::move(resolved->rgba)),
            };
            const std::uint64_t id = m_next_texture_id++;
            m_textures.emplace(id, std::move(tex));
            return static_cast<Rml::TextureHandle>(id);
        }
    }
    texture_dimensions = Rml::Vector2i{1, 1};
    StoredTexture tex{
        .width = 1,
        .height = 1,
        .revision = m_next_texture_revision++,
        .rgba = std::make_shared<const std::vector<std::uint8_t>>(4U, kWhiteChannel),
    };
    const std::uint64_t id = m_next_texture_id++;
    m_textures.emplace(id, std::move(tex));
    return static_cast<Rml::TextureHandle>(id);
}

Rml::TextureHandle RmlRenderBackend::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                     Rml::Vector2i source_dimensions)
{
    StoredTexture tex{};
    tex.width = std::max(0, source_dimensions.x);
    tex.height = std::max(0, source_dimensions.y);
    tex.revision = m_next_texture_revision++;
    tex.rgba = std::make_shared<const std::vector<std::uint8_t>>(source.begin(), source.end());
    const std::uint64_t id = m_next_texture_id++;
    m_textures.emplace(id, std::move(tex));
    return static_cast<Rml::TextureHandle>(id);
}

void RmlRenderBackend::ReleaseTexture(Rml::TextureHandle texture)
{
    m_textures.erase(static_cast<std::uint64_t>(texture));
}

void RmlRenderBackend::EnableScissorRegion(bool enable)
{
    m_scissor.enabled = enable;
}

void RmlRenderBackend::SetScissorRegion(Rml::Rectanglei region)
{
    m_scissor.x = region.Left();
    m_scissor.y = region.Top();
    m_scissor.width = region.Width();
    m_scissor.height = region.Height();
}

void RmlRenderBackend::SetTransform(const Rml::Matrix4f* transform)
{
    if (transform == nullptr)
    {
        m_has_transform = false;
        m_transform = Rml::Matrix4f::Identity();
        return;
    }
    m_has_transform = true;
    m_transform = *transform;
}

void RmlRenderBackend::CollectReferencedTextures(OverlayFrameOutput& out_frame) const
{
    m_seen_textures.clear();
    for (const OverlayDrawCommand& cmd : out_frame.commands)
    {
        if (cmd.texture_id == 0U || !m_seen_textures.insert(cmd.texture_id).second)
        {
            continue;
        }
        const auto it = m_textures.find(cmd.texture_id);
        if (it == m_textures.end())
        {
            continue;
        }
        out_frame.textures.push_back(OverlayTexture{
            .id = cmd.texture_id,
            .width = it->second.width,
            .height = it->second.height,
            .revision = it->second.revision,
            .repeat = it->second.repeat,
            .pixel_art = it->second.pixel_art,
            .shared_rgba = it->second.rgba,
        });
    }
}

} // namespace ui::detail

#endif
