#pragma once

#include "ui/toolkit/backend.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ui
{

class Localization;
struct BitmapGlyph;

enum class FontLayout : std::uint8_t
{
    Default,
    Game,
};

struct BakedGlyph
{
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    float advance_x = 0.0F;
    bool visible = false;
};

struct AtlasDirtyRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    [[nodiscard]] bool Empty() const noexcept { return w <= 0 || h <= 0; }
};

class FontAtlas
{
public:
    explicit FontAtlas(const Localization* localization = nullptr);
    ~FontAtlas();

    FontAtlas(const FontAtlas&) = delete;
    FontAtlas& operator=(const FontAtlas&) = delete;
    FontAtlas(FontAtlas&&) noexcept;
    FontAtlas& operator=(FontAtlas&&) noexcept;

    [[nodiscard]] bool Init();

    void Reset() noexcept;

    [[nodiscard]] bool Ready() const noexcept { return m_ready; }

    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold,
                                   FontLayout layout) const;
    [[nodiscard]] std::string FitText(std::string_view text, float size, float max_w, bool bold,
                                      FontLayout layout) const;
    [[nodiscard]] const BakedGlyph* GetGlyph(char32_t cp, float baked_size, bool bold,
                                             FontLayout layout);

    [[nodiscard]] int Width() const noexcept { return m_width; }

    [[nodiscard]] int Height() const noexcept { return m_height; }

    [[nodiscard]] std::uint32_t Generation() const noexcept { return m_generation; }

    [[nodiscard]] bool Dirty() const noexcept { return m_dirty; }

    [[nodiscard]] AtlasDirtyRect DirtyRect() const noexcept
    {
        if (!m_dirty || m_dirty_x1 <= m_dirty_x0 || m_dirty_y1 <= m_dirty_y0)
        {
            return {};
        }
        return {m_dirty_x0, m_dirty_y0, m_dirty_x1 - m_dirty_x0, m_dirty_y1 - m_dirty_y0};
    }

    void ClearDirty() noexcept
    {
        m_dirty = false;
        m_dirty_x0 = 0;
        m_dirty_y0 = 0;
        m_dirty_x1 = 0;
        m_dirty_y1 = 0;
    }

    [[nodiscard]] Vec2 WhiteUv() const noexcept
    {
        constexpr float kHalf = 0.5F;
        return {kHalf / static_cast<float>(m_width), kHalf / static_cast<float>(m_height)};
    }

    [[nodiscard]] CPUTextureView TextureView() const noexcept
    {
        return {m_pixels.data(), m_width, m_height, false};
    }

    [[nodiscard]] const std::vector<std::uint8_t>& Pixels() const noexcept { return m_pixels; }

    [[nodiscard]] std::span<const std::uint8_t> RegularTtfBytes() const noexcept
    {
        return m_regular_ttf;
    }

    [[nodiscard]] bool UsingCustomRegularFont() const noexcept { return m_custom_regular; }

    [[nodiscard]] bool UsingCustomBoldFont() const noexcept { return m_custom_bold; }

    [[nodiscard]] static bool ValidateOutlineFont(std::span<const std::uint8_t> bytes) noexcept;

    [[nodiscard]] static float QuantizeSize(float size) noexcept;

private:
    struct StbState;

    struct GlyphSource
    {
        const void* font = nullptr;
        const BitmapGlyph* bitmap = nullptr;
        int index = 0;
        bool icon = false;
    };

    struct FaceKey
    {
        int size_px = 0;
        bool bold = false;
        FontLayout layout = FontLayout::Default;

        bool operator==(const FaceKey& other) const noexcept = default;
    };

    struct FaceKeyHash
    {
        std::size_t operator()(const FaceKey& k) const noexcept
        {
            return (static_cast<std::size_t>(k.size_px) << 2U) | (k.bold ? 2U : 0U) |
                   static_cast<std::size_t>(k.layout);
        }
    };

    struct OutlineMetrics
    {
        Vec2 scale{};
        float baseline = 0.0F;
    };

    struct FaceMetrics
    {
        float size_px = 0.0F;
        OutlineMetrics base{};
        OutlineMetrics icons{};
    };

    struct BakedFace
    {
        static constexpr std::size_t kAsciiCacheSize = 128U;

        FaceMetrics metrics{};
        std::unordered_map<char32_t, BakedGlyph> glyphs;
        std::unordered_map<char32_t, float> advances;
        std::array<std::uint8_t, kAsciiCacheSize> ascii_glyph_valid{};
        std::array<BakedGlyph, kAsciiCacheSize> ascii_glyphs{};
        std::array<std::uint8_t, kAsciiCacheSize> ascii_adv_valid{};
        std::array<float, kAsciiCacheSize> ascii_advances{};
    };

    [[nodiscard]] GlyphSource PickGlyphSource(char32_t cp, bool bold) const noexcept;
    [[nodiscard]] GlyphSource ResolveGlyphSource(char32_t cp, bool bold) const noexcept;
    [[nodiscard]] OutlineMetrics BaseOutlineMetrics(float size, bool bold,
                                                    FontLayout layout) const noexcept;
    [[nodiscard]] FaceMetrics MakeFaceMetrics(float size, bool bold,
                                              FontLayout layout) const noexcept;
    [[nodiscard]] static float GlyphAdvance(const GlyphSource& source,
                                            const FaceMetrics& face) noexcept;
    [[nodiscard]] float CachedAdvance(BakedFace& face, char32_t cp, bool bold) const;
    BakedFace& GetOrCreateFace(float baked_size, bool bold, FontLayout layout) const;
    void MarkDirtyRect(int x, int y, int w, int h) noexcept;
    bool PackRect(int w, int h, int& out_x, int& out_y);
    bool GrowAtlasHeight();
    void BlitAlphaToAtlas(int dst_x, int dst_y, int w, int h, const std::uint8_t* alpha);
    void BakeGlyphBitmap(const void* info, int glyph_idx, const FaceMetrics& face, bool is_icon,
                         BakedGlyph& g);
    void BakeBitmapGlyph(const BitmapGlyph& bitmap, float size, BakedGlyph& g);
    void SetGlyphUvs(int x, int y, int width, int height, BakedGlyph& g) const noexcept;
    void InitWhiteBlock();

    std::vector<std::uint8_t> m_regular_ttf;
    std::vector<std::uint8_t> m_semibold_ttf;
    std::vector<std::uint8_t> m_icons_ttf;
    std::unique_ptr<StbState> m_stb;
    const Localization* m_localization = nullptr;

    int m_width = 0;
    int m_height = 0;
    int m_band_y = 0;
    std::vector<std::uint8_t> m_pixels;
    mutable std::unordered_map<FaceKey, BakedFace, FaceKeyHash> m_faces;
    std::uint32_t m_generation = 0U;
    int m_dirty_x0 = 0;
    int m_dirty_y0 = 0;
    int m_dirty_x1 = 0;
    int m_dirty_y1 = 0;
    bool m_dirty = false;
    bool m_ready = false;
    bool m_custom_regular = false;
    bool m_custom_bold = false;
};

} // namespace ui
