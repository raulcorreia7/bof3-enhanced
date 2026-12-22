#include "ui/toolkit/ui_node.h"

#include "base/geometry.h"
#include "base/math.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/markdown.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/ui_state.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kDefaultBaseFont = 15.0F;
constexpr float kDefaultBadgeFontScale = 0.84F;
constexpr float kBadgePadXEm = 1.1F;
constexpr float kBadgePadYEm = 0.45F;
constexpr float kButtonMinW = 84.0F;
constexpr float kButtonPadX = 28.0F;
constexpr float kButtonPadY = 12.0F;
constexpr float kDefaultProgressH = 22.0F;
constexpr float kDefaultButtonH = 34.0F;
constexpr float kDefaultTabStripH = 34.0F;
constexpr float kDefaultBannerH = 74.0F;
constexpr float kDefaultImageH = 96.0F;
constexpr float kFallbackCharAdvance = 0.56F;
constexpr float kFallbackLineHeight = 1.25F;
constexpr float kCardTitleHeightMul = 1.35F;
constexpr float kCardSubHeightMul = 1.15F;
constexpr float kCardSubFontScale = 0.88F;
constexpr float kBannerTitleFontScale = 1.25F;
constexpr float kBannerSubFontScale = 0.90F;
constexpr float kBannerTitleTopPad = 4.0F;
constexpr float kBannerSubGap = 4.0F;
constexpr float kBannerImgGap = 12.0F;
constexpr float kBannerMinImgPx = 28.0F;
constexpr float kMinFitTextW = 8.0F;
constexpr float kMinBannerTextW = 20.0F;
constexpr float kMinWrapW = 40.0F;
constexpr float kMdFallbackLines = 2.0F;
constexpr float kMdFallbackLineMul = 1.4F;
constexpr float kScrollMeasureInf = 100000.0F;
constexpr float kShadowOffsetY = 3.0F;
constexpr float kShadowOffsetX = 1.5F;
constexpr float kScrollbarW = 6.0F;
constexpr float kScrollbarPadY = 2.0F;
constexpr float kScrollbarMinThumb = 20.0F;
constexpr float kScrollbarRadius = 3.0F;
constexpr float kScrollbarMinVisFrac = 0.1F;
constexpr float kScrollbarTrackAlpha = 0.35F;
constexpr float kScrollbarThumbAlpha = 0.85F;
constexpr float kFocusStrokePx = 2.0F;
constexpr float kDisabledAlpha = 0.55F;
constexpr float kFocusLighten = 0.04F;
constexpr float kHoverLighten = 0.025F;
constexpr float kFocusBotLighten = 0.03F;
constexpr float kFocusEdgeAlpha = 0.96F;
constexpr float kNormalEdgeAlpha = 0.85F;
constexpr float kBadgeDarken = 0.24F;
constexpr float kBadgeFillAlpha = 0.90F;
constexpr float kImagePlaceholderAlpha = 0.80F;
constexpr float kProgressBgAlpha = 0.94F;
constexpr float kProgressFillLighten = 0.08F;
constexpr float kProgressFillDarken = 0.72F;
constexpr float kProgressFillAlpha = 0.95F;
constexpr float kProgressBorderAlpha = 0.90F;
constexpr float kProgressIndetFrac = 0.35F;
constexpr float kProgressIndetSpeed = 3.0F;
constexpr float kProgressLabelScale = 0.82F;
constexpr float kCursorGapPx = 6.0F;
constexpr float kTabGapPx = 6.0F;
constexpr float kTabMinW = 24.0F;
constexpr float kTabFontScale = 0.92F;
constexpr float kTabPadX = 10.0F;
constexpr float kTabFillAlpha = 0.94F;
constexpr float kTabActiveBorder = 1.5F;
constexpr float kDividerAlpha = 0.78F;
constexpr float kDividerRadius = 0.5F;

constexpr float kCompactWidthPx = 600.0F;
constexpr float kUltrawideAspect = 2.8F;
constexpr float kWideAspect = 2.0F;
constexpr float kFourThreeAspect = 1.45F;
constexpr float kCompactMarginPx = 10.0F;
constexpr float kStandardMarginPx = 16.0F;
constexpr float kWideMarginPx = 22.0F;
constexpr float kUltrawideMarginPx = 28.0F;
constexpr float kCompactFontScale = 0.94F;
constexpr float kUltrawideFontScale = 1.04F;
constexpr float kDefaultGapPx = 8.0F;
constexpr float kDefaultGridGapPx = 10.0F;
constexpr float kDefaultCardPadPx = 12.0F;
constexpr float kDefaultCardGapPx = 6.0F;
constexpr std::uint8_t kFullAlphaByte = 255U;

ui::Color4 ResolveToneColor(Tone tone, const ui::UITheme& theme) noexcept
{
    switch (tone)
    {
    case Tone::Accent:
        return theme.accent;
    case Tone::Info:
        return theme.info;
    case Tone::Success:
        return theme.success;
    case Tone::Warning:
        return theme.warning;
    case Tone::Error:
        return theme.error;
    case Tone::Neutral:
        return theme.text_primary;
    }
    return theme.text_primary;
}

ui::Color4 Darken(ui::Color4 c, float mul) noexcept
{
    return {c.r * mul, c.g * mul, c.b * mul, c.a};
}

ui::Color4 Lighten(ui::Color4 c, float add) noexcept
{
    return {std::min(1.0F, c.r + add), std::min(1.0F, c.g + add), std::min(1.0F, c.b + add), c.a};
}

bool NodeVisible(const UINode& node, const UIDataStore* store)
{
    if (!node.visible)
    {
        return false;
    }
    return node.visible_when.empty() || store == nullptr || store->EvalCondition(node.visible_when);
}

bool NodeEnabled(const UINode& node, const UIDataStore* store)
{
    if (node.disabled)
    {
        return false;
    }
    return node.enabled_when.empty() || store == nullptr || store->EvalCondition(node.enabled_when);
}

std::string_view ResolveTextView(std::string_view text, const UIDataStore* store,
                                 std::string& scratch)
{
    if (store == nullptr || text.find('$') == std::string_view::npos)
    {
        return text;
    }
    scratch = store->Interpolate(text);
    return scratch;
}

bool RectsOverlap(const core::Rect& a, const core::Rect& b) noexcept
{
    return a.x0 < b.x1 && a.x1 > b.x0 && a.y0 < b.y1 && a.y1 > b.y0;
}

core::Rect IntersectRect(const core::Rect& a, const core::Rect& b) noexcept
{
    const float x0 = std::max(a.x0, b.x0);
    const float y0 = std::max(a.y0, b.y0);
    const float x1 = std::min(a.x1, b.x1);
    const float y1 = std::min(a.y1, b.y1);
    if (x1 <= x0 || y1 <= y0)
    {
        return {x0, y0, x0, y0};
    }
    return {x0, y0, x1, y1};
}

core::Rect Deflate(const core::Rect& r, const Insets& pad) noexcept
{
    const float x0 = r.x0 + pad.left;
    const float y0 = r.y0 + pad.top;
    return {x0, y0, std::max(x0, r.x1 - pad.right), std::max(y0, r.y1 - pad.bottom)};
}

