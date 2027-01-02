#pragma once

#include "engine/ui/toolkit/backend.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

class Localization;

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
    FontAtlas(FontAtlas&&) = delete;
    FontAtlas& operator=(FontAtlas&&) = delete;

    [[nodiscard]] bool Init();

    void Reset() noexcept;

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] bool HasGlyph(char32_t cp, bool bold) const noexcept;

    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold,
                                   FontLayout layout) const;
    [[nodiscard]] std::string FitText(std::string_view text, float size, float max_w, bool bold,
                                      FontLayout layout) const;
    [[nodiscard]] float Kerning(char32_t left, char32_t right, float size, bool bold) const;
    [[nodiscard]] const BakedGlyph* GetGlyph(char32_t cp, float baked_size, bool bold,
                                             FontLayout layout);

    [[nodiscard]] int Width() const noexcept;
    [[nodiscard]] int Height() const noexcept;
    [[nodiscard]] std::uint32_t Generation() const noexcept;
    [[nodiscard]] bool Dirty() const noexcept;
    [[nodiscard]] AtlasDirtyRect DirtyRect() const noexcept;
    void ClearDirty() noexcept;

    [[nodiscard]] Vec2 WhiteUv() const noexcept;
    [[nodiscard]] CPUTextureView TextureView() const noexcept;
    [[nodiscard]] const std::vector<std::uint8_t>& Pixels() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> RegularTtfBytes() const noexcept;
    [[nodiscard]] bool UsingCustomRegularFont() const noexcept;
    [[nodiscard]] bool UsingCustomBoldFont() const noexcept;

    [[nodiscard]] static bool ValidateOutlineFont(std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] static float QuantizeSize(float size) noexcept;
    [[nodiscard]] static std::span<const std::uint8_t> EmbeddedModernRegularTtf() noexcept;
    [[nodiscard]] static std::span<const std::uint8_t> EmbeddedModernBoldTtf() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace ui
