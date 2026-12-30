#include "games/bof3/text/text_layout.h"

#include <algorithm>
#include <cstdint>

namespace bof3
{
namespace
{

TextBoxBounds ClampToViewport(TextBoxBounds bounds, int viewport_width) noexcept
{
    const int safe_viewport = std::max(0, viewport_width);
    bounds.right = std::clamp(bounds.right, 0, safe_viewport);
    bounds.left = std::clamp(bounds.left, 0, bounds.right);
    bounds.max_rows = std::max(1, bounds.max_rows);
    return bounds;
}

TextBoxBounds MakeDialogueBounds(int viewport_width) noexcept
{
    const int left = viewport_width >= (TextBoxMetrics::kDialogueLeftMargin * 2)
                         ? TextBoxMetrics::kDialogueLeftMargin
                         : 0;
    const int right = std::min(viewport_width, left + TextBoxMetrics::kDialogueRowWidth);
    return ClampToViewport(
        TextBoxBounds{
            .left = left,
            .right = right,
            .max_rows = TextBoxMetrics::kDialogueMaxRows,
            .cell_width = TextBoxMetrics::kNormalCellWidth,
            .line_height = TextBoxMetrics::kDialogueLineHeight,
        },
        viewport_width);
}

TextBoxBounds MakePanelBounds(int viewport_width, int margin, int max_rows, int cell_width,
                              int line_height) noexcept
{
    const int effective_margin = viewport_width > (margin * 2) ? margin : 0;
    return ClampToViewport(
        TextBoxBounds{
            .left = effective_margin,
            .right = viewport_width - effective_margin,
            .max_rows = max_rows,
            .cell_width = cell_width,
            .line_height = line_height,
        },
        viewport_width);
}

} // namespace

TextBoxMetrics::TextBoxMetrics(int viewport_width) noexcept
    : m_viewport_width(std::max(0, viewport_width))
{
}

void TextBoxMetrics::SetViewportWidth(int viewport_width) noexcept
{
    m_viewport_width = std::max(0, viewport_width);
}

void TextBoxMetrics::SetActiveBox(int left, int width, int max_rows) noexcept
{
    const int safe_left = std::max(0, left);
    const int safe_width = std::max(0, width);
    m_active_box = ClampToViewport(
        TextBoxBounds{
            .left = safe_left,
            .right = safe_left + safe_width,
            .max_rows = max_rows,
            .cell_width = kNormalCellWidth,
            .line_height = kDialogueLineHeight,
        },
        m_viewport_width);
    m_has_active_box = true;
}

void TextBoxMetrics::ClearActiveBox() noexcept
{
    m_has_active_box = false;
    m_active_box = {};
}

TextBoxBounds TextBoxMetrics::BoundsFor(int y, int style, int family) const noexcept
{
    if (m_has_active_box)
    {
        return ClampToViewport(m_active_box, m_viewport_width);
    }

    const auto text_style = static_cast<TextStyle>(style);
    const auto text_family = static_cast<TextFamily>(family);

    switch (text_style)
    {
    case TextStyle::Animated:
        return MakeDialogueBounds(m_viewport_width);
    case TextStyle::Number:
        return MakePanelBounds(m_viewport_width, 0, 1, kNumberCellWidth, kNumberLineHeight);
    case TextStyle::Small:
    case TextStyle::SmallAlt:
    case TextStyle::Glyph:
        return MakePanelBounds(m_viewport_width, kSmallMargin, 6, kNormalCellWidth,
                               kSmallLineHeight);
    case TextStyle::Ascii:
        return MakePanelBounds(m_viewport_width, kSmallMargin, 6, kNormalCellWidth,
                               kAsciiLineHeight);
    case TextStyle::Normal:
        break;
    }

    if (text_family == TextFamily::Dialogue)
    {
        return MakeDialogueBounds(m_viewport_width);
    }
    if (text_family == TextFamily::Unknown && y >= kDialogueBandTopY)
    {
        return MakeDialogueBounds(m_viewport_width);
    }
    return MakePanelBounds(m_viewport_width, kPanelMargin, 4, kNormalCellWidth, kNormalLineHeight);
}

int TextBoxMetrics::RightEdge(int y, int style, int family) const noexcept
{
    return BoundsFor(y, style, family).right;
}

bool TextBoxMetrics::FitsSingleRow(int pixel_width, int y, int style, int family) const noexcept
{
    if (pixel_width <= 0)
    {
        return true;
    }
    const TextBoxBounds bounds = BoundsFor(y, style, family);
    return pixel_width <= bounds.RowWidth();
}

bool TextBoxMetrics::FitsBox(int pixel_width, int y, int style, int family) const noexcept
{
    if (pixel_width <= 0)
    {
        return true;
    }
    const TextBoxBounds bounds = BoundsFor(y, style, family);
    const std::int64_t capacity =
        static_cast<std::int64_t>(bounds.RowWidth()) * static_cast<std::int64_t>(bounds.max_rows);
    return static_cast<std::int64_t>(pixel_width) <= capacity;
}

} // namespace bof3
