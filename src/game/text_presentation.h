#pragma once

#include "sdk/runtime/text_output.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bof3
{

struct TextCell;

struct TextFramePage
{
    static constexpr int kCell = 8;
    static constexpr int kExtent = 256;
    static constexpr int kColumns = kExtent / kCell;
    using Tile = std::array<std::uint8_t, kCell>;
    std::array<Tile, kColumns * kColumns> tiles{};
};

struct TextWindowFrames
{
    TextFramePage panels;
    TextFramePage windows;
};

struct TextFrameSprite
{
    enum class Source : std::uint8_t
    {
        Panel,
        Window,
        WindowTile
    };

    runtime::TextRect bounds;
    int u;
    int v;
    Source source;
};

struct TextNameRows
{
    const volatile void* base = nullptr;
    std::size_t count = 0;
    std::size_t stride = 0;
    std::size_t width = 0;
    int group = -1;
};

using TextNameSource = TextNameRows (*)(std::string_view table);

struct TextRequest
{
    int family;
    int group;
    int slot;
    int area;
};

struct TextPosition
{
    int x;
    int y;
    int glyph;
    int style;
    int palette;
    int layer;
};

class TextPresentation
{
public:
    virtual ~TextPresentation() = default;
    virtual void Observe(const std::uint8_t* source, TextRequest request) = 0;
    [[nodiscard]] virtual const TextCell* CellAt(const std::uint8_t* source) const = 0;
    [[nodiscard]] virtual int Right(int y, int style) const = 0;

    virtual bool DrawGlyph(TextPosition) { return false; }

    virtual bool Draw(const TextCell& cell, TextPosition position) = 0;
    virtual void CoverWindow(runtime::TextRect bounds, std::uint8_t flags) = 0;
    virtual void CoverFrame(TextFrameSprite sprite) = 0;
};

} // namespace bof3
