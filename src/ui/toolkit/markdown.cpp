#include "ui/toolkit/markdown.h"

#include "base/math/geometry.h"
#include "base/math/hash.h"
#include "base/math/math.h"
#include "base/text/strings.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <md4c.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{

constexpr float kMarkdownHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kMinBaseFontPx = 8.0F;
constexpr float kMinCodeFontPx = 9.0F;
constexpr float kMinCellFontPx = 10.0F;
constexpr float kMinWrapWidthPx = 40.0F;
constexpr float kMinContentLineWPx = 24.0F;
constexpr float kMinCellWidthPx = 12.0F;
constexpr float kMinPillHeightPx = 10.0F;
constexpr float kFontKeyScale = 10.0F;
constexpr std::size_t kMaxListDepth = 8U;
constexpr unsigned kMaxHeadingLevel = 6U;

constexpr float kHeadingScale1 = 1.55F;
constexpr float kHeadingScale2 = 1.32F;
constexpr float kHeadingScale3 = 1.15F;
constexpr float kHeadingScale4 = 1.04F;
constexpr float kHeadingLineMul = 1.30F;
constexpr float kLineHeightMul = 1.42F;
constexpr float kCodeFontScale = 0.90F;
constexpr float kCodeLineMul = 1.32F;
constexpr float kCodeLangScale = 0.85F;
constexpr float kTableFontScale = 0.92F;
constexpr float kTableLineMul = 1.40F;
constexpr float kParagraphGapEm = 0.55F;
constexpr float kHeadingGapTopEm = 0.65F;
constexpr float kHeadingGapBottomEm = 0.35F;
constexpr float kListItemGapEm = 0.18F;
constexpr float kIndentPerLevelEm = 1.35F;
constexpr float kListGutterEm = 1.45F;
constexpr float kRuleHeightEm = 0.90F;
constexpr float kRuleOffsetEm = 0.45F;
constexpr float kCodePadX = 10.0F;
constexpr float kCodePadY = 6.0F;
constexpr float kQuotePadLeft = 14.0F;
constexpr float kQuoteRailW = 3.0F;
constexpr float kQuoteRailInset = 2.0F;
constexpr float kTableCellPadX = 8.0F;
constexpr float kTableCellPadY = 4.0F;
constexpr float kHeadingRuleLineH = 6.0F;
constexpr float kHeadingRuleYOff = 2.0F;
constexpr float kHeadingRuleH1 = 2.0F;
constexpr float kHeadingRuleH2 = 1.0F;
constexpr float kTableRuleHHeader = 1.5F;
constexpr float kTableRuleHBody = 1.0F;
constexpr float kThematicRuleH = 1.5F;
constexpr float kImageMaxHeightPx = 180.0F;
constexpr float kImageFallbackH = 44.0F;
constexpr float kImageMinW = 40.0F;
constexpr float kImageTextPadX = 8.0F;
constexpr float kCodePillPadX = 4.0F;
constexpr float kCodePillTrimY = 3.0F;
constexpr float kTaskBoxMinPx = 10.0F;
constexpr float kTaskBoxScale = 0.85F;
constexpr float kTaskBoxRadius = 2.5F;
constexpr float kTaskBorderW = 1.5F;
constexpr float kStrikeYFrac = 0.58F;
constexpr float kStrikeThick = 1.25F;
constexpr float kCheckStrokeW = 2.0F;
constexpr float kCheckX0 = 0.22F;
constexpr float kCheckY0 = 0.52F;
constexpr float kCheckX1 = 0.44F;
constexpr float kCheckY1 = 0.74F;
constexpr float kCheckX2 = 0.78F;
constexpr float kCheckY2 = 0.28F;
constexpr float kCodeBgRadius = 2.0F;
constexpr float kQuoteRailRadius = 1.5F;
constexpr float kMatchPadX = 2.0F;
constexpr float kMatchRadius = 2.0F;

constexpr float kCodeBgAlpha = 0.96F;
constexpr float kQuoteRailAlpha = 0.92F;
constexpr float kH1RuleAlpha = 0.65F;
constexpr float kH2RuleAlpha = 0.75F;
constexpr float kHrAlpha = 0.85F;
constexpr float kTableHeaderAlpha = 0.24F;
constexpr float kTableStripeAlpha = 0.65F;
constexpr float kTableHeaderRuleAlpha = 0.65F;
constexpr float kTableBodyRuleAlpha = 0.45F;
constexpr float kCalloutBgAlpha = 0.12F;
constexpr float kHeadingBgAlpha = 0.12F;
constexpr float kHeadingBgRadius = 3.0F;
constexpr float kHeadingBgPadX = 6.0F;
constexpr float kHeadingBgPadY = 2.0F;
constexpr std::uint8_t kHeadingLevelH2 = 2U;
constexpr std::uint8_t kHeadingLevelH3 = 3U;
constexpr float kTaskFillAlpha = 0.95F;
constexpr float kImageBgAlpha = 0.85F;
constexpr float kStrikeAlpha = 0.90F;
constexpr float kMatchActiveAlpha = 0.30F;
constexpr float kMatchPassiveAlpha = 0.14F;

std::uint64_t HashUTF8(std::string_view text) noexcept
{
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    return core::FastHash64(std::span<const std::uint8_t>(ptr, text.size()));
}

std::uint32_t AppendPool(std::string& pool, std::string_view text)
{
    const auto offset = static_cast<std::uint32_t>(pool.size());
    pool.append(text);
    return offset;
}

std::string_view SlicePool(const std::string& pool, std::uint32_t offset,
                           std::uint32_t len) noexcept
{
    if (offset > pool.size() || len > pool.size() - offset)
    {
        return {};
    }
    return std::string_view(pool).substr(offset, len);
}

MdAlign ToMdAlign(MD_ALIGN align) noexcept
{
    switch (align)
    {
    case MD_ALIGN_LEFT:
        return MdAlign::Left;
    case MD_ALIGN_CENTER:
        return MdAlign::Center;
    case MD_ALIGN_RIGHT:
        return MdAlign::Right;
    case MD_ALIGN_DEFAULT:
    default:
        return MdAlign::Default;
    }
}

std::string_view MdAttrView(const MD_ATTRIBUTE& attr) noexcept
{
    if (attr.text == nullptr || attr.size == 0U)
    {
        return {};
    }
    return {attr.text, static_cast<std::size_t>(attr.size)};
}

struct ParseContext
{
    struct ListFrame
    {
        bool ordered = false;
        std::uint32_t next_index = 1U;
    };

    MarkdownDocument* doc = nullptr;
    std::vector<ListFrame> lists;
    int quote_depth = 0;
    int html_depth = 0;
    bool in_table = false;
    bool in_table_head = false;
    bool in_table_cell = false;
    std::uint32_t active_table = 0U;
    MdTableCell active_cell{};
    std::uint16_t span_flags = 0U;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> url_stack;
    std::vector<std::uint16_t> flag_stack;
    std::uint32_t active_block = 0U;
    bool has_active_block = false;
    bool pending_li_block = false;
    MdBlock pending_li{};