core::Vec2 ClampSize(core::Vec2 sz, const LayoutStyle& st) noexcept
{
    sz.x = st.width >= 0.0F ? st.width : sz.x;
    sz.y = st.height >= 0.0F ? st.height : sz.y;
    sz.x = core::Clamp(sz.x, st.min_w, std::max(st.min_w, st.max_w));
    sz.y = core::Clamp(sz.y, st.min_h, std::max(st.min_h, st.max_h));
    if (st.aspect_ratio > core::kEpsilon<float>)
    {
        if (st.height >= 0.0F && st.width < 0.0F)
        {
            sz.x = sz.y * st.aspect_ratio;
        }
        else if (sz.x > 0.0F)
        {
            sz.y = sz.x / st.aspect_ratio;
        }
        sz.x = core::Clamp(sz.x, st.min_w, std::max(st.min_w, st.max_w));
        sz.y = core::Clamp(sz.y, st.min_h, std::max(st.min_h, st.max_h));
    }
    return sz;
}

float EffectiveFontPx(const UINode& node, const LayoutContext& ctx) noexcept
{
    return node.font_px > 0.0F ? node.font_px : ctx.base_font_px;
}

float CardHeaderHeight(const UINode& node, float font) noexcept
{
    float h = node.text.empty() ? 0.0F : (font * kCardTitleHeightMul);
    if (!node.subtitle.empty())
    {
        h += font * kCardSubHeightMul;
    }
    return h;
}

core::Vec2 MeasureTextHelper(const LayoutContext& ctx, std::string_view text, float px, bool bold)
{
    if (text.empty())
    {
        return {0.0F, px * kFallbackLineHeight};
    }
    if (ctx.canvas != nullptr && ctx.theme != nullptr)
    {
        return ui::MeasureUIText(*ctx.canvas, text, px, *ctx.theme, bold);
    }
    return {static_cast<float>(text.size()) * (px * kFallbackCharAdvance),
            px * kFallbackLineHeight};
}

class LayoutSolver
{
public:
    LayoutSolver(const LayoutContext& ctx, LayoutResult& out) : m_ctx(ctx), m_out(out) {}

    void Solve(const UINode& root, const core::Rect& bounds)
    {
        m_out.Clear();
        if (NodeVisible(root, m_ctx.store))
        {
            ArrangeNode(root, bounds, bounds, 0, true);
        }
    }

private:
    core::Vec2 MeasureMarkdown(const UINode& node, float inner_w, float font)
    {
        const std::string_view src = ResolveTextView(node.text, m_ctx.store, m_out.scratch_text);
        float h = font * kMdFallbackLines;
        if (m_ctx.canvas != nullptr && m_ctx.theme != nullptr && m_ctx.md_cache != nullptr)
        {
            const MarkdownLayout& ml = m_ctx.md_cache->EnsureLayout(
                src, std::max(kMinWrapW, inner_w), font, *m_ctx.canvas, *m_ctx.theme);
            h = ml.total_height;
        }
        else if (!src.empty())
        {
            const auto lines = static_cast<float>(std::count(src.begin(), src.end(), '\n') + 1);
            h = lines * (font * kMdFallbackLineMul);
        }
        return {inner_w + node.style.padding.Horizontal(), h + node.style.padding.Vertical()};
    }

    core::Vec2 MeasureControlLeaf(const UINode& node, float inner_w, float font)
    {
        const LayoutStyle& st = node.style;
        const float px_pad_x = st.padding.Horizontal();
        const float px_pad_y = st.padding.Vertical();
        switch (node.kind)
        {
        case NodeKind::ProgressBar:
            return {inner_w + px_pad_x, kDefaultProgressH + px_pad_y};
        case NodeKind::TabStrip:
            return {inner_w + px_pad_x, kDefaultTabStripH + px_pad_y};
        case NodeKind::Divider:
            return {inner_w + px_pad_x, std::max(1.0F, node.value) + px_pad_y};
        case NodeKind::Spacer:
        {
            const float s = std::max(0.0F, node.value);
            return {s, s};
        }
        case NodeKind::Image:
        {
            const float w = st.width >= 0.0F ? st.width : inner_w;
            const float h =
                st.aspect_ratio > core::kEpsilon<float> ? (w / st.aspect_ratio) : kDefaultImageH;
            return {w, h};
        }
        case NodeKind::Markdown:
            return MeasureMarkdown(node, inner_w, font);
        case NodeKind::Banner:
            return {inner_w + px_pad_x,
                    kDefaultBannerH + (node.subtitle.empty() ? 0.0F : font * kCardSubHeightMul) +
                        px_pad_y};
        default:
            return {};
        }
    }

    core::Vec2 MeasureTextLeaf(const UINode& node, float font)
    {
        const LayoutStyle& st = node.style;
        const bool is_bold = node.bold || node.kind != NodeKind::Text;
        const float px = node.kind == NodeKind::Badge ? (font * kDefaultBadgeFontScale) : font;
        const core::Vec2 m = MeasureTextHelper(
            m_ctx, ResolveTextView(node.text, m_ctx.store, m_out.scratch_text), px, is_bold);
        if (node.kind == NodeKind::Badge)
        {
            return {m.x + (px * kBadgePadXEm) + st.padding.Horizontal(),
                    m.y + (px * kBadgePadYEm) + st.padding.Vertical()};
        }
        if (node.kind == NodeKind::Button)
        {
            return {std::max(kButtonMinW, m.x + kButtonPadX) + st.padding.Horizontal(),
                    std::max(kDefaultButtonH, m.y + kButtonPadY) + st.padding.Vertical()};
        }
        return {m.x + st.padding.Horizontal(), m.y + st.padding.Vertical()};
    }

    core::Vec2 MeasureLeaf(const UINode& node, float inner_w, float font)
    {
        if (node.kind == NodeKind::Text || node.kind == NodeKind::Badge ||
            node.kind == NodeKind::Button)
        {
            return MeasureTextLeaf(node, font);
        }
        return MeasureControlLeaf(node, inner_w, font);
    }

    core::Vec2 MeasureNode(const UINode& node, float avail_w, float avail_h)
    {
        if (!NodeVisible(node, m_ctx.store))
        {
            return {};
        }
        const LayoutStyle& st = node.style;
        const float target_w = st.width >= 0.0F ? st.width : avail_w;
        const float inner_w = std::max(0.0F, target_w - st.padding.Horizontal());
        const float inner_h = std::max(0.0F, avail_h - st.padding.Vertical());
        const float font = EffectiveFontPx(node, m_ctx);

        core::Vec2 sz{};
        switch (node.kind)
        {
        case NodeKind::HStack:
            sz = MeasureStack(node, inner_w, inner_h, true);
            break;
        case NodeKind::Grid:
            sz = MeasureGrid(node, inner_w, inner_h);
            break;
        case NodeKind::ZStack:
            sz = MeasureZStack(node, inner_w, inner_h);
            break;
        case NodeKind::ScrollView:
        {
            const core::Vec2 content = MeasureStack(node, inner_w, kScrollMeasureInf, false);
            sz = {content.x, std::min(avail_h, content.y)};
            break;
        }
        case NodeKind::Card:
        {
            float hh = CardHeaderHeight(node, font);
            hh += (hh > 0.0F && !node.children.empty()) ? st.gap : 0.0F;
            const core::Vec2 body = MeasureStack(node, inner_w, inner_h, false);
            sz = {std::max(inner_w + st.padding.Horizontal(), body.x), body.y + hh};
            break;
        }
        case NodeKind::Panel:
        case NodeKind::VStack:
            sz = MeasureStack(node, inner_w, inner_h, false);
            break;
        default:
            sz = MeasureLeaf(node, inner_w, font);
            break;
        }
        return ClampSize(sz, st);
    }

