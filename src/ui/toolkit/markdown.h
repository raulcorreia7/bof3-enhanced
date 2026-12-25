#pragma once

#include "base/math/geometry.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/theme.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

class UITextureBank;

enum class MdBlockKind : std::uint8_t
{
    Heading = 0,
    Paragraph,
    CodeBlock,
    BlockQuote,
    ListItem,
    Table,
    ThematicBreak,
};

enum class MdAlign : std::uint8_t
{
    Default = 0,
    Left,
    Center,
    Right,
};

enum class MdCallout : std::uint8_t
{
    None = 0,
    Summary,
    Tip,
    Warning,
};

inline constexpr std::uint16_t kMdSpanStrong = 1U << 0U;
inline constexpr std::uint16_t kMdSpanEmphasis = 1U << 1U;
inline constexpr std::uint16_t kMdSpanStrike = 1U << 2U;
inline constexpr std::uint16_t kMdSpanCode = 1U << 3U;
inline constexpr std::uint16_t kMdSpanLink = 1U << 4U;
inline constexpr std::uint16_t kMdSpanImage = 1U << 5U;
inline constexpr std::uint16_t kMdSpanHardBreak = 1U << 6U;

struct MdInlineSpan
{
    std::uint32_t text_offset = 0U;
    std::uint32_t text_len = 0U;
    std::uint32_t url_offset = 0U;
    std::uint32_t url_len = 0U;
    std::uint16_t flags = 0U;
};

struct MdTableCell
{
    std::uint32_t span_start = 0U;
    std::uint32_t span_count = 0U;
    MdAlign align = MdAlign::Default;
    bool is_header = false;
};

struct MdTableData
{
    std::uint32_t col_count = 0U;
    std::vector<MdAlign> col_align;
    std::vector<std::uint32_t> row_cell_starts;
    std::vector<MdTableCell> cells;

    [[nodiscard]] std::uint32_t RowCount() const noexcept
    {
        return static_cast<std::uint32_t>(row_cell_starts.size());
    }
};

struct MdBlock
{
    MdBlockKind kind = MdBlockKind::Paragraph;
    std::uint8_t heading_level = 0U;
    std::uint8_t depth = 0U;
    bool ordered = false;
    bool is_task = false;
    bool task_checked = false;
    std::uint32_t list_index = 0U;
    std::uint32_t span_start = 0U;
    std::uint32_t span_count = 0U;
    std::uint32_t lang_offset = 0U;
    std::uint32_t lang_len = 0U;
    std::uint32_t table_index = 0U;
    MdCallout callout = MdCallout::None;
};

struct MarkdownDocument
{
    std::string text_pool;
    std::vector<MdInlineSpan> spans;
    std::vector<MdBlock> blocks;
    std::vector<MdTableData> tables;
    std::uint64_t source_hash = 0U;

    [[nodiscard]] std::string_view SpanText(const MdInlineSpan& s) const noexcept;
    [[nodiscard]] std::string_view SpanURL(const MdInlineSpan& s) const noexcept;
    [[nodiscard]] std::string_view BlockLang(const MdBlock& b) const noexcept;
    [[nodiscard]] std::string BlockPlainText(std::uint32_t block_index) const;

    [[nodiscard]] bool Empty() const noexcept { return blocks.empty(); }
};

[[nodiscard]] MarkdownDocument ParseMarkdown(std::string_view utf8);

enum class MdRunKind : std::uint8_t
{
    Text = 0,
    CodePill,
    CodeBlockBg,
    QuoteRail,
    CalloutBg,
    HeadingBg,
    HeadingRule,
    ThematicBreak,
    TaskBox,
    ListMarker,
    TableRowBg,
    TableRule,
    Image,
};

struct MdLayoutRun
{
    MdRunKind kind = MdRunKind::Text;
    float x = 0.0F;
    float y_offset = 0.0F;
    float w = 0.0F;
    float h = 0.0F;
    float font_px = 0.0F;
    std::uint16_t flags = 0U;
    bool checked = false;
    bool header = false;
    bool striped = false;
    std::uint8_t heading_level = 0U;
    MdCallout callout = MdCallout::None;
    std::uint32_t text_offset = 0U;
    std::uint32_t text_len = 0U;
    std::uint32_t url_offset = 0U;
    std::uint32_t url_len = 0U;
};

struct MdLayoutLine
{
    float y = 0.0F;
    float height = 0.0F;
    std::uint32_t block_index = 0U;
    std::uint32_t run_start = 0U;
    std::uint32_t run_count = 0U;
    std::uint32_t plain_offset = 0U;
    std::uint32_t plain_len = 0U;
};

struct MarkdownLayout
{
    std::string text_pool;
    std::vector<MdLayoutRun> runs;
    std::vector<MdLayoutLine> lines;
    float total_height = 0.0F;
    float wrap_width = 0.0F;
    float base_font_px = 0.0F;
    std::uint64_t source_hash = 0U;

    [[nodiscard]] std::string_view RunText(const MdLayoutRun& r) const noexcept;
    [[nodiscard]] std::string_view RunURL(const MdLayoutRun& r) const noexcept;
    [[nodiscard]] std::string_view LinePlainText(const MdLayoutLine& line) const noexcept;
};

struct MarkdownLayoutKey
{
    std::uint64_t content_hash = 0U;
    int wrap_width_q = 0;
    int font_px_q = 0;
    std::uint64_t theme_signature = 0U;

    [[nodiscard]] bool operator==(const MarkdownLayoutKey&) const noexcept = default;
};

[[nodiscard]] std::uint64_t ComputeMarkdownThemeSignature(const ui::UITheme& theme) noexcept;

class MarkdownLayoutCache
{
public:
    MarkdownLayoutCache() = default;

    const MarkdownLayout& EnsureLayout(std::string_view markdown_utf8, float wrap_width,
                                       float base_font_px, const ui::Canvas& canvas,
                                       const ui::UITheme& theme);

    const MarkdownLayout& EnsureLayoutForDocument(const MarkdownDocument& doc, float wrap_width,
                                                  float base_font_px, const ui::Canvas& canvas,
                                                  const ui::UITheme& theme);

    void Clear();

    [[nodiscard]] const MarkdownDocument& Document() const noexcept { return m_doc; }

    [[nodiscard]] const MarkdownLayout& Layout() const noexcept { return m_layout; }

    [[nodiscard]] std::uint64_t ParseCount() const noexcept { return m_parse_count; }

    [[nodiscard]] std::uint64_t LayoutBuildCount() const noexcept { return m_layout_builds; }

private:
    MarkdownDocument m_doc;
    MarkdownLayout m_layout;
    MarkdownLayoutKey m_key{};
    bool m_has_doc = false;
    bool m_has_layout = false;
    std::uint64_t m_parse_count = 0U;
    std::uint64_t m_layout_builds = 0U;
};

[[nodiscard]] std::vector<int> FindMarkdownMatches(const MarkdownLayout& layout,
                                                   std::string_view query);

void DrawMarkdown(const ui::Canvas& canvas, const core::Rect& area, float scroll_y,
                  const MarkdownLayout& layout, const ui::UITheme& theme,
                  const UITextureBank* textures = nullptr, std::string_view search_query = {},
                  int active_match_line = -1);

static_assert(sizeof(MdBlockKind) == 1U);
static_assert(sizeof(MdAlign) == 1U);
static_assert(sizeof(MdCallout) == 1U);
static_assert(sizeof(MdRunKind) == 1U);
static_assert(sizeof(MdInlineSpan) == 20U);

} // namespace ui