    void AppendSpan(std::string_view text, std::uint16_t extra_flags = 0U)
    {
        if (!has_active_block && !in_table_cell)
        {
            return;
        }
        MdInlineSpan sp{};
        sp.text_offset = AppendPool(doc->text_pool, text);
        sp.text_len = static_cast<std::uint32_t>(text.size());
        sp.flags = static_cast<std::uint16_t>(span_flags | extra_flags);
        if (!url_stack.empty())
        {
            sp.url_offset = url_stack.back().first;
            sp.url_len = url_stack.back().second;
        }
        const auto idx = static_cast<std::uint32_t>(doc->spans.size());
        doc->spans.push_back(sp);
        if (in_table_cell)
        {
            active_cell.span_start = active_cell.span_count == 0U ? idx : active_cell.span_start;
            ++active_cell.span_count;
        }
        else if (has_active_block)
        {
            MdBlock& blk = doc->blocks[active_block];
            blk.span_start = blk.span_count == 0U ? idx : blk.span_start;
            ++blk.span_count;
        }
    }

    void StartBlock(MdBlock blk)
    {
        active_block = static_cast<std::uint32_t>(doc->blocks.size());
        doc->blocks.push_back(blk);
        has_active_block = true;
    }

    void FinishBlock() noexcept { has_active_block = false; }

    void FlushPendingListItem()
    {
        if (pending_li_block)
        {
            StartBlock(pending_li);
            pending_li_block = false;
        }
    }
};

void EnterListItem(ParseContext& ctx, const MD_BLOCK_LI_DETAIL* li)
{
    MdBlock blk{};
    blk.kind = MdBlockKind::ListItem;
    blk.depth = static_cast<std::uint8_t>(std::min(ctx.lists.size(), kMaxListDepth));
    if (!ctx.lists.empty())
    {
        blk.ordered = ctx.lists.back().ordered;
        blk.list_index = ctx.lists.back().next_index++;
    }
    if (li != nullptr && li->is_task != 0)
    {
        blk.is_task = true;
        blk.task_checked = (li->task_mark == 'x' || li->task_mark == 'X');
    }
    ctx.pending_li = blk;
    ctx.pending_li_block = true;
}

void EnterParagraph(ParseContext& ctx)
{
    if (ctx.pending_li_block)
    {
        ctx.FlushPendingListItem();
        return;
    }
    if (ctx.has_active_block && ctx.doc->blocks[ctx.active_block].kind == MdBlockKind::ListItem)
    {
        return;
    }
    MdBlock blk{};
    blk.kind = ctx.quote_depth > 0 ? MdBlockKind::BlockQuote : MdBlockKind::Paragraph;
    blk.depth = static_cast<std::uint8_t>(ctx.quote_depth);
    ctx.StartBlock(blk);
}

void EnterCodeBlock(ParseContext& ctx, const MD_BLOCK_CODE_DETAIL* code)
{
    ctx.pending_li_block = false;
    MdBlock blk{};
    blk.kind = MdBlockKind::CodeBlock;
    blk.depth = static_cast<std::uint8_t>(ctx.quote_depth);
    if (code != nullptr)
    {
        const std::string_view lang = core::TrimAscii(MdAttrView(code->lang));
        if (!lang.empty())
        {
            blk.lang_offset = AppendPool(ctx.doc->text_pool, lang);
            blk.lang_len = static_cast<std::uint32_t>(lang.size());
        }
    }
    ctx.StartBlock(blk);
}

void EnterTable(ParseContext& ctx, const MD_BLOCK_TABLE_DETAIL* tbl)
{
    MdTableData data{};
    data.col_count = tbl != nullptr ? tbl->col_count : 0U;
    data.col_align.resize(data.col_count, MdAlign::Default);
    ctx.active_table = static_cast<std::uint32_t>(ctx.doc->tables.size());
    ctx.doc->tables.push_back(std::move(data));
    ctx.in_table = true;
    MdBlock blk{};
    blk.kind = MdBlockKind::Table;
    blk.table_index = ctx.active_table;
    ctx.StartBlock(blk);
    ctx.FinishBlock();
}

void EnterTableCell(ParseContext& ctx, MD_BLOCKTYPE type, const MD_BLOCK_TD_DETAIL* td)
{
    if (!ctx.in_table)
    {
        return;
    }
    ctx.active_cell = MdTableCell{};
    ctx.active_cell.align = td != nullptr ? ToMdAlign(td->align) : MdAlign::Default;
    ctx.active_cell.is_header = (type == MD_BLOCK_TH) || ctx.in_table_head;
    ctx.in_table_cell = true;
}

void DispatchEnterBlockContainer(ParseContext& ctx, MD_BLOCKTYPE type, void* detail)
{
    switch (type)
    {
    case MD_BLOCK_QUOTE:
        ++ctx.quote_depth;
        break;
    case MD_BLOCK_UL:
        ctx.lists.push_back({.ordered = false, .next_index = 1U});
        break;
    case MD_BLOCK_OL:
    {
        const auto* ol = static_cast<const MD_BLOCK_OL_DETAIL*>(detail);
        ctx.lists.push_back({.ordered = true, .next_index = ol != nullptr ? ol->start : 1U});
        break;
    }
    case MD_BLOCK_LI:
        EnterListItem(ctx, static_cast<const MD_BLOCK_LI_DETAIL*>(detail));
        break;
    case MD_BLOCK_TABLE:
        EnterTable(ctx, static_cast<const MD_BLOCK_TABLE_DETAIL*>(detail));
        break;
    case MD_BLOCK_THEAD:
        ctx.in_table_head = true;
        break;
    case MD_BLOCK_TBODY:
        ctx.in_table_head = false;
        break;
    case MD_BLOCK_TR:
        if (ctx.in_table)
        {
            auto& t = ctx.doc->tables[ctx.active_table];
            t.row_cell_starts.push_back(static_cast<std::uint32_t>(t.cells.size()));
        }
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        EnterTableCell(ctx, type, static_cast<const MD_BLOCK_TD_DETAIL*>(detail));
        break;
    default:
        break;
    }
}

void DispatchEnterBlock(ParseContext& ctx, MD_BLOCKTYPE type, void* detail)
{
    switch (type)
    {
    case MD_BLOCK_H:
    {
        ctx.pending_li_block = false;
        const auto* h = static_cast<const MD_BLOCK_H_DETAIL*>(detail);
        const unsigned lvl = h != nullptr ? core::Clamp(h->level, 1U, kMaxHeadingLevel) : 1U;
        ctx.StartBlock({.kind = MdBlockKind::Heading,
                        .heading_level = static_cast<std::uint8_t>(lvl),
                        .depth = static_cast<std::uint8_t>(ctx.quote_depth)});
        return;
    }
    case MD_BLOCK_P:
        EnterParagraph(ctx);
        return;
    case MD_BLOCK_CODE:
        EnterCodeBlock(ctx, static_cast<const MD_BLOCK_CODE_DETAIL*>(detail));
        return;
    case MD_BLOCK_HR:
        ctx.StartBlock({.kind = MdBlockKind::ThematicBreak});
        ctx.FinishBlock();
        return;
    default:
        DispatchEnterBlockContainer(ctx, type, detail);
        return;
    }
}

int OnEnterBlock(MD_BLOCKTYPE type, void* detail, void* userdata)
{
    auto* ctx = static_cast<ParseContext*>(userdata);
    if (type == MD_BLOCK_HTML)
    {
        ++ctx->html_depth;
        return 0;
    }
    if (ctx->html_depth == 0)
    {
        DispatchEnterBlock(*ctx, type, detail);
    }
    return 0;
}

void LeaveTableCell(ParseContext& ctx)
{
    if (!ctx.in_table || !ctx.in_table_cell)
    {
        return;
    }
    auto& tbl = ctx.doc->tables[ctx.active_table];
    const std::uint32_t row_start = tbl.row_cell_starts.empty() ? 0U : tbl.row_cell_starts.back();
    const std::size_t col_idx = tbl.cells.size() - row_start;
    if (col_idx < tbl.col_align.size() && ctx.active_cell.align != MdAlign::Default)
    {
        tbl.col_align[col_idx] = ctx.active_cell.align;
    }
    tbl.cells.push_back(ctx.active_cell);
    ctx.in_table_cell = false;
}