    core::Vec2 MeasureStack(const UINode& node, float inner_w, float inner_h, bool horizontal)
    {
        float main = 0.0F;
        float cross = 0.0F;
        std::size_t vis_count = 0U;
        for (const UINode& child : node.children)
        {
            if (!NodeVisible(child, m_ctx.store))
            {
                continue;
            }
            const core::Vec2 cs = MeasureNode(child, inner_w, inner_h);
            main += horizontal ? cs.x : cs.y;
            cross = std::max(cross, horizontal ? cs.y : cs.x);
            ++vis_count;
        }
        if (vis_count > 1U)
        {
            main += node.style.gap * static_cast<float>(vis_count - 1U);
        }
        return {(horizontal ? main : cross) + node.style.padding.Horizontal(),
                (horizontal ? cross : main) + node.style.padding.Vertical()};
    }

    core::Vec2 MeasureGrid(const UINode& node, float inner_w, float inner_h)
    {
        const int cols = std::max(1, node.style.columns);
        const float gap = node.style.gap;
        const float cell_w = std::max(0.0F, (inner_w - (gap * static_cast<float>(cols - 1))) /
                                                static_cast<float>(cols));
        float total_h = 0.0F;
        float row_h = 0.0F;
        int col = 0;
        for (const UINode& child : node.children)
        {
            if (!NodeVisible(child, m_ctx.store))
            {
                continue;
            }
            row_h = std::max(row_h, MeasureNode(child, cell_w, inner_h).y);
            if (++col == cols)
            {
                total_h += row_h + gap;
                row_h = 0.0F;
                col = 0;
            }
        }
        total_h = col > 0 ? (total_h + row_h) : std::max(0.0F, total_h - gap);
        return {inner_w + node.style.padding.Horizontal(), total_h + node.style.padding.Vertical()};
    }

    core::Vec2 MeasureZStack(const UINode& node, float inner_w, float inner_h)
    {
        float max_w = 0.0F;
        float max_h = 0.0F;
        for (const UINode& child : node.children)
        {
            if (NodeVisible(child, m_ctx.store))
            {
                const core::Vec2 cs = MeasureNode(child, inner_w, inner_h);
                max_w = std::max(max_w, cs.x);
                max_h = std::max(max_h, cs.y);
            }
        }
        return {max_w + node.style.padding.Horizontal(), max_h + node.style.padding.Vertical()};
    }

    void ArrangeScrollView(const UINode& node, const core::Rect& rect, const core::Rect& inner,
                           const core::Rect& clip, std::size_t box_index, int depth, bool enabled)
    {
        const core::Rect view_clip = IntersectRect(clip, rect);
        const core::Vec2 content = MeasureStack(node, inner.W(), kScrollMeasureInf, false);
        m_out.boxes[box_index].content_size = content;
        const float scroll_y =
            core::Clamp(node.style.scroll_y, 0.0F, std::max(0.0F, content.y - inner.H()));
        float y = inner.y0 - scroll_y;
        for (const UINode& child : node.children)
        {
            if (!NodeVisible(child, m_ctx.store))
            {
                continue;
            }
            const core::Vec2 cs = MeasureNode(child, inner.W(), kScrollMeasureInf);
            ArrangeNode(child, {inner.x0, y, inner.x1, y + cs.y}, view_clip, depth + 1, enabled);
            y += cs.y + node.style.gap;
        }
    }

    void ArrangeContainerChildren(const UINode& node, const core::Rect& rect,
                                  const core::Rect& inner, const core::Rect& clip,
                                  std::size_t box_index, int depth, bool enabled)
    {
        if (node.kind == NodeKind::HStack)
        {
            ArrangeStack(node, inner, clip, depth + 1, enabled, true);
        }
        else if (node.kind == NodeKind::Grid)
        {
            ArrangeGrid(node, inner, clip, depth + 1, enabled);
        }
        else if (node.kind == NodeKind::ZStack)
        {
            for (const UINode& c : node.children)
            {
                if (NodeVisible(c, m_ctx.store))
                {
                    ArrangeNode(c, inner, clip, depth + 1, enabled);
                }
            }
        }
        else if (node.kind == NodeKind::ScrollView)
        {
            ArrangeScrollView(node, rect, inner, clip, box_index, depth, enabled);
        }
        else
        {
            ArrangeStack(node, inner, clip, depth + 1, enabled, false);
        }
    }

    void ArrangeNode(const UINode& node, const core::Rect& rect, const core::Rect& clip, int depth,
                     bool parent_enabled)
    {
        const bool enabled = parent_enabled && NodeEnabled(node, m_ctx.store);
        const std::size_t box_index = m_out.boxes.size();
        m_out.boxes.push_back(LayoutBox{.node = &node,
                                        .rect = rect,
                                        .clip_rect = clip,
                                        .content_size = {rect.W(), rect.H()},
                                        .depth = depth,
                                        .visible = true,
                                        .enabled = enabled,
                                        .clipped_out = !RectsOverlap(rect, clip)});
        if (node.children.empty())
        {
            return;
        }
        core::Rect inner = Deflate(rect, node.style.padding);
        if (node.kind == NodeKind::Card)
        {
            const float hh = CardHeaderHeight(node, EffectiveFontPx(node, m_ctx));
            inner.y0 = hh > 0.0F ? std::min(inner.y1, inner.y0 + hh + node.style.gap) : inner.y0;
        }
        ArrangeContainerChildren(node, rect, inner, clip, box_index, depth, enabled);
    }

