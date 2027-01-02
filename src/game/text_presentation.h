#pragma once

#include <cstdint>

namespace bof3
{

struct TextCell;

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
    [[nodiscard]] virtual const TextCell* Find(const std::uint8_t* source, int style) const = 0;
    [[nodiscard]] virtual int Right(int y, int style) const = 0;

    virtual bool DrawGlyph(TextPosition) { return false; }

    virtual bool Draw(const TextCell& cell, TextPosition position) = 0;
};

} // namespace bof3