void DispatchLeaveBlock(ParseContext& ctx, MD_BLOCKTYPE type)
{
    switch (type)
    {
    case MD_BLOCK_QUOTE:
        ctx.quote_depth = std::max(0, ctx.quote_depth - 1);
        break;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
        if (!ctx.lists.empty())
        {
            ctx.lists.pop_back();
        }
        break;
    case MD_BLOCK_LI:
        ctx.FlushPendingListItem();
        ctx.FinishBlock();
        break;
    case MD_BLOCK_H:
    case MD_BLOCK_CODE:
        ctx.FinishBlock();
        break;
    case MD_BLOCK_P:
        if (ctx.has_active_block && ctx.doc->blocks[ctx.active_block].kind != MdBlockKind::ListItem)
        {
            ctx.FinishBlock();
        }
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        LeaveTableCell(ctx);
        break;
    case MD_BLOCK_TABLE:
        ctx.in_table = false;
        ctx.in_table_head = false;
        break;
    default:
        break;
    }
}

int OnLeaveBlock(MD_BLOCKTYPE type, void* detail, void* userdata)
{
    (void)detail;
    auto* ctx = static_cast<ParseContext*>(userdata);
    if (type == MD_BLOCK_HTML)
    {
        ctx->html_depth = std::max(0, ctx->html_depth - 1);
        return 0;
    }
    if (ctx->html_depth == 0)
    {
        DispatchLeaveBlock(*ctx, type);
    }
    return 0;
}

void PushSpanURL(ParseContext& ctx, const MD_ATTRIBUTE& attr)
{
    const std::string_view url = MdAttrView(attr);
    const std::uint32_t off = AppendPool(ctx.doc->text_pool, url);
    ctx.url_stack.emplace_back(off, static_cast<std::uint32_t>(url.size()));
}

int OnEnterSpan(MD_SPANTYPE type, void* detail, void* userdata)
{
    auto* ctx = static_cast<ParseContext*>(userdata);
    if (ctx->html_depth > 0)
    {
        return 0;
    }
    ctx->flag_stack.push_back(ctx->span_flags);
    switch (type)
    {
    case MD_SPAN_STRONG:
        ctx->span_flags |= kMdSpanStrong;
        break;
    case MD_SPAN_EM:
        ctx->span_flags |= kMdSpanEmphasis;
        break;
    case MD_SPAN_DEL:
        ctx->span_flags |= kMdSpanStrike;
        break;
    case MD_SPAN_CODE:
        ctx->span_flags |= kMdSpanCode;
        break;
    case MD_SPAN_A:
        ctx->span_flags |= kMdSpanLink;
        if (const auto* a = static_cast<const MD_SPAN_A_DETAIL*>(detail); a != nullptr)
        {
            PushSpanURL(*ctx, a->href);
        }
        break;
    case MD_SPAN_IMG:
        ctx->span_flags |= kMdSpanImage;
        if (const auto* img = static_cast<const MD_SPAN_IMG_DETAIL*>(detail); img != nullptr)
        {
            PushSpanURL(*ctx, img->src);
        }
        break;
    default:
        break;
    }
    return 0;
}

int OnLeaveSpan(MD_SPANTYPE type, void* detail, void* userdata)
{
    (void)detail;
    auto* ctx = static_cast<ParseContext*>(userdata);
    if (ctx->html_depth > 0)
    {
        return 0;
    }
    if ((type == MD_SPAN_A || type == MD_SPAN_IMG) && !ctx->url_stack.empty())
    {
        ctx->url_stack.pop_back();
    }
    if (!ctx->flag_stack.empty())
    {
        ctx->span_flags = ctx->flag_stack.back();
        ctx->flag_stack.pop_back();
    }
    return 0;
}

int OnText(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* userdata)
{
    auto* ctx = static_cast<ParseContext*>(userdata);
    if (ctx->html_depth > 0 || type == MD_TEXT_HTML)
    {
        return 0;
    }
    ctx->FlushPendingListItem();
    if (type == MD_TEXT_BR)
    {
        ctx->AppendSpan("\n", kMdSpanHardBreak);
        return 0;
    }
    if (type == MD_TEXT_SOFTBR)
    {
        ctx->AppendSpan(" ");
        return 0;
    }
    if (type == MD_TEXT_NULLCHAR)
    {
        ctx->AppendSpan("\xEF\xBF\xBD");
        return 0;
    }
    if (text != nullptr && size > 0U)
    {
        ctx->AppendSpan(std::string_view(text, static_cast<std::size_t>(size)));
    }
    return 0;
}

float HeadingFontSize(float base_px, std::uint8_t level) noexcept
{
    switch (level)
    {
    case 1U:
        return base_px * kHeadingScale1;
    case 2U:
        return base_px * kHeadingScale2;
    default:
    {
        constexpr std::uint8_t kHeadingH3 = 3U;
        return level == kHeadingH3 ? (base_px * kHeadingScale3) : (base_px * kHeadingScale4);
    }
    }
}

struct WordPiece
{
    std::string_view text;
    std::string_view url;
    std::uint16_t flags = 0U;
    float font_px = 0.0F;
    bool hard_break = false;
};

bool IsSpaceChar(char ch) noexcept
{
    return ch == ' ' || ch == '\t';
}

void AppendWordSplitPieces(std::string_view raw, std::string_view url, std::uint16_t flags,
                           float font_px, std::vector<WordPiece>& out)
{
    std::size_t pos = 0U;
    while (pos < raw.size())
    {
        const bool is_space = IsSpaceChar(raw[pos]);
        std::size_t end = pos + 1U;
        while (end < raw.size() && IsSpaceChar(raw[end]) == is_space)
        {
            ++end;
        }
        out.push_back({.text = raw.substr(pos, end - pos),
                       .url = url,
                       .flags = flags,
                       .font_px = font_px,
                       .hard_break = false});
        pos = end;
    }
}

void CollectPieces(const MarkdownDocument& doc, std::uint32_t span_start, std::uint32_t span_count,
                   float font_px, std::vector<WordPiece>& out)
{
    for (std::uint32_t i = 0U; i < span_count; ++i)
    {
        const std::uint32_t idx = span_start + i;
        if (idx >= doc.spans.size())
        {
            break;
        }
        const MdInlineSpan& sp = doc.spans[idx];
        const std::string_view raw = doc.SpanText(sp);
        const std::string_view url = doc.SpanURL(sp);
        if ((sp.flags & kMdSpanHardBreak) != 0U)
        {
            out.push_back(
                {.text = {}, .url = {}, .flags = sp.flags, .font_px = font_px, .hard_break = true});
        }
        else if ((sp.flags & (kMdSpanImage | kMdSpanCode)) != 0U)
        {
            out.push_back({.text = raw,
                           .url = url,
                           .flags = sp.flags,
                           .font_px = font_px,
                           .hard_break = false});
        }
        else
        {
            AppendWordSplitPieces(raw, url, sp.flags, font_px, out);
        }
    }
}

float MeasurePieceWidth(const ui::Canvas& canvas, const WordPiece& piece, const ui::UITheme& theme)
{
    if (piece.text.empty())
    {
        return 0.0F;
    }
    const bool bold = (piece.flags & kMdSpanStrong) != 0U;
    const float f =
        (piece.flags & kMdSpanCode) != 0U ? piece.font_px * kCodeFontScale : piece.font_px;
    float w = MeasureUIText(canvas, piece.text, f, theme, bold).x;
    if ((piece.flags & kMdSpanCode) != 0U)
    {
        w += kCodePillPadX * kDouble;
    }
    return w;
}