    void GrowFlexAxis(std::size_t node_base, std::size_t size_base, std::size_t count,
                      float free_space, float total_grow, bool horizontal)
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            const UINode* ch = m_out.scratch_nodes[node_base + i];
            const float share =
                ch->style.flex_grow > 0.0F ? free_space * (ch->style.flex_grow / total_grow) : 0.0F;
            core::Vec2& sz = m_out.scratch_sizes[size_base + i];
            if (horizontal)
            {
                sz.x = std::min(ch->style.max_w, sz.x + share);
            }
            else
            {
                sz.y = std::min(ch->style.max_h, sz.y + share);
            }
        }
    }

    void ShrinkFlexAxis(std::size_t node_base, std::size_t size_base, std::size_t count,
                        float deficit, float total_shrink, bool horizontal)
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            const UINode* ch = m_out.scratch_nodes[node_base + i];
            const float share = ch->style.flex_shrink > 0.0F
                                    ? deficit * (ch->style.flex_shrink / total_shrink)
                                    : 0.0F;
            core::Vec2& sz = m_out.scratch_sizes[size_base + i];
            if (horizontal)
            {
                sz.x = std::max(ch->style.min_w, sz.x - share);
            }
            else
            {
                sz.y = std::max(ch->style.min_h, sz.y - share);
            }
        }
    }

    void DistributeFlex(std::size_t node_base, std::size_t size_base, std::size_t count,
                        float free_space, float total_grow, float total_shrink, bool horizontal)
    {
        if (free_space > 0.0F && total_grow > core::kEpsilon<float>)
        {
            GrowFlexAxis(node_base, size_base, count, free_space, total_grow, horizontal);
        }
        else if (free_space < 0.0F && total_shrink > core::kEpsilon<float>)
        {
            ShrinkFlexAxis(node_base, size_base, count, -free_space, total_shrink, horizontal);
        }
    }

    static float ResolveAlignOffset(Align align, float avail, float size) noexcept
    {
        if (align == Align::Center)
        {
            return std::max(0.0F, (avail - size) * kHalf);
        }
        return align == Align::End ? std::max(0.0F, avail - size) : 0.0F;
    }

    static core::Rect MakeChildRect(const UINode& ch, core::Vec2 sz, const core::Rect& inner,
                                    float cursor, Align align_items, bool horizontal) noexcept
    {
        const float cross_avail = horizontal ? inner.H() : inner.W();
        const float main_sz = horizontal ? sz.x : sz.y;
        const float max_cross = horizontal ? ch.style.max_h : ch.style.max_w;
        const float raw_cross = horizontal ? sz.y : sz.x;
        const float cross_sz =
            align_items == Align::Stretch ? std::min(cross_avail, max_cross) : raw_cross;
        const float cross_pos = (horizontal ? inner.y0 : inner.x0) +
                                ResolveAlignOffset(align_items, cross_avail, cross_sz);
        return horizontal ? core::Rect{cursor, cross_pos, cursor + main_sz, cross_pos + cross_sz}
                          : core::Rect{cross_pos, cursor, cross_pos + cross_sz, cursor + main_sz};
    }

    void PlaceStackChildren(const UINode& node, const core::Rect& inner, const core::Rect& clip,
                            std::size_t node_base, std::size_t size_base, std::size_t count,
                            float total_final, int depth, bool enabled, bool horizontal)
    {
        const float avail_main = horizontal ? inner.W() : inner.H();
        float cursor = (horizontal ? inner.x0 : inner.y0) +
                       ResolveAlignOffset(node.style.justify, avail_main, total_final);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const UINode* ch = m_out.scratch_nodes[node_base + i];
            const core::Vec2 sz = m_out.scratch_sizes[size_base + i];
            const core::Rect cr =
                MakeChildRect(*ch, sz, inner, cursor, node.style.align_items, horizontal);
            cursor += (horizontal ? sz.x : sz.y) + node.style.gap;
            ArrangeNode(*ch, cr, clip, depth, enabled);
        }
    }

    core::Vec2 MeasureFlexChild(const UINode& ch, const core::Rect& inner, bool horizontal)
    {
        core::Vec2 ms = MeasureNode(ch, inner.W(), inner.H());
        const float explicit_main = horizontal ? ch.style.width : ch.style.height;
        if (ch.style.flex_grow > 0.0F && explicit_main < 0.0F)
        {
            ms.x = horizontal ? ch.style.min_w : ms.x;
            ms.y = horizontal ? ms.y : ch.style.min_h;
        }
        return ms;
    }

    struct StackTotals
    {
        float used_main = 0.0F;
        float total_grow = 0.0F;
        float total_shrink = 0.0F;
    };

    StackTotals MeasureStackChildren(const core::Rect& inner, std::size_t node_base,
                                     std::size_t size_base, std::size_t count, bool horizontal)
    {
        StackTotals totals{};
        m_out.scratch_sizes.resize(size_base + count);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const UINode* ch = m_out.scratch_nodes[node_base + i];
            const core::Vec2 ms = MeasureFlexChild(*ch, inner, horizontal);
            m_out.scratch_sizes[size_base + i] = ms;
            totals.used_main += horizontal ? ms.x : ms.y;
            totals.total_grow += std::max(0.0F, ch->style.flex_grow);
            totals.total_shrink += std::max(0.0F, ch->style.flex_shrink);
        }
        return totals;
    }

    void ArrangeStack(const UINode& node, const core::Rect& inner, const core::Rect& clip,
                      int depth, bool enabled, bool horizontal)
    {
        const std::size_t node_base = m_out.scratch_nodes.size();
        const std::size_t size_base = m_out.scratch_sizes.size();
        for (const UINode& child : node.children)
        {
            if (NodeVisible(child, m_ctx.store))
            {
                m_out.scratch_nodes.push_back(&child);
            }
        }
        const std::size_t count = m_out.scratch_nodes.size() - node_base;
        if (count == 0U)
        {
            return;
        }
        const StackTotals totals =
            MeasureStackChildren(inner, node_base, size_base, count, horizontal);
        const float gaps = node.style.gap * static_cast<float>(count - 1U);
        const float avail_main = horizontal ? inner.W() : inner.H();
        DistributeFlex(node_base, size_base, count, avail_main - totals.used_main - gaps,
                       totals.total_grow, totals.total_shrink, horizontal);
        float total_final = gaps;
        for (std::size_t i = 0U; i < count; ++i)
        {
            const core::Vec2& s = m_out.scratch_sizes[size_base + i];
            total_final += horizontal ? s.x : s.y;
        }
        PlaceStackChildren(node, inner, clip, node_base, size_base, count, total_final, depth,
                           enabled, horizontal);
        m_out.scratch_nodes.resize(node_base);
        m_out.scratch_sizes.resize(size_base);
    }

    void ArrangeGrid(const UINode& node, const core::Rect& inner, const core::Rect& clip, int depth,
                     bool enabled)
    {
        const int cols = std::max(1, node.style.columns);
        const float gap = node.style.gap;
        const float cell_w = std::max(0.0F, (inner.W() - (gap * static_cast<float>(cols - 1))) /
                                                static_cast<float>(cols));
        const std::size_t node_base = m_out.scratch_nodes.size();
        for (const UINode& child : node.children)
        {
            if (NodeVisible(child, m_ctx.store))
            {
                m_out.scratch_nodes.push_back(&child);
            }
        }
        const std::size_t count = m_out.scratch_nodes.size() - node_base;
        std::size_t idx = 0U;
        float y = inner.y0;
        while (idx < count)
        {
            float row_h = 0.0F;
            const std::size_t row_end = std::min(count, idx + static_cast<std::size_t>(cols));
            for (std::size_t c = idx; c < row_end; ++c)
            {
                row_h = std::max(
                    row_h, MeasureNode(*m_out.scratch_nodes[node_base + c], cell_w, inner.H()).y);
            }
            for (std::size_t c = idx; c < row_end; ++c)
            {
                const float x = inner.x0 + (static_cast<float>(c - idx) * (cell_w + gap));
                ArrangeNode(*m_out.scratch_nodes[node_base + c], {x, y, x + cell_w, y + row_h},
                            clip, depth, enabled);
            }
            y += row_h + gap;
            idx = row_end;
        }
        m_out.scratch_nodes.resize(node_base);
    }

    const LayoutContext& m_ctx;
    LayoutResult& m_out;
};

