#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bof3
{

struct TextCell;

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
};

} // namespace bof3