std::string GatherSpanText(const MarkdownDocument& doc, std::uint32_t start, std::uint32_t count)
{
    std::string out;
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        const std::uint32_t idx = start + i;
        if (idx < doc.spans.size())
        {
            out.append(doc.SpanText(doc.spans[idx]));
        }
    }
    return out;
}

void SplitLinesView(std::string_view full, std::vector<std::string_view>& out)
{
    std::size_t pos = 0U;
    while (pos <= full.size())
    {
        const std::size_t nl = full.find('\n', pos);
        const std::size_t end = nl == std::string_view::npos ? full.size() : nl;
        out.push_back(full.substr(pos, end - pos));
        if (nl == std::string_view::npos)
        {
            break;
        }
        pos = nl + 1U;
    }
}

MdCallout DetectBlockCallout(const MarkdownDocument& doc, const MdBlock& blk)
{
    if (blk.kind != MdBlockKind::BlockQuote)
    {
        return MdCallout::None;
    }
    const std::string lower =
        core::LowerAscii(core::TrimAscii(GatherSpanText(doc, blk.span_start, blk.span_count)));
    if (lower.starts_with("summary:") || lower.starts_with("note:"))
    {
        return MdCallout::Summary;
    }
    if (lower.starts_with("tip:") || lower.starts_with("pro tip:"))
    {
        return MdCallout::Tip;
    }
    if (lower.starts_with("warning:") || lower.starts_with("missable:") ||
        lower.starts_with("caution:"))
    {
        return MdCallout::Warning;
    }
    return MdCallout::None;
}

ui::Color4 CalloutColor(MdCallout callout, const ui::UITheme& theme) noexcept
{
    switch (callout)
    {
    case MdCallout::Summary:
        return theme.info;
    case MdCallout::Tip:
        return theme.success;
    case MdCallout::Warning:
        return theme.warning;
    case MdCallout::None:
        return theme.quote_rail;
    }
    return theme.quote_rail;
}

ui::Color4 HeadingColor(std::uint8_t level, const ui::UITheme& theme) noexcept
{
    if (level == 1U)
    {
        return theme.accent;
    }
    if (level == kHeadingLevelH2)
    {
        return theme.info;
    }
    if (level == kHeadingLevelH3)
    {
        return theme.success;
    }
    return theme.accent;
}

struct WrapCursor
{
    std::uint32_t block_idx = 0U;
    float start_x = 0.0F;
    float limit_x = 0.0F;
    float x = 0.0F;
    float font_px = 0.0F;
    float line_h = 0.0F;
    std::uint16_t base_flags = 0U;
    std::uint8_t heading_level = 0U;
    bool is_quote = false;
    MdCallout callout = MdCallout::None;
};

class LayoutBuilder
{
public:
    LayoutBuilder(MarkdownLayout& out, const MarkdownDocument& doc, float wrap_w, float base_px,
                  const ui::Canvas& canvas, const ui::UITheme& theme)
        : m_out(out), m_doc(doc), m_wrap_w(std::max(kMinWrapWidthPx, wrap_w)),
          m_base_px(std::max(kMinBaseFontPx, base_px)), m_canvas(canvas), m_theme(theme)
    {
    }

    void Build()
    {
        for (std::uint32_t i = 0U; i < m_doc.blocks.size(); ++i)
        {
            BuildBlock(i, m_doc.blocks[i]);
        }
        m_out.total_height = m_y;
    }

private:
    void BuildBlock(std::uint32_t i, const MdBlock& blk)
    {
        switch (blk.kind)
        {
        case MdBlockKind::Heading:
            BuildHeading(i, blk);
            break;
        case MdBlockKind::Paragraph:
            BuildParagraph(i, blk, 0.0F, false);
            break;
        case MdBlockKind::BlockQuote:
            BuildParagraph(
                i, blk, static_cast<float>(std::max<std::uint8_t>(1U, blk.depth)) * kQuotePadLeft,
                true);
            break;
        case MdBlockKind::ListItem:
            BuildListItem(i, blk);
            break;
        case MdBlockKind::CodeBlock:
            BuildCodeBlock(i, blk);
            break;
        case MdBlockKind::Table:
            BuildTable(i, blk);
            break;
        case MdBlockKind::ThematicBreak:
            BuildRule(i);
            break;
        }
    }

    void BeginLine(std::uint32_t block_idx, float line_h)
    {
        MdLayoutLine line{};
        line.y = m_y;
        line.height = line_h;
        line.block_index = block_idx;
        line.run_start = static_cast<std::uint32_t>(m_out.runs.size());
        m_out.lines.push_back(line);
        m_line_plain.clear();
    }

    void EndLine()
    {
        MdLayoutLine& line = m_out.lines.back();
        line.run_count = static_cast<std::uint32_t>(m_out.runs.size()) - line.run_start;
        line.plain_offset = AppendPool(m_out.text_pool, m_line_plain);
        line.plain_len = static_cast<std::uint32_t>(m_line_plain.size());
        m_y += line.height;
    }

    void EmitQuoteRailIfNeeded(const WrapCursor& cur)
    {
        if (!cur.is_quote)
        {
            return;
        }
        if (cur.callout != MdCallout::None)
        {
            const float bg_x = std::max(0.0F, cur.start_x - kQuotePadLeft + kQuoteRailInset);
            m_out.runs.push_back(MdLayoutRun{.kind = MdRunKind::CalloutBg,
                                             .x = bg_x,
                                             .w = std::max(0.0F, m_wrap_w - bg_x),
                                             .h = cur.line_h,
                                             .callout = cur.callout});
        }
        MdLayoutRun rail{};
        rail.kind = MdRunKind::QuoteRail;
        rail.x = std::max(0.0F, cur.start_x - kQuotePadLeft + kQuoteRailInset);
        rail.w = kQuoteRailW;
        rail.h = cur.line_h;
        rail.callout = cur.callout;
        m_out.runs.push_back(rail);
    }

    void EmitTextRun(std::string_view text, float x, float y_off, float w, float h, float font_px,
                     std::uint16_t flags, std::string_view url = {},
                     std::uint8_t heading_level = 0U)
    {
        MdLayoutRun run{};
        run.kind = MdRunKind::Text;
        run.x = x;
        run.y_offset = y_off;
        run.w = w;
        run.h = h;
        run.font_px = font_px;
        run.flags = flags;
        run.heading_level = heading_level;
        run.text_offset = AppendPool(m_out.text_pool, text);
        run.text_len = static_cast<std::uint32_t>(text.size());
        if (!url.empty())
        {
            run.url_offset = AppendPool(m_out.text_pool, url);
            run.url_len = static_cast<std::uint32_t>(url.size());
        }
        m_out.runs.push_back(run);
        m_line_plain.append(text);
    }

