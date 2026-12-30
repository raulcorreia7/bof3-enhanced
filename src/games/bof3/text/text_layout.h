#pragma once

namespace bof3
{

enum class TextStyle : int
{
    Normal = 0,
    Number = 1,
    Small = 2,
    SmallAlt = 3,
    Ascii = 4,
    Glyph = 5,
    Animated = 6,
};

enum class TextFamily : int
{
    Unknown = -1,
    Dialogue = 0,
    Shared = 1,
    Link = 2,
    Fixed = 3,
};

struct TextBoxBounds
{
    int left = 0;
    int right = 320;
    int max_rows = 3;
    int cell_width = 8;
    int line_height = 12;

    [[nodiscard]] constexpr int RowWidth() const noexcept { return right - left; }
};

class TextBoxMetrics
{
public:
    static constexpr int kViewportWidth = 320;
    static constexpr int kViewportHeight = 240;
    static constexpr int kDialogueRowWidth = 192;
    static constexpr int kDialogueMaxRows = 3;
    static constexpr int kDialogueLeftMargin = 24;
    static constexpr int kDialogueBandTopY = 152;
    static constexpr int kPanelMargin = 16;
    static constexpr int kSmallMargin = 8;
    static constexpr int kNormalCellWidth = 8;
    static constexpr int kNormalLineHeight = 12;
    static constexpr int kDialogueLineHeight = 14;
    static constexpr int kSmallLineHeight = 9;
    static constexpr int kAsciiLineHeight = 8;
    static constexpr int kNumberCellWidth = 12;
    static constexpr int kNumberLineHeight = 12;

    explicit TextBoxMetrics(int viewport_width = kViewportWidth) noexcept;

    [[nodiscard]] int ViewportWidth() const noexcept { return m_viewport_width; }

    void SetViewportWidth(int viewport_width) noexcept;

    void SetActiveBox(int left, int width, int max_rows = kDialogueMaxRows) noexcept;
    void ClearActiveBox() noexcept;

    [[nodiscard]] bool HasActiveBox() const noexcept { return m_has_active_box; }

    [[nodiscard]] TextBoxBounds
    BoundsFor(int y, int style, int family = static_cast<int>(TextFamily::Unknown)) const noexcept;
    [[nodiscard]] int RightEdge(int y, int style,
                                int family = static_cast<int>(TextFamily::Unknown)) const noexcept;

    [[nodiscard]] bool
    FitsSingleRow(int pixel_width, int y, int style,
                  int family = static_cast<int>(TextFamily::Unknown)) const noexcept;
    [[nodiscard]] bool FitsBox(int pixel_width, int y, int style,
                               int family = static_cast<int>(TextFamily::Unknown)) const noexcept;

private:
    int m_viewport_width = kViewportWidth;
    bool m_has_active_box = false;
    TextBoxBounds m_active_box{};
};

} // namespace bof3