std::string_view ResolveChromeSprite(const UINode& node, const ui::UITheme& theme)
{
    if (!node.sprite_name.empty())
    {
        return node.sprite_name;
    }
    if (!theme.sprite_overrides)
    {
        return {};
    }
    if (node.kind == NodeKind::Panel)
    {
        return theme.sprite_overrides->panel;
    }
    if (node.kind == NodeKind::Card || node.kind == NodeKind::Banner)
    {
        return theme.sprite_overrides->card;
    }
    if (node.kind == NodeKind::Button)
    {
        return theme.sprite_overrides->button;
    }
    return {};
}

bool TryDrawTexturedChrome(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                           const ui::UITheme& theme, const UITextureBank* textures, float alpha)
{
    if (textures == nullptr)
    {
        return false;
    }
    const std::string_view sprite = ResolveChromeSprite(node, theme);
    if (sprite.empty())
    {
        return false;
    }
    const auto a_byte = static_cast<std::uint8_t>(static_cast<float>(kFullAlphaByte) * alpha);
    const auto tint = ui::Rgba32(kFullAlphaByte, kFullAlphaByte, kFullAlphaByte, a_byte);
    if (!textures->DrawNineSliceSprite(canvas, sprite, r, tint))
    {
        return false;
    }
    if (node.focused)
    {
        canvas.Border(r, ui::Color(theme.accent, kFocusEdgeAlpha), kFocusStrokePx, theme.radius_md);
    }
    return true;
}

void DrawVectorSurface(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                       const ui::UITheme& theme, float alpha)
{
    const float hover_add = node.hovered ? kHoverLighten : 0.0F;
    const float add = node.focused ? kFocusLighten : hover_add;
    const ui::Color4 top = Lighten(theme.surface_top, add);
    const ui::Color4 bot =
        node.focused ? Lighten(theme.surface_bottom, kFocusBotLighten) : theme.surface_bottom;
    const float rad = node.kind == NodeKind::Panel ? theme.radius_lg : theme.radius_md;
    canvas.FillMultiColor(r, ui::Color(top, alpha), ui::Color(top, alpha), ui::Color(bot, alpha),
                          ui::Color(bot, alpha));
    ui::Color4 edge = theme.border;
    if (node.focused)
    {
        edge = theme.accent;
    }
    else if (node.tone != Tone::Neutral)
    {
        edge = ResolveToneColor(node.tone, theme);
    }
    canvas.Border(r, ui::Color(edge, node.focused ? kFocusEdgeAlpha : kNormalEdgeAlpha * alpha),
                  node.focused ? kFocusStrokePx : 1.0F, rad);
}

void DrawSurfaceChrome(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                       const ui::UITheme& theme, const UITextureBank* textures,
                       bool use_window_frame)
{
    if (r.Empty())
    {
        return;
    }
    const float alpha = node.disabled ? kDisabledAlpha : 1.0F;
    if (node.elevated)
    {
        const core::Rect sh{r.x0 + kShadowOffsetX, r.y0 + kShadowOffsetY, r.x1 + kShadowOffsetX,
                            r.y1 + kShadowOffsetY};
        canvas.Fill(sh, ui::Color(theme.shadow, theme.shadow.a * alpha), theme.radius_md);
    }
    if (TryDrawTexturedChrome(canvas, r, node, theme, textures, alpha))
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        if (use_window_frame)
        {
            ui::DrawGameWindow(canvas, r, theme, alpha, 0, false);
        }
        else
        {
            ui::DrawGameSubBox(canvas, r, theme, alpha, node.focused || node.hovered,
                               node.elevated);
        }
        return;
    }
    DrawVectorSurface(canvas, r, node, theme, alpha);
}

void DrawCardNode(const ui::Canvas& canvas, const core::Rect& r, const UINode& node, float base_px,
                  float alpha, const ui::UITheme& theme, const UITextureBank* textures,
                  const UIDataStore* store)
{
    DrawSurfaceChrome(canvas, r, node, theme, textures, false);
    const core::Rect inner = Deflate(r, node.style.padding);
    float y = inner.y0;
    std::string scratch;
    if (!node.text.empty())
    {
        const std::string_view title = ResolveTextView(node.text, store, scratch);
        const ui::Color4 tc =
            (node.focused || node.tone == Tone::Accent) ? theme.accent : theme.text_primary;
        ui::DrawUIText(canvas, {inner.x0, y}, base_px, tc, alpha,
                       ui::FitUIText(canvas, title, base_px, inner.W(), theme, true), theme, true,
                       node.focused);
        y += base_px * kCardTitleHeightMul;
    }
    if (!node.subtitle.empty())
    {
        const std::string_view sub = ResolveTextView(node.subtitle, store, scratch);
        const float sf = base_px * kCardSubFontScale;
        ui::DrawUIText(canvas, {inner.x0, y}, sf, theme.text_secondary, alpha,
                       ui::FitUIText(canvas, sub, sf, inner.W(), theme, false), theme, false);
    }
}

void DrawBannerNode(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                    float base_px, float alpha, const ui::UITheme& theme,
                    const UITextureBank* textures, const UIDataStore* store)
{
    DrawSurfaceChrome(canvas, r, node, theme, textures, false);
    const core::Rect inner = Deflate(r, node.style.padding);
    float text_x = inner.x0;
    if (textures != nullptr && !node.sprite_name.empty())
    {
        const float img_s = std::max(kBannerMinImgPx, inner.H());
        const core::Rect img_r{inner.x0, inner.y0, inner.x0 + img_s, inner.y0 + img_s};
        if (textures->DrawSprite(canvas, node.sprite_name, img_r, node.image_fit))
        {
            text_x = img_r.x1 + kBannerImgGap;
        }
    }
    const float text_w = std::max(kMinBannerTextW, inner.x1 - text_x);
    std::string title_scratch;
    std::string sub_scratch;
    const std::string_view title = ResolveTextView(node.text, store, title_scratch);
    const std::string_view sub = ResolveTextView(node.subtitle, store, sub_scratch);
    const float tf = base_px * kBannerTitleFontScale;
    const float ty =
        sub.empty() ? inner.y0 + ((inner.H() - tf) * kHalf) : inner.y0 + kBannerTitleTopPad;
    ui::DrawUIText(canvas, {text_x, ty}, tf, ResolveToneColor(node.tone, theme), alpha,
                   ui::FitUIText(canvas, title, tf, text_w, theme, true), theme, true, true);
    if (!sub.empty())
    {
        const float sf = base_px * kBannerSubFontScale;
        ui::DrawUIText(canvas, {text_x, ty + tf + kBannerSubGap}, sf, theme.text_secondary, alpha,
                       ui::FitUIText(canvas, sub, sf, text_w, theme, false), theme, false);
    }
}