    void EmitImagePiece(WrapCursor& cur, const WordPiece& p)
    {
        if (cur.x > cur.start_x)
        {
            EndLine();
            BeginLine(cur.block_idx, cur.line_h);
            EmitQuoteRailIfNeeded(cur);
            cur.x = cur.start_x;
        }
        m_out.lines.back().height = std::max(m_out.lines.back().height, kImageFallbackH);
        MdLayoutRun img{};
        img.kind = MdRunKind::Image;
        img.x = cur.start_x;
        img.w = std::max(kImageMinW, cur.limit_x - cur.start_x);
        img.h = kImageFallbackH;
        img.font_px = cur.font_px * kCodeFontScale;
        img.text_offset = AppendPool(m_out.text_pool, p.text);
        img.text_len = static_cast<std::uint32_t>(p.text.size());
        img.url_offset = AppendPool(m_out.text_pool, p.url);
        img.url_len = static_cast<std::uint32_t>(p.url.size());
        m_out.runs.push_back(img);
        m_line_plain.append(p.text.empty() ? p.url : p.text);
        cur.x = cur.limit_x;
    }

    void EmitPiece(WrapCursor& cur, const WordPiece& p)
    {
        if (p.hard_break)
        {
            EndLine();
            BeginLine(cur.block_idx, cur.line_h);
            EmitQuoteRailIfNeeded(cur);
            cur.x = cur.start_x;
            return;
        }
        if ((p.flags & kMdSpanImage) != 0U)
        {
            EmitImagePiece(cur, p);
            return;
        }
        const bool is_space = !p.text.empty() && IsSpaceChar(p.text.front());
        const float w = MeasurePieceWidth(m_canvas, p, m_theme);
        if (!is_space && cur.x > cur.start_x && cur.x + w > cur.limit_x)
        {
            EndLine();
            BeginLine(cur.block_idx, cur.line_h);
            EmitQuoteRailIfNeeded(cur);
            cur.x = cur.start_x;
        }
        if (is_space && cur.x == cur.start_x)
        {
            return;
        }
        const auto flags = static_cast<std::uint16_t>(cur.base_flags | p.flags);
        if ((flags & kMdSpanCode) != 0U)
        {
            m_out.runs.push_back(
                MdLayoutRun{.kind = MdRunKind::CodePill,
                            .x = cur.x,
                            .y_offset = 1.0F,
                            .w = w,
                            .h = std::max(kMinPillHeightPx, cur.line_h - kCodePillTrimY)});
            EmitTextRun(p.text, cur.x + kCodePillPadX, 1.0F, w - (kCodePillPadX * kDouble),
                        cur.line_h, cur.font_px * kCodeFontScale, flags, p.url, cur.heading_level);
        }
        else
        {
            EmitTextRun(p.text, cur.x, 0.0F, w, cur.line_h, cur.font_px, flags, p.url,
                        cur.heading_level);
        }
        cur.x += w;
    }

    void EmitWrappedPieces(WrapCursor cur, const std::vector<WordPiece>& pieces,
                           const MdBlock* list_blk)
    {
        BeginLine(cur.block_idx, cur.line_h);
        EmitQuoteRailIfNeeded(cur);
        if (list_blk != nullptr)
        {
            EmitListGutter(*list_blk, cur.start_x, cur.line_h, cur.font_px);
        }
        for (const WordPiece& p : pieces)
        {
            EmitPiece(cur, p);
        }
        EndLine();
    }

    void EmitListGutter(const MdBlock& blk, float content_x, float line_h, float font_px)
    {
        const float gutter_x = std::max(0.0F, content_x - (font_px * kListGutterEm));
        if (blk.is_task)
        {
            const float box_sz = std::max(kTaskBoxMinPx, font_px * kTaskBoxScale);
            m_out.runs.push_back(MdLayoutRun{.kind = MdRunKind::TaskBox,
                                             .x = gutter_x,
                                             .y_offset = (line_h - box_sz) * kMarkdownHalf,
                                             .w = box_sz,
                                             .h = box_sz,
                                             .checked = blk.task_checked});
            return;
        }
        const std::string marker =
            blk.ordered ? (std::to_string(blk.list_index) + ".") : std::string("-");
        MdLayoutRun run{};
        run.kind = MdRunKind::ListMarker;
        run.x = gutter_x;
        run.w = font_px * kListGutterEm;
        run.h = line_h;
        run.font_px = font_px;
        run.text_offset = AppendPool(m_out.text_pool, marker);
        run.text_len = static_cast<std::uint32_t>(marker.size());
        m_out.runs.push_back(run);
    }

    void EmitHeading1Line(std::uint32_t idx, float f, float line_h)
    {
        const float banner_h = line_h + (kHeadingBgPadY * kDouble);
        BeginLine(idx, banner_h);
        m_out.runs.push_back(MdLayoutRun{
            .kind = MdRunKind::HeadingBg, .w = m_wrap_w, .h = banner_h, .heading_level = 1U});
        float hx = kHeadingBgPadX;
        const float limit_x = std::max(kMinContentLineWPx, m_wrap_w - kHeadingBgPadX);
        for (const WordPiece& p : m_pieces)
        {
            const float w = MeasurePieceWidth(m_canvas, p, m_theme);
            if (hx > kHeadingBgPadX && hx + w > limit_x)
            {
                break;
            }
            EmitTextRun(p.text, hx, kHeadingBgPadY, w, line_h, f, kMdSpanStrong, p.url, 1U);
            hx += w;
        }
        EndLine();
    }

    void BuildHeading(std::uint32_t idx, const MdBlock& blk)
    {
        if (m_y > 0.0F)
        {
            m_y += m_base_px * kHeadingGapTopEm;
        }
        const float f = HeadingFontSize(m_base_px, blk.heading_level);
        const float line_h = std::ceil(f * kHeadingLineMul);
        m_pieces.clear();
        CollectPieces(m_doc, blk.span_start, blk.span_count, f, m_pieces);
        if (blk.heading_level == 1U)
        {
            EmitHeading1Line(idx, f, line_h);
        }
        else
        {
            EmitWrappedPieces({.block_idx = idx,
                               .start_x = 0.0F,
                               .limit_x = std::max(kMinContentLineWPx, m_wrap_w),
                               .x = 0.0F,
                               .font_px = f,
                               .line_h = line_h,
                               .base_flags = kMdSpanStrong,
                               .heading_level = blk.heading_level,
                               .is_quote = false},
                              m_pieces, nullptr);
        }
        if (blk.heading_level <= 2U)
        {
            BeginLine(idx, kHeadingRuleLineH);
            m_out.runs.push_back(
                MdLayoutRun{.kind = MdRunKind::HeadingRule,
                            .y_offset = kHeadingRuleYOff,
                            .w = m_wrap_w,
                            .h = blk.heading_level == 1U ? kHeadingRuleH1 : kHeadingRuleH2,
                            .heading_level = blk.heading_level});
            EndLine();
        }
        m_y += m_base_px * kHeadingGapBottomEm;
    }

    void BuildParagraph(std::uint32_t idx, const MdBlock& blk, float indent, bool is_quote)
    {
        m_pieces.clear();
        CollectPieces(m_doc, blk.span_start, blk.span_count, m_base_px, m_pieces);
        if (m_pieces.empty())
        {
            return;
        }
        const float line_h = std::ceil(m_base_px * kLineHeightMul);
        const MdCallout callout = is_quote ? blk.callout : MdCallout::None;
        EmitWrappedPieces({.block_idx = idx,
                           .start_x = indent,
                           .limit_x = indent + std::max(kMinContentLineWPx, m_wrap_w - indent),
                           .x = indent,
                           .font_px = m_base_px,
                           .line_h = line_h,
                           .base_flags = 0U,
                           .heading_level = 0U,
                           .is_quote = is_quote,
                           .callout = callout},
                          m_pieces, nullptr);
        m_y += m_base_px * kParagraphGapEm;
    }

