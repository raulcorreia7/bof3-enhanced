#pragma once

#include "engine/core/i18n/bitmap_font.h"
#include "engine/ui/provider/overlay_provider.h"

#include <ankerl/unordered_dense.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stb_truetype.h>
#include <string>
#include <string_view>
#include <vector>

#if defined(UI_HAS_RMLUI)
  #include <RmlUi/Core.h>
#endif

namespace ui::detail
{

inline constexpr std::uint8_t kWhiteChannel = 255U;
inline constexpr float kInvByte = 1.0F / 255.0F;
inline constexpr std::size_t kRgbaStride = 4U;
inline constexpr std::size_t kRgbaAlphaOffset = 3U;
inline constexpr std::int32_t kDefaultFontSizePx = 16;
inline constexpr std::int32_t kMinFontSizePx = 6;
inline constexpr std::int32_t kMaxFontSizePx = 256;
inline constexpr std::uint16_t kFontWeightRegular = 400U;
inline constexpr std::uint16_t kFontWeightBold = 700U;
inline constexpr std::uint8_t kFontStyleNormal = 0U;
inline constexpr float kFontAscentRatio = 0.80F;
inline constexpr float kFontDescentRatio = 0.20F;
inline constexpr float kFontLineSpacingRatio = 1.25F;
inline constexpr float kFontXHeightRatio = 0.50F;
inline constexpr std::int32_t kInitialAtlasSize = 512;
inline constexpr std::int32_t kAtlasGlyphPad = 1;

#if defined(UI_HAS_RMLUI)

struct StoredGeometry
{
    std::vector<OverlayVertex> vertices;
    std::vector<std::uint32_t> indices;
};

struct StoredTexture
{
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint64_t revision = 1U;
    bool repeat = false;
    bool pixel_art = false;
    std::shared_ptr<const std::vector<std::uint8_t>> rgba{};
};

struct GlyphKey
{
    std::uint32_t source_id = 0U;
    std::int32_t size_px = kDefaultFontSizePx;
    std::uint32_t glyph_id = 0U;

    [[nodiscard]] constexpr bool operator==(const GlyphKey&) const noexcept = default;
};

struct GlyphKeyHash
{
    [[nodiscard]] std::size_t operator()(const GlyphKey& k) const noexcept
    {
        constexpr std::uint64_t kGlyphHashMul = 0x9e3779b97f4a7c15ULL;
        constexpr std::uint64_t kGlyphSourceMul = 0xbf58476d1ce4e5b9ULL;
        const std::uint64_t h0 = static_cast<std::uint64_t>(k.source_id) * kGlyphSourceMul;
        const std::uint64_t h1 =
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.size_px)) * kGlyphHashMul;
        const std::uint64_t h2 = static_cast<std::uint64_t>(k.glyph_id);
        return static_cast<std::size_t>(h0 ^ h1 ^ h2);
    }
};

struct FaceKey
{
    std::uint64_t family_hash = 0U;
    std::uint8_t style = kFontStyleNormal;
    std::uint16_t weight = kFontWeightRegular;
    std::int32_t size_px = kDefaultFontSizePx;

    [[nodiscard]] constexpr bool operator==(const FaceKey&) const noexcept = default;
};

struct FaceKeyHash
{
    [[nodiscard]] std::size_t operator()(const FaceKey& k) const noexcept
    {
        constexpr std::uint64_t kFaceMixA = 0x9e3779b97f4a7c15ULL;
        constexpr std::uint64_t kFaceMixB = 0xbf58476d1ce4e5b9ULL;
        constexpr std::uint32_t kStyleShift = 48U;
        constexpr std::uint32_t kWeightShift = 32U;
        const std::uint64_t packed =
            (static_cast<std::uint64_t>(k.style) << kStyleShift) |
            (static_cast<std::uint64_t>(k.weight) << kWeightShift) |
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.size_px));
        return static_cast<std::size_t>((k.family_hash * kFaceMixA) ^ (packed * kFaceMixB));
    }
};

struct PackedGlyph
{
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::int32_t bearing_x = 0;
    std::int32_t bearing_y = 0;
};

struct RasterGlyphBitmap
{
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::vector<std::uint8_t> coverage;
};

class RmlGlyphAtlas
{
public:
    RmlGlyphAtlas();

    void Reset();
    void InvalidateEntries();
    void ReleaseAllTextures() noexcept;
    void PurgeRetiredTextures(Rml::RenderManager& render_manager) noexcept;

    [[nodiscard]] int Version() const noexcept { return m_version; }

    [[nodiscard]] std::int32_t Width() const noexcept { return m_width; }

    [[nodiscard]] std::int32_t Height() const noexcept { return m_height; }

    [[nodiscard]] const PackedGlyph* Find(const GlyphKey& key) const noexcept;
    [[nodiscard]] const PackedGlyph* Insert(const GlyphKey& key, const RasterGlyphBitmap& bitmap);
    [[nodiscard]] Rml::Texture ResolveTexture(Rml::RenderManager& render_manager);

private:
    struct FrozenAtlas
    {
        std::int32_t width = 0;
        std::int32_t height = 0;
        std::vector<std::uint8_t> rgba;
    };