void DrawProgressNode(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                      float base_px, float alpha, const ui::UITheme& theme,
                      const UIDataStore* store)
{
    canvas.Fill(r, ui::Color(theme.code_bg, kProgressBgAlpha * alpha), theme.radius_sm);
    const ui::Color4 fill_col = ResolveToneColor(node.tone, theme);
    const float frac = core::Clamp(node.value, 0.0F, 1.0F);
    const float fill_w = node.indeterminate ? (r.W() * kProgressIndetFrac) : (r.W() * frac);
    const float offset_x =
        node.indeterminate
            ? (r.W() - fill_w) *
                  (kHalf + (kHalf * std::sin(theme.anim_time_sec * kProgressIndetSpeed)))
            : 0.0F;
    if (fill_w > 1.0F)
    {
        const core::Rect filled{r.x0 + offset_x, r.y0, r.x0 + offset_x + fill_w, r.y1};
        const auto top =
            ui::Color(Lighten(fill_col, kProgressFillLighten), kProgressFillAlpha * alpha);
        const auto bot =
            ui::Color(Darken(fill_col, kProgressFillDarken), kProgressFillAlpha * alpha);
        canvas.FillMultiColor(filled, top, top, bot, bot);
    }
    canvas.Border(r, ui::Color(theme.border, kProgressBorderAlpha * alpha), 1.0F, theme.radius_sm);
    std::string scratch;
    const std::string_view label = ResolveTextView(node.text, store, scratch);
    if (label.empty())
    {
        return;
    }
    const float lf = base_px * kProgressLabelScale;
    const core::Vec2 lsz = ui::MeasureUIText(canvas, label, lf, theme, true);
    ui::DrawUIText(canvas, {r.x0 + ((r.W() - lsz.x) * kHalf), r.y0 + ((r.H() - lsz.y) * kHalf)}, lf,
                   theme.text_primary, alpha, label, theme, true, true);
}

void DrawButtonNode(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                    float base_px, float alpha, const ui::UITheme& theme,
                    const UITextureBank* textures, const UIDataStore* store)
{
    DrawSurfaceChrome(canvas, r, node, theme, textures, false);
    std::string scratch;
    const std::string_view label = ResolveTextView(node.text, store, scratch);
    const core::Vec2 lsz = ui::MeasureUIText(canvas, label, base_px, theme, true);
    const float tx = r.x0 + ((r.W() - lsz.x) * kHalf);
    const float ty = r.y0 + ((r.H() - lsz.y) * kHalf);
    if (node.focused && theme.HasGameStyle())
    {
        ui::DrawCursorSprite(canvas, {tx - kCursorGapPx, r.y0 + (r.H() * kHalf)}, base_px, theme,
                             alpha);
    }
    const ui::Color4 col = node.focused ? theme.accent : ResolveToneColor(node.tone, theme);
    ui::DrawUIText(canvas, {tx, ty}, base_px, col, alpha, label, theme, true, node.focused);
}

void DrawSingleTab(const ui::Canvas& canvas, const core::Rect& tr, std::string_view label, float tf,
                   float tab_w, bool active, float alpha, const ui::UITheme& theme)
{
    if (theme.HasGameStyle())
    {
        ui::DrawGameSubBox(canvas, tr, theme, alpha, active, false);
    }
    else
    {
        canvas.Fill(tr, ui::Color(active ? theme.card_active : theme.card, kTabFillAlpha * alpha),
                    theme.radius_sm);
        canvas.Border(tr, ui::Color(active ? theme.accent : theme.border, alpha),
                      active ? kTabActiveBorder : 1.0F, theme.radius_sm);
    }
    const std::string fit = ui::FitUIText(canvas, label, tf, tab_w - kTabPadX, theme, active);
    const core::Vec2 tsz = ui::MeasureUIText(canvas, fit, tf, theme, active);
    ui::DrawUIText(canvas, {tr.x0 + ((tr.W() - tsz.x) * kHalf), tr.y0 + ((tr.H() - tsz.y) * kHalf)},
                   tf, active ? theme.accent : theme.text_secondary, alpha, fit, theme, active,
                   active);
}

void DrawTabStripNode(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                      float base_px, float alpha, const ui::UITheme& theme)
{
    const std::size_t count = node.tabs.size();
    if (count == 0U)
    {
        return;
    }
    const float tab_w = std::max(kTabMinW, (r.W() - (kTabGapPx * static_cast<float>(count - 1U))) /
                                               static_cast<float>(count));
    const float tf = base_px * kTabFontScale;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const float x0 = r.x0 + (static_cast<float>(i) * (tab_w + kTabGapPx));
        DrawSingleTab(canvas, {x0, r.y0, x0 + tab_w, r.y1}, node.tabs[i], tf, tab_w,
                      std::cmp_equal(i, node.active_tab), alpha, theme);
    }
}

void DrawScrollBarNode(const ui::Canvas& canvas, const LayoutBox& box, const ui::UITheme& theme)
{
    const core::Rect& r = box.rect;
    if (box.content_size.y <= r.H() + 1.0F)
    {
        return;
    }
    const core::Rect track{r.x1 - kScrollbarW, r.y0 + kScrollbarPadY, r.x1 - 1.0F,
                           r.y1 - kScrollbarPadY};
    canvas.Fill(track, ui::Color(theme.border, kScrollbarTrackAlpha), kScrollbarRadius);
    const float vis_frac = core::Clamp(r.H() / box.content_size.y, kScrollbarMinVisFrac, 1.0F);
    const float thumb_h = std::max(kScrollbarMinThumb, track.H() * vis_frac);
    const float max_scroll = std::max(1.0F, box.content_size.y - r.H());
    const float scroll_frac = core::Clamp(box.node->style.scroll_y / max_scroll, 0.0F, 1.0F);
    const float thumb_y = track.y0 + ((track.H() - thumb_h) * scroll_frac);
    canvas.Fill({track.x0, thumb_y, track.x1, thumb_y + thumb_h},
                ui::Color(theme.accent, kScrollbarThumbAlpha), kScrollbarRadius);
}

void DrawMarkdownNode(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                      float base_px, const ui::UITheme& theme, const UITextureBank* textures,
                      const UIDataStore* store, MarkdownLayoutCache* md_cache)
{
    std::string scratch;
    const std::string_view src = ResolveTextView(node.text, store, scratch);
    MarkdownLayoutCache local;
    MarkdownLayoutCache* cache = md_cache != nullptr ? md_cache : &local;
    const MarkdownLayout& lay =
        cache->EnsureLayout(src, std::max(kMinWrapW, r.W()), base_px, canvas, theme);
    DrawMarkdown(canvas, r, 0.0F, lay, theme, textures);
}

void DrawImageOrPlaceholder(const ui::Canvas& canvas, const core::Rect& r, const UINode& node,
                            float alpha, const ui::UITheme& theme, const UITextureBank* textures)
{
    if (textures != nullptr && !node.sprite_name.empty() &&
        textures->DrawSprite(canvas, node.sprite_name, r, node.image_fit))
    {
        return;
    }
    canvas.Fill(r, ui::Color(theme.code_bg, kImagePlaceholderAlpha * alpha), theme.radius_sm);
    canvas.Border(r, ui::Color(theme.border, kImagePlaceholderAlpha * alpha), 1.0F,
                  theme.radius_sm);
}