    void BuildListItem(std::uint32_t idx, const MdBlock& blk)
    {
        const float line_h = std::ceil(m_base_px * kLineHeightMul);
        const auto level = static_cast<float>(std::max<std::uint8_t>(1U, blk.depth));
        const float indent =
            ((level - 1.0F) * (m_base_px * kIndentPerLevelEm)) + (m_base_px * kListGutterEm);
        m_pieces.clear();
        CollectPieces(m_doc, blk.span_start, blk.span_count, m_base_px, m_pieces);
        EmitWrappedPieces({.block_idx = idx,
                           .start_x = indent,
                           .limit_x = indent + std::max(kMinContentLineWPx, m_wrap_w - indent),
                           .x = indent,
                           .font_px = m_base_px,
                           .line_h = line_h,
                           .base_flags = 0U,
                           .heading_level = 0U,
                           .is_quote = false},
                          m_pieces, &blk);
        m_y += m_base_px * kListItemGapEm;
    }

    void BuildCodeBlock(std::uint32_t idx, const MdBlock& blk)
    {
        const float code_px = std::max(kMinCodeFontPx, m_base_px * kCodeFontScale);
        const float line_h = std::ceil(code_px * kCodeLineMul);
        std::string full = GatherSpanText(m_doc, blk.span_start, blk.span_count);
        while (!full.empty() && full.back() == '\n')
        {
            full.pop_back();
        }
        std::vector<std::string_view> lines;
        SplitLinesView(full, lines);
        const std::string_view lang = m_doc.BlockLang(blk);
        for (std::size_t li = 0U; li < lines.size(); ++li)
        {
            const float pad_top = li == 0U ? kCodePadY : 0.0F;
            const float pad_bot = (li + 1U == lines.size()) ? kCodePadY : 0.0F;
            const float h = line_h + pad_top + pad_bot;
            BeginLine(idx, h);
            m_out.runs.push_back(
                MdLayoutRun{.kind = MdRunKind::CodeBlockBg, .w = m_wrap_w, .h = h});
            EmitTextRun(lines[li], kCodePadX, pad_top, m_wrap_w - (kCodePadX * kDouble), line_h,
                        code_px, kMdSpanCode);
            if (!lang.empty() && li == 0U)
            {
                const float lf = code_px * kCodeLangScale;
                const float lw = MeasureUIText(m_canvas, lang, lf, m_theme, true).x;
                EmitTextRun(lang, std::max(kCodePadX, m_wrap_w - lw - kCodePadX), pad_top, lw,
                            line_h, lf, kMdSpanStrong | kMdSpanLink);
            }
            EndLine();
        }
        m_y += m_base_px * kParagraphGapEm;
    }

    static float AlignCellTextX(const MdTableData& tbl, std::uint32_t col, MdAlign cell_align,
                                float col_w, float text_w) noexcept
    {
        const MdAlign align = (col < tbl.col_align.size() && tbl.col_align[col] != MdAlign::Default)
                                  ? tbl.col_align[col]
                                  : cell_align;
        const float col_x = static_cast<float>(col) * col_w;
        if (align == MdAlign::Center)
        {
            return col_x + ((col_w - text_w) * kMarkdownHalf);
        }
        if (align == MdAlign::Right)
        {
            return (col_x + col_w) - kTableCellPadX - text_w;
        }
        return col_x + kTableCellPadX;
    }

    void EmitTableRow(std::uint32_t idx, const MdTableData& tbl, std::size_t row, float col_w,
                      float cell_font, float row_h)
    {
        const std::uint32_t c_start = tbl.row_cell_starts[row];
        const std::uint32_t c_end = (row + 1U < tbl.row_cell_starts.size())
                                        ? tbl.row_cell_starts[row + 1U]
                                        : static_cast<std::uint32_t>(tbl.cells.size());
        const bool is_header = (c_start < c_end && tbl.cells[c_start].is_header);
        BeginLine(idx, row_h);
        m_out.runs.push_back(MdLayoutRun{.kind = MdRunKind::TableRowBg,
                                         .w = m_wrap_w,
                                         .h = row_h,
                                         .header = is_header,
                                         .striped = !is_header && (row % 2U == 0U)});
        const float max_cw = std::max(kMinCellWidthPx, col_w - (kTableCellPadX * kDouble));
        for (std::uint32_t c = 0U; c < tbl.col_count && (c_start + c) < c_end; ++c)
        {
            const MdTableCell& cell = tbl.cells[c_start + c];
            const std::string text = GatherSpanText(m_doc, cell.span_start, cell.span_count);
            const std::string fit =
                FitUIText(m_canvas, text, cell_font, max_cw, m_theme, is_header);
            const float tw = MeasureUIText(m_canvas, fit, cell_font, m_theme, is_header).x;
            const float tx = AlignCellTextX(tbl, c, cell.align, col_w, tw);
            EmitTextRun(fit, tx, kTableCellPadY, tw, row_h - (kTableCellPadY * kDouble), cell_font,
                        is_header ? kMdSpanStrong : 0U);
            m_line_plain.push_back(' ');
        }
        m_out.runs.push_back(MdLayoutRun{.kind = MdRunKind::TableRule,
                                         .y_offset = row_h - 1.0F,
                                         .w = m_wrap_w,
                                         .h = is_header ? kTableRuleHHeader : kTableRuleHBody,
                                         .header = is_header});
        EndLine();
    }

    void BuildTable(std::uint32_t idx, const MdBlock& blk)
    {
        if (blk.table_index >= m_doc.tables.size())
        {
            return;
        }
        const MdTableData& tbl = m_doc.tables[blk.table_index];
        if (tbl.col_count == 0U || tbl.row_cell_starts.empty())
        {
            return;
        }
        const float col_w = m_wrap_w / static_cast<float>(tbl.col_count);
        const float cell_font = std::max(kMinCellFontPx, m_base_px * kTableFontScale);
        const float row_h = std::ceil(cell_font * kTableLineMul) + (kTableCellPadY * kDouble);
        for (std::size_t r = 0U; r < tbl.row_cell_starts.size(); ++r)
        {
            EmitTableRow(idx, tbl, r, col_w, cell_font, row_h);
        }
        m_y += m_base_px * kParagraphGapEm;
    }

    void BuildRule(std::uint32_t idx)
    {
        BeginLine(idx, m_base_px * kRuleHeightEm);
        m_out.runs.push_back(MdLayoutRun{.kind = MdRunKind::ThematicBreak,
                                         .y_offset = m_base_px * kRuleOffsetEm,
                                         .w = m_wrap_w,
                                         .h = kThematicRuleH});
        EndLine();
    }

    MarkdownLayout& m_out;
    const MarkdownDocument& m_doc;
    float m_wrap_w = 0.0F;
    float m_base_px = kMinBaseFontPx;
    const ui::Canvas& m_canvas;
    const ui::UITheme& m_theme;
    std::vector<WordPiece> m_pieces;
    std::string m_line_plain;
    float m_y = 0.0F;
};

void DrawTaskCheckbox(const ui::Canvas& canvas, const core::Rect& box, bool checked,
                      const ui::UITheme& theme)
{
    canvas.Fill(box, ui::Color(checked ? theme.accent : theme.code_bg, kTaskFillAlpha),
                kTaskBoxRadius);
    canvas.Border(box, ui::Color(checked ? theme.accent : theme.border, 1.0F), kTaskBorderW,
                  kTaskBoxRadius);
    if (!checked)
    {
        return;
    }
    const std::array<core::Vec2, 3> check = {{
        {box.x0 + (box.W() * kCheckX0), box.y0 + (box.H() * kCheckY0)},
        {box.x0 + (box.W() * kCheckX1), box.y0 + (box.H() * kCheckY1)},
        {box.x0 + (box.W() * kCheckX2), box.y0 + (box.H() * kCheckY2)},
    }};
    canvas.Polyline(check, ui::Color(theme.backdrop, 1.0F), kCheckStrokeW, false);
}