    struct RenderManagerSlot
    {
        Rml::CallbackTexture current{};
        std::vector<Rml::CallbackTexture> retired;
        std::shared_ptr<FrozenAtlas> pending_snapshot;
        std::int32_t width = 0;
        std::int32_t height = 0;
        int version = 0;
        bool materialized = false;
    };

    bool GrowAtlas();
    bool ReserveShelfSlot(std::int32_t gw, std::int32_t gh);
    void BlitPremultipliedCoverage(std::int32_t dst_x, std::int32_t dst_y, std::int32_t gw,
                                   std::int32_t gh,
                                   const std::vector<std::uint8_t>& coverage) noexcept;

    std::int32_t m_width = kInitialAtlasSize;
    std::int32_t m_height = kInitialAtlasSize;
    std::int32_t m_cursor_x = kAtlasGlyphPad;
    std::int32_t m_cursor_y = kAtlasGlyphPad;
    std::int32_t m_shelf_height = 0;
    int m_version = 1;
    std::vector<std::uint8_t> m_rgba;
    ankerl::unordered_dense::map<GlyphKey, PackedGlyph, GlyphKeyHash> m_glyphs;
    ankerl::unordered_dense::map<Rml::RenderManager*, RenderManagerSlot> m_render_textures;
};

class RmlSystemBackend final : public Rml::SystemInterface
{
public:
    void SetElapsed(double elapsed) noexcept { m_elapsed = elapsed; }

    void Reset() noexcept { m_elapsed = 0.0; }

    double GetElapsedTime() override;
    void JoinPath(Rml::String& translated_path, const Rml::String& document_path,
                  const Rml::String& path) override;
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;

private:
    double m_elapsed = 0.0;
};

class RmlRenderBackend final : public Rml::RenderInterface
{
public:
    void SetTextureBridge(GameUiTextureBridge* bridge) noexcept { m_texture_bridge = bridge; }

    void BeginFrame(OverlayFrameOutput& out_frame) noexcept;
    void EndFrame(std::int32_t viewport_w, std::int32_t viewport_h,
                  std::uint64_t content_generation);
    void Reset();

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;

    Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String&) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                       Rml::Vector2i source_dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;

    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;
    void SetTransform(const Rml::Matrix4f* transform) override;

private:
    void CollectReferencedTextures(OverlayFrameOutput& out_frame) const;

    OverlayFrameOutput* m_frame = nullptr;
    GameUiTextureBridge* m_texture_bridge = nullptr;
    OverlayScissorRect m_scissor{};
    bool m_has_transform = false;
    Rml::Matrix4f m_transform = Rml::Matrix4f::Identity();
    std::uint64_t m_next_geometry_id = 1U;
    std::uint64_t m_next_texture_id = 1U;
    std::uint64_t m_next_texture_revision = 1U;
    ankerl::unordered_dense::map<std::uint64_t, StoredGeometry> m_geometries;
    ankerl::unordered_dense::map<std::uint64_t, StoredTexture> m_textures;
    mutable ankerl::unordered_dense::set<std::uint64_t> m_seen_textures;
};

class RmlFontBackend final : public Rml::FontEngineInterface
{
public:
    struct FontSource
    {
        std::uint32_t source_id = 0U;
        std::string key;
        std::string normalized_family;
        std::uint8_t style = kFontStyleNormal;
        std::uint16_t weight = kFontWeightRegular;
        std::vector<std::uint8_t> bytes;
        stbtt_fontinfo font_info{};
    };

    struct BitmapFallbackSource
    {
        std::uint32_t source_id = 0U;
        std::string key;
        core::i18n::BitmapFont font;
    };

    struct FaceRecord
    {
        std::uint32_t source_id = 0U;
        std::string normalized_family;
        std::uint8_t style = kFontStyleNormal;
        std::uint16_t weight = kFontWeightRegular;
        std::int32_t size_px = kDefaultFontSizePx;
        float scale = 1.0F;
        stbtt_fontinfo font_info{};
        Rml::FontMetrics metrics{};
        const FontSource* original = nullptr;
        bool loaded_font = false;
    };

    void SetFileLoader(OverlayFileLoader loader) noexcept { m_file_loader = loader; }

    bool RegisterFontMemory(std::span<const std::uint8_t> bytes, std::string_view key,
                            std::string_view family, Rml::Style::FontStyle style,
                            Rml::Style::FontWeight weight, bool fallback_face = false);
    bool RegisterBitmapFontHex(std::string_view hex_data, std::string_view key = "custom-hex");
    void SetLocalizationFonts(std::span<const std::uint8_t> regular_ttf,
                              std::span<const std::uint8_t> bold_ttf,
                              std::vector<core::i18n::BitmapFont> bitmap_fonts);