void DrawLeafVisual(const ui::Canvas& canvas, const LayoutBox& box, float base_px, float alpha,
                    const ui::UITheme& theme, const UITextureBank* textures,
                    const UIDataStore* store, MarkdownLayoutCache* md_cache)
{
    const UINode& node = *box.node;
    const core::Rect& r = box.rect;
    std::string scratch;
    switch (node.kind)
    {
    case NodeKind::Text:
    {
        const ui::Color4 col =
            node.tone == Tone::Neutral ? theme.text_primary : ResolveToneColor(node.tone, theme);
        const std::string fit =
            ui::FitUIText(canvas, ResolveTextView(node.text, store, scratch), base_px,
                          std::max(kMinFitTextW, r.W()), theme, node.bold);
        ui::DrawUIText(canvas, {r.x0, r.y0}, base_px, col, alpha, fit, theme, node.bold);
        return;
    }
    case NodeKind::Badge:
    {
        const ui::Color4 fg = ResolveToneColor(node.tone, theme);
        const ui::Color4 bg = Darken(fg, kBadgeDarken);
        (void)ui::DrawPillBadge(canvas, {r.x0, r.y0}, ResolveTextView(node.text, store, scratch),
                                base_px * kDefaultBadgeFontScale,
                                {bg.r, bg.g, bg.b, kBadgeFillAlpha}, fg, alpha);
        return;
    }
    case NodeKind::Image:
        DrawImageOrPlaceholder(canvas, r, node, alpha, theme, textures);
        return;
    case NodeKind::ProgressBar:
        DrawProgressNode(canvas, r, node, base_px, alpha, theme, store);
        return;
    case NodeKind::Button:
        DrawButtonNode(canvas, r, node, base_px, alpha, theme, textures, store);
        return;
    case NodeKind::TabStrip:
        DrawTabStripNode(canvas, r, node, base_px, alpha, theme);
        return;
    case NodeKind::Divider:
        canvas.Fill(r, ui::Color(theme.border, kDividerAlpha * alpha), kDividerRadius);
        return;
    case NodeKind::Markdown:
        DrawMarkdownNode(canvas, r, node, base_px, theme, textures, store, md_cache);
        return;
    default:
        return;
    }
}

void DrawNodeVisual(const ui::Canvas& canvas, const LayoutBox& box, const ui::UITheme& theme,
                    const UITextureBank* textures, const UIDataStore* store,
                    MarkdownLayoutCache* md_cache)
{
    const UINode& node = *box.node;
    if (box.rect.Empty())
    {
        return;
    }
    if (!node.id.empty())
    {
        const ui::ProbeKind pk = (node.kind == NodeKind::Text || node.kind == NodeKind::Badge)
                                     ? ui::ProbeKind::Label
                                     : ui::ProbeKind::Region;
        canvas.Note(pk, node.id, box.rect);
    }
    const float base_px =
        node.font_px > 0.0F ? node.font_px : kDefaultBaseFont * canvas.Frame().scale;
    const float alpha = box.enabled ? 1.0F : kDisabledAlpha;
    if (node.kind == NodeKind::Panel)
    {
        DrawSurfaceChrome(canvas, box.rect, node, theme, textures, true);
    }
    else if (node.kind == NodeKind::Card)
    {
        DrawCardNode(canvas, box.rect, node, base_px, alpha, theme, textures, store);
    }
    else if (node.kind == NodeKind::Banner)
    {
        DrawBannerNode(canvas, box.rect, node, base_px, alpha, theme, textures, store);
    }
    else if (node.kind == NodeKind::ScrollView)
    {
        DrawScrollBarNode(canvas, box, theme);
    }
    else
    {
        DrawLeafVisual(canvas, box, base_px, alpha, theme, textures, store, md_cache);
    }
}

} // namespace

ResponsiveMetrics ComputeResponsiveMetrics(const ui::UIFrame& frame) noexcept
{
    ResponsiveMetrics m{};
    m.safe = frame.Safe().Empty() ? frame.Window() : frame.Safe();
    const float w = std::max(1.0F, m.safe.W());
    const float h = std::max(1.0F, m.safe.H());
    m.aspect_ratio = w / h;
    m.portrait = h > w;
    constexpr int kUltrawideCols = 4;
    constexpr int kWideCols = 3;
    constexpr int kStandardCols = 3;
    constexpr int kFourThreeCols = 2;
    if (m.portrait || w < kCompactWidthPx)
    {
        m.breakpoint = Breakpoint::Compact;
        m.recommended_columns = 1;
        m.margin_px = kCompactMarginPx * frame.scale;
        m.font_scale = kCompactFontScale;
    }
    else if (m.aspect_ratio >= kUltrawideAspect)
    {
        m.breakpoint = Breakpoint::Ultrawide;
        m.recommended_columns = kUltrawideCols;
        m.margin_px = kUltrawideMarginPx * frame.scale;
        m.font_scale = kUltrawideFontScale;
    }
    else if (m.aspect_ratio >= kWideAspect)
    {
        m.breakpoint = Breakpoint::Wide;
        m.recommended_columns = kWideCols;
        m.margin_px = kWideMarginPx * frame.scale;
    }
    else
    {
        m.breakpoint = Breakpoint::Standard;
        m.recommended_columns = m.aspect_ratio < kFourThreeAspect ? kFourThreeCols : kStandardCols;
        m.margin_px = kStandardMarginPx * frame.scale;
    }
    return m;
}

UINode VStack(std::vector<UINode> children, float gap, Insets pad)
{
    UINode n{};
    n.kind = NodeKind::VStack;
    n.style.gap = gap;
    n.style.padding = pad;
    n.children = std::move(children);
    return n;
}

UINode HStack(std::vector<UINode> children, float gap, Insets pad)
{
    UINode n{};
    n.kind = NodeKind::HStack;
    n.style.gap = gap;
    n.style.padding = pad;
    n.children = std::move(children);
    return n;
}

UINode Grid(int columns, std::vector<UINode> children, float gap, Insets pad)
{
    UINode n{};
    n.kind = NodeKind::Grid;
    n.style.columns = std::max(1, columns);
    n.style.gap = gap;
    n.style.padding = pad;
    n.children = std::move(children);
    return n;
}

UINode ZStack(std::vector<UINode> children, Insets pad)
{
    UINode n{};
    n.kind = NodeKind::ZStack;
    n.style.padding = pad;
    n.children = std::move(children);
    return n;
}

UINode ScrollView(std::vector<UINode> children, float scroll_y, float gap)
{
    UINode n{};
    n.kind = NodeKind::ScrollView;
    n.style.scroll_y = scroll_y;
    n.style.gap = gap;
    n.children = std::move(children);
    return n;
}

UINode Panel(std::vector<UINode> children, Insets pad, float gap)
{
    UINode n{};
    n.kind = NodeKind::Panel;
    n.style.padding = pad;
    n.style.gap = gap;
    n.children = std::move(children);
    return n;
}

UINode Card(std::string title, std::string subtitle, std::vector<UINode> children, Tone tone)
{
    UINode n{};
    n.kind = NodeKind::Card;
    n.text = std::move(title);
    n.subtitle = std::move(subtitle);
    n.tone = tone;
    n.style.padding = Insets::All(kDefaultCardPadPx);
    n.style.gap = kDefaultCardGapPx;
    n.children = std::move(children);
    return n;
}