void DrawImageRun(const ui::Canvas& canvas, const core::Rect& dst, const MarkdownLayout& lay,
                  const MdLayoutRun& run, const ui::UITheme& theme, const UITextureBank* textures)
{
    const std::string_view url = lay.RunURL(run);
    if (textures != nullptr && textures->DrawSprite(canvas, url, dst, ImageFit::Contain))
    {
        return;
    }
    canvas.Fill(dst, ui::Color(theme.code_bg, kImageBgAlpha), theme.radius_sm);
    canvas.Border(dst, ui::Color(theme.border, kImageBgAlpha), 1.0F, theme.radius_sm);
    const std::string_view alt = lay.RunText(run);
    const std::string label =
        alt.empty() ? ("[image: " + std::string(url) + "]") : ("[image: " + std::string(alt) + "]");
    const std::string fit = ui::FitUIText(
        canvas, label, run.font_px, std::max(kMinCellWidthPx, dst.W() - (kImageTextPadX * kDouble)),
        theme, false);
    ui::DrawUIText(canvas,
                   {dst.x0 + kImageTextPadX, dst.y0 + ((dst.H() - run.font_px) * kMarkdownHalf)},
                   run.font_px, theme.text_muted, 1.0F, fit, theme, false);
}

void DrawTextRun(const ui::Canvas& canvas, float rx, float ry, const MarkdownLayout& lay,
                 const MdLayoutRun& run, const ui::UITheme& theme)
{
    const std::string_view text = lay.RunText(run);
    if (text.empty())
    {
        return;
    }
    const bool bold = (run.flags & kMdSpanStrong) != 0U || run.heading_level > 0U;
    ui::Color4 col = theme.text_primary;
    if (run.heading_level > 0U)
    {
        col = HeadingColor(run.heading_level, theme);
    }
    else if ((run.flags & kMdSpanLink) != 0U)
    {
        col = theme.accent;
    }
    else if ((run.flags & kMdSpanCode) != 0U)
    {
        col = theme.code_text;
    }
    else if ((run.flags & kMdSpanEmphasis) != 0U)
    {
        col = theme.text_secondary;
    }
    ui::DrawUIText(canvas, {rx, ry}, run.font_px, col, 1.0F, text, theme, bold);
    if ((run.flags & kMdSpanStrike) != 0U)
    {
        const float mid_y = ry + (run.font_px * kStrikeYFrac);
        canvas.Line({rx, mid_y}, {rx + run.w, mid_y}, ui::Color(col, kStrikeAlpha), kStrikeThick);
    }
}

void DrawTableRowBg(const ui::Canvas& canvas, const core::Rect& dst, const MdLayoutRun& run,
                    const ui::UITheme& theme)
{
    if (run.header)
    {
        canvas.Fill(dst, ui::Color(theme.info, kTableHeaderAlpha), 0.0F);
    }
    else if (run.striped)
    {
        canvas.Fill(dst, ui::Color(theme.table_stripe, kTableStripeAlpha), 0.0F);
    }
}

bool DrawBlockSurfaceRun(const ui::Canvas& canvas, const core::Rect& dst, const MdLayoutRun& run,
                         const ui::UITheme& theme)
{
    switch (run.kind)
    {
    case MdRunKind::CodeBlockBg:
    case MdRunKind::CodePill:
        canvas.Fill(dst, ui::Color(theme.code_bg, kCodeBgAlpha),
                    run.kind == MdRunKind::CodeBlockBg ? kCodeBgRadius : theme.radius_sm);
        return true;
    case MdRunKind::CalloutBg:
        canvas.Fill(dst, ui::Color(CalloutColor(run.callout, theme), kCalloutBgAlpha),
                    kCodeBgRadius);
        return true;
    case MdRunKind::HeadingBg:
        canvas.Fill(dst, ui::Color(theme.accent, kHeadingBgAlpha), kHeadingBgRadius);
        return true;
    case MdRunKind::QuoteRail:
        canvas.Fill(dst, ui::Color(CalloutColor(run.callout, theme), kQuoteRailAlpha),
                    kQuoteRailRadius);
        return true;
    case MdRunKind::HeadingRule:
        canvas.Fill(dst,
                    ui::Color(HeadingColor(run.heading_level, theme),
                              run.heading_level == 1U ? kH1RuleAlpha : kH2RuleAlpha),
                    1.0F);
        return true;
    case MdRunKind::ThematicBreak:
        canvas.Fill(dst, ui::Color(theme.border, kHrAlpha), 1.0F);
        return true;
    default:
        return false;
    }
}

void DrawRun(const ui::Canvas& canvas, float base_x, float line_y, const MarkdownLayout& lay,
             const MdLayoutRun& run, const ui::UITheme& theme, const UITextureBank* textures)
{
    const float rx = base_x + run.x;
    const float ry = line_y + run.y_offset;
    const core::Rect dst{rx, ry, rx + run.w, ry + run.h};
    if (DrawBlockSurfaceRun(canvas, dst, run, theme))
    {
        return;
    }
    switch (run.kind)
    {
    case MdRunKind::TableRowBg:
        DrawTableRowBg(canvas, dst, run, theme);
        return;
    case MdRunKind::TableRule:
        canvas.Fill(dst,
                    ui::Color(run.header ? theme.info : theme.border,
                              run.header ? kTableHeaderRuleAlpha : kTableBodyRuleAlpha),
                    0.0F);
        return;
    case MdRunKind::TaskBox:
        DrawTaskCheckbox(canvas, dst, run.checked, theme);
        return;
    case MdRunKind::ListMarker:
        ui::DrawUIText(canvas, {rx, ry}, run.font_px, theme.accent, 1.0F, lay.RunText(run), theme,
                       true);
        return;
    case MdRunKind::Image:
        DrawImageRun(canvas, {rx, ry, rx + run.w, ry + std::min(kImageMaxHeightPx, run.h)}, lay,
                     run, theme, textures);
        return;
    case MdRunKind::Text:
        DrawTextRun(canvas, rx, ry, lay, run, theme);
        return;
    default:
        return;
    }
}

bool LineMatchesLower(const MarkdownLayout& lay, const MdLayoutLine& line, std::string_view lower_q)
{
    if (lower_q.empty())
    {
        return false;
    }
    const std::string_view plain = lay.LinePlainText(line);
    return !plain.empty() && core::LowerAscii(plain).contains(lower_q);
}

} // namespace

std::string_view MarkdownDocument::SpanText(const MdInlineSpan& s) const noexcept
{
    return SlicePool(text_pool, s.text_offset, s.text_len);
}

std::string_view MarkdownDocument::SpanURL(const MdInlineSpan& s) const noexcept
{
    return SlicePool(text_pool, s.url_offset, s.url_len);
}

std::string_view MarkdownDocument::BlockLang(const MdBlock& b) const noexcept
{
    return SlicePool(text_pool, b.lang_offset, b.lang_len);
}

std::string MarkdownDocument::BlockPlainText(std::uint32_t block_index) const
{
    if (block_index >= blocks.size())
    {
        return {};
    }
    const MdBlock& blk = blocks[block_index];
    if (blk.kind != MdBlockKind::Table || blk.table_index >= tables.size())
    {
        return GatherSpanText(*this, blk.span_start, blk.span_count);
    }
    std::string out;
    for (const MdTableCell& cell : tables[blk.table_index].cells)
    {
        out.append(GatherSpanText(*this, cell.span_start, cell.span_count));
        out.push_back(' ');
    }
    return out;
}