    bool LoadFontFace(const Rml::String& file_name, int, bool fallback_face,
                      Rml::Style::FontWeight weight) override;
    Rml::FontFaceHandle GetFontFaceHandle(const Rml::String& family, Rml::Style::FontStyle style,
                                          Rml::Style::FontWeight weight, int size) override;
    const Rml::FontMetrics& GetFontMetrics(Rml::FontFaceHandle handle) override;
    int GetStringWidth(Rml::FontFaceHandle handle, Rml::StringView string,
                       const Rml::TextShapingContext&, Rml::Character) override;
    int GenerateString(Rml::RenderManager& render_manager, Rml::FontFaceHandle face_handle,
                       Rml::FontEffectsHandle, Rml::StringView string, Rml::Vector2f position,
                       Rml::ColourbPremultiplied colour, float, const Rml::TextShapingContext&,
                       Rml::TexturedMeshList& mesh_list) override;
    int GetVersion(Rml::FontFaceHandle) override;
    void ReleaseFontResources() override;

    void PurgeRetiredTextures(Rml::RenderManager& render_manager) noexcept;
    void Reset();
    [[nodiscard]] std::int32_t MeasureUtf8(std::string_view text, std::int32_t size_px);

    [[nodiscard]] std::uint32_t FontRevision() const noexcept { return m_font_revision; }

private:
    enum class ResolvedGlyphKind : std::uint8_t
    {
        Outline,
        BitmapHex,
        StrokeFallback,
    };

    struct ResolvedGlyph
    {
        ResolvedGlyphKind kind = ResolvedGlyphKind::StrokeFallback;
        std::uint32_t source_id = 0U;
        const stbtt_fontinfo* outline_info = nullptr;
        float outline_scale = 1.0F;
        std::uint32_t glyph_id = 0U;
        const core::i18n::BitmapGlyph* bitmap_glyph = nullptr;
    };

    [[nodiscard]] ResolvedGlyph ResolveCodepoint(const FaceRecord& face,
                                                 char32_t cp) const noexcept;
    [[nodiscard]] int MeasureFaceWidth(const FaceRecord& face,
                                       std::string_view text) const noexcept;
    [[nodiscard]] const FontSource* ResolveFontSource(std::string_view normalized_family,
                                                      std::uint8_t style,
                                                      std::uint16_t weight) const noexcept;
    void ConfigureFaceFont(FaceRecord& rec);
    void RefreshFacesAfterFontChange();
    void AppendGlyphQuad(Rml::Mesh& mesh, const PackedGlyph& glyph, float x0, float y0,
                         Rml::ColourbPremultiplied colour) const;
    [[nodiscard]] std::int32_t EmitStackedGlyphQuads(const FaceRecord& face, std::string_view text,
                                                     Rml::Vector2f position,
                                                     Rml::ColourbPremultiplied colour,
                                                     Rml::Mesh& mesh);

    OverlayFileLoader m_file_loader{};
    std::vector<std::unique_ptr<FontSource>> m_registered_fonts;
    std::unique_ptr<FontSource> m_regular_override;
    std::unique_ptr<FontSource> m_bold_override;
    std::vector<std::unique_ptr<FontSource>> m_fallback_fonts;
    std::vector<BitmapFallbackSource> m_bitmap_fallbacks;
    std::uint64_t m_next_face_handle = 1U;
    std::uint32_t m_next_source_id = 1U;
    std::uint32_t m_font_revision = 1U;
    ankerl::unordered_dense::map<Rml::FontFaceHandle, FaceRecord> m_faces;
    ankerl::unordered_dense::map<FaceKey, Rml::FontFaceHandle, FaceKeyHash> m_face_lookup;
    RmlGlyphAtlas m_atlas{};
    Rml::FontMetrics m_default_metrics{
        .size = kDefaultFontSizePx,
        .ascent = static_cast<float>(kDefaultFontSizePx) * kFontAscentRatio,
        .descent = static_cast<float>(kDefaultFontSizePx) * kFontDescentRatio,
        .line_spacing = static_cast<float>(kDefaultFontSizePx) * kFontLineSpacingRatio,
        .x_height = static_cast<float>(kDefaultFontSizePx) * kFontXHeightRatio,
        .underline_position = 2.0F,
        .underline_thickness = 1.0F,
        .has_ellipsis = false,
    };
};

class RmlFileBackend final : public Rml::FileInterface
{
public:
    void SetLoader(OverlayFileLoader loader) noexcept { m_loader = loader; }

    void Reset();

    Rml::FileHandle Open(const Rml::String& path) override;
    void Close(Rml::FileHandle file) override;
    std::size_t Read(void* buffer, std::size_t size, Rml::FileHandle file) override;
    bool Seek(Rml::FileHandle file, long offset, int origin) override;
    std::size_t Tell(Rml::FileHandle file) override;
    std::size_t Length(Rml::FileHandle file) override;

private:
    struct OpenFile
    {
        std::string bytes;
        std::size_t cursor = 0U;
    };

    [[nodiscard]] static std::string NormalizePath(std::string_view raw);
    [[nodiscard]] static bool ReadVirtualFile(std::string_view normalized, std::string& out_bytes);

    OverlayFileLoader m_loader{};
    std::uint64_t m_next_handle = 1U;
    ankerl::unordered_dense::map<Rml::FileHandle, OpenFile> m_open_files;
};

#endif

} // namespace ui::detail