UINode Banner(std::string title, std::string subtitle, std::string sprite_name, Tone tone)
{
    UINode n{};
    n.kind = NodeKind::Banner;
    n.text = std::move(title);
    n.subtitle = std::move(subtitle);
    n.sprite_name = std::move(sprite_name);
    n.tone = tone;
    n.style.padding = Insets::All(kDefaultCardPadPx);
    return n;
}

UINode Text(std::string text, float font_px, bool bold, Tone tone)
{
    UINode n{};
    n.kind = NodeKind::Text;
    n.text = std::move(text);
    n.font_px = font_px;
    n.bold = bold;
    n.tone = tone;
    return n;
}

UINode Badge(std::string label, Tone tone)
{
    UINode n{};
    n.kind = NodeKind::Badge;
    n.text = std::move(label);
    n.tone = tone;
    return n;
}

UINode Image(std::string sprite_name, ImageFit fit, float aspect_ratio)
{
    UINode n{};
    n.kind = NodeKind::Image;
    n.sprite_name = std::move(sprite_name);
    n.image_fit = fit;
    n.style.aspect_ratio = aspect_ratio;
    return n;
}

UINode ProgressBar(float fraction, std::string label, Tone tone, bool indeterminate)
{
    UINode n{};
    n.kind = NodeKind::ProgressBar;
    n.value = fraction;
    n.text = std::move(label);
    n.tone = tone;
    n.indeterminate = indeterminate;
    return n;
}

UINode Button(std::string label, std::string action_id, Tone tone, bool focused)
{
    UINode n{};
    n.kind = NodeKind::Button;
    n.text = std::move(label);
    n.action_id = std::move(action_id);
    n.tone = tone;
    n.focused = focused;
    return n;
}

UINode TabStrip(std::vector<std::string> tabs, int active_tab)
{
    UINode n{};
    n.kind = NodeKind::TabStrip;
    n.tabs = std::move(tabs);
    n.active_tab = active_tab;
    return n;
}

UINode Divider(float thickness)
{
    UINode n{};
    n.kind = NodeKind::Divider;
    n.value = thickness;
    return n;
}

UINode Spacer(float size, float flex_grow)
{
    UINode n{};
    n.kind = NodeKind::Spacer;
    n.value = size;
    n.style.flex_grow = flex_grow;
    return n;
}

UINode Markdown(std::string source, float font_px)
{
    UINode n{};
    n.kind = NodeKind::Markdown;
    n.text = std::move(source);
    n.font_px = font_px;
    return n;
}

const LayoutBox* LayoutResult::FindByID(std::string_view id) const noexcept
{
    if (id.empty())
    {
        return nullptr;
    }
    for (const LayoutBox& box : boxes)
    {
        if (box.node != nullptr && box.node->id == id)
        {
            return &box;
        }
    }
    return nullptr;
}

const LayoutBox* LayoutResult::FindForNode(const UINode* node) const noexcept
{
    if (node == nullptr)
    {
        return nullptr;
    }
    for (const LayoutBox& box : boxes)
    {
        if (box.node == node)
        {
            return &box;
        }
    }
    return nullptr;
}

void ComputeLayout(const UINode& root, const core::Rect& bounds, const LayoutContext& ctx,
                   LayoutResult& out)
{
    LayoutSolver solver(ctx, out);
    solver.Solve(root, bounds);
}

LayoutResult ComputeLayout(const UINode& root, const core::Rect& bounds, const LayoutContext& ctx)
{
    LayoutResult out;
    ComputeLayout(root, bounds, ctx, out);
    return out;
}

void RenderUITree(const ui::Canvas& canvas, const UINode& root, const LayoutResult& layout,
                  const ui::UITheme& theme, const UITextureBank* textures, const UIDataStore* store,
                  MarkdownLayoutCache* md_cache)
{
    (void)root;
    for (const LayoutBox& box : layout.boxes)
    {
        if (box.node == nullptr || !box.visible || box.clipped_out)
        {
            continue;
        }
        const bool needs_clip =
            box.depth > 0 && box.node->kind != NodeKind::ScrollView &&
            box.node->kind != NodeKind::Panel && box.node->kind != NodeKind::Card &&
            (box.clip_rect.x0 > 0.0F || box.clip_rect.y0 > 0.0F ||
             box.clip_rect.x1 < canvas.Frame().size.x || box.clip_rect.y1 < canvas.Frame().size.y);
        if (needs_clip)
        {
            canvas.PushClipRect(box.clip_rect, true);
        }
        DrawNodeVisual(canvas, box, theme, textures, store, md_cache);
        if (needs_clip)
        {
            canvas.PopClipRect();
        }
    }
}

UINode DetailCard(const DetailCardSpec& spec)
{
    constexpr float kHeaderGapPx = 6.0F;
    constexpr float kBannerAspect = 3.0F;
    constexpr float kThumbAspect = 1.5F;
    constexpr float kThumbMaxW = 180.0F;
    constexpr float kThumbMaxH = 120.0F;

    std::vector<UINode> body;
    if (!spec.banner_sprite.empty())
    {
        body.push_back(Image(spec.banner_sprite, ImageFit::Cover, kBannerAspect).ID("mod.banner"));
    }
    else if (!spec.thumbnail_sprite.empty())
    {
        body.push_back(Image(spec.thumbnail_sprite, ImageFit::Contain, kThumbAspect)
                           .MaxSize(kThumbMaxW, kThumbMaxH)
                           .ID("mod.thumbnail"));
    }
    if (!spec.badges.empty())
    {
        std::vector<UINode> badge_nodes;
        badge_nodes.reserve(spec.badges.size());
        for (const DetailCardBadge& item : spec.badges)
        {
            UINode node = Badge(item.label, item.tone);
            if (!item.id.empty())
            {
                node.ID(item.id);
            }
            badge_nodes.push_back(std::move(node));
        }
        body.push_back(HStack(std::move(badge_nodes), kHeaderGapPx));
    }
    if (!spec.markdown.empty())
    {
        body.push_back(Markdown(spec.markdown).ID("mod.description"));
    }
    UINode card =
        Card(spec.title, spec.subtitle, std::move(body), spec.tone).Elevated(spec.elevated);
    if (!spec.id.empty())
    {
        card.ID(spec.id);
    }
    return card;
}

void DrawDetailCard(const ui::Canvas& canvas, const core::Rect& bounds, const DetailCardSpec& spec,
                    const ui::UITheme& theme, const UITextureBank* textures,
                    MarkdownLayoutCache* md_cache)
{
    constexpr float kBaseFontPx = 14.0F;
    const UINode card = DetailCard(spec);
    MarkdownLayoutCache local_cache;
    MarkdownLayoutCache* cache = md_cache != nullptr ? md_cache : &local_cache;
    const LayoutContext ctx{
        .canvas = &canvas,
        .theme = &theme,
        .store = nullptr,
        .md_cache = cache,
        .base_font_px = kBaseFontPx * canvas.Frame().scale,
        .scale = canvas.Frame().scale,
    };
    const LayoutResult layout = ComputeLayout(card, bounds, ctx);
    RenderUITree(canvas, card, layout, theme, textures, nullptr, cache);
}

} // namespace ui