MarkdownDocument ParseMarkdown(std::string_view utf8)
{
    MarkdownDocument doc{};
    doc.source_hash = HashUTF8(utf8);
    if (utf8.empty())
    {
        return doc;
    }
    ParseContext ctx{};
    ctx.doc = &doc;
    MD_PARSER parser{};
    parser.abi_version = 0U;
    parser.flags = MD_DIALECT_GITHUB;
    parser.enter_block = OnEnterBlock;
    parser.leave_block = OnLeaveBlock;
    parser.enter_span = OnEnterSpan;
    parser.leave_span = OnLeaveSpan;
    parser.text = OnText;
    (void)md_parse(utf8.data(), static_cast<MD_SIZE>(utf8.size()), &parser, &ctx);
    for (MdBlock& blk : doc.blocks)
    {
        if (blk.kind == MdBlockKind::BlockQuote)
        {
            blk.callout = DetectBlockCallout(doc, blk);
        }
    }
    return doc;
}

std::string_view MarkdownLayout::RunText(const MdLayoutRun& r) const noexcept
{
    return SlicePool(text_pool, r.text_offset, r.text_len);
}

std::string_view MarkdownLayout::RunURL(const MdLayoutRun& r) const noexcept
{
    return SlicePool(text_pool, r.url_offset, r.url_len);
}

std::string_view MarkdownLayout::LinePlainText(const MdLayoutLine& line) const noexcept
{
    return SlicePool(text_pool, line.plain_offset, line.plain_len);
}

std::uint64_t ComputeMarkdownThemeSignature(const ui::UITheme& theme) noexcept
{
    std::uint64_t h = core::kFnv1a64OffsetBasis;
    auto mix = [&h](std::uint64_t v) noexcept
    {
        h ^= v;
        h *= core::kFnv1a64Prime;
    };
    mix(static_cast<std::uint64_t>(theme.ui_font));
    mix(theme.HasGameStyle() ? 1ULL : 0ULL);
    mix(theme.UsesSkinFont() ? 1ULL : 0ULL);
    mix(theme.game_skin ? 1ULL : 0ULL);
    return h;
}

const MarkdownLayout& MarkdownLayoutCache::EnsureLayout(std::string_view markdown_utf8,
                                                        float wrap_width, float base_font_px,
                                                        const ui::Canvas& canvas,
                                                        const ui::UITheme& theme)
{
    const std::uint64_t hash = HashUTF8(markdown_utf8);
    const MarkdownLayoutKey want{
        .content_hash = hash,
        .wrap_width_q = static_cast<int>(std::lround(std::max(kMinWrapWidthPx, wrap_width))),
        .font_px_q =
            static_cast<int>(std::lround(std::max(kMinBaseFontPx, base_font_px) * kFontKeyScale)),
        .theme_signature = ComputeMarkdownThemeSignature(theme),
    };
    if (m_has_layout && m_key == want)
    {
        return m_layout;
    }
    if (!m_has_doc || m_doc.source_hash != hash)
    {
        m_doc = ParseMarkdown(markdown_utf8);
        m_has_doc = true;
        ++m_parse_count;
    }
    return EnsureLayoutForDocument(m_doc, wrap_width, base_font_px, canvas, theme);
}

const MarkdownLayout& MarkdownLayoutCache::EnsureLayoutForDocument(const MarkdownDocument& doc,
                                                                   float wrap_width,
                                                                   float base_font_px,
                                                                   const ui::Canvas& canvas,
                                                                   const ui::UITheme& theme)
{
    const MarkdownLayoutKey want{
        .content_hash = doc.source_hash,
        .wrap_width_q = static_cast<int>(std::lround(std::max(kMinWrapWidthPx, wrap_width))),
        .font_px_q =
            static_cast<int>(std::lround(std::max(kMinBaseFontPx, base_font_px) * kFontKeyScale)),
        .theme_signature = ComputeMarkdownThemeSignature(theme),
    };
    if (m_has_layout && m_key == want)
    {
        return m_layout;
    }
    m_layout.text_pool.clear();
    m_layout.runs.clear();
    m_layout.lines.clear();
    m_layout.total_height = 0.0F;
    m_layout.wrap_width = std::max(kMinWrapWidthPx, wrap_width);
    m_layout.base_font_px = std::max(kMinBaseFontPx, base_font_px);
    m_layout.source_hash = doc.source_hash;
    LayoutBuilder builder(m_layout, doc, wrap_width, base_font_px, canvas, theme);
    builder.Build();
    m_key = want;
    m_has_layout = true;
    ++m_layout_builds;
    return m_layout;
}

void MarkdownLayoutCache::Clear()
{
    m_doc = MarkdownDocument{};
    m_layout = MarkdownLayout{};
    m_key = MarkdownLayoutKey{};
    m_has_doc = false;
    m_has_layout = false;
}

std::vector<int> FindMarkdownMatches(const MarkdownLayout& layout, std::string_view query)
{
    std::vector<int> matches;
    if (query.empty())
    {
        return matches;
    }
    const std::string lower_q = core::LowerAscii(query);
    for (std::size_t i = 0U; i < layout.lines.size(); ++i)
    {
        if (LineMatchesLower(layout, layout.lines[i], lower_q))
        {
            matches.push_back(static_cast<int>(i));
        }
    }
    return matches;
}

namespace
{
void DrawMarkdownLine(const ui::Canvas& canvas, const core::Rect& area, float draw_y,
                      const MarkdownLayout& layout, const MdLayoutLine& line,
                      const ui::UITheme& theme, const UITextureBank* textures,
                      std::string_view lower_q, bool is_active)
{
    if (is_active || LineMatchesLower(layout, line, lower_q))
    {
        canvas.Fill({area.x0 - kMatchPadX, draw_y, area.x1 + kMatchPadX, draw_y + line.height},
                    ui::Color(theme.accent, is_active ? kMatchActiveAlpha : kMatchPassiveAlpha),
                    kMatchRadius);
    }
    for (std::uint32_t ri = 0U; ri < line.run_count; ++ri)
    {
        const std::uint32_t ridx = line.run_start + ri;
        if (ridx < layout.runs.size())
        {
            DrawRun(canvas, area.x0, draw_y, layout, layout.runs[ridx], theme, textures);
        }
    }
}
} // namespace

void DrawMarkdown(const ui::Canvas& canvas, const core::Rect& area, float scroll_y,
                  const MarkdownLayout& layout, const ui::UITheme& theme,
                  const UITextureBank* textures, std::string_view search_query,
                  int active_match_line)
{
    if (area.Empty())
    {
        return;
    }
    const std::string lower_q =
        search_query.empty() ? std::string{} : core::LowerAscii(search_query);
    const float view_top = std::max(0.0F, scroll_y);
    const float view_bot = view_top + area.H();
    canvas.PushClipRect(area, true);
    for (std::size_t li = 0U; li < layout.lines.size(); ++li)
    {
        const MdLayoutLine& line = layout.lines[li];
        if (line.y + line.height < view_top)
        {
            continue;
        }
        if (line.y > view_bot)
        {
            break;
        }
        DrawMarkdownLine(canvas, area, area.y0 + (line.y - view_top), layout, line, theme, textures,
                         lower_q, std::cmp_equal(li, active_match_line));
    }
    canvas.PopClipRect();
}

} // namespace ui
