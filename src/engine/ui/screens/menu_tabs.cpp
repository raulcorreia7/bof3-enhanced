#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"
#include "engine/input/keybindings.h"
#include "engine/layout/hud_layout.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/menu_internal.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/ui_skin.h"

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
using namespace runtime;

namespace
{
using detail::ActiveFocusIndex;
using detail::ActiveMenuScroll;
using detail::ActiveRows;
using detail::ActiveTabIndex;
using detail::CachedLayoutMatches;
using detail::ComputeLayoutInto;
using detail::DescribeFocus;
using detail::EnsureCacheBuffer;
using detail::GridActionLabel;
using detail::kDouble;
using detail::kFont;
using detail::kGameMetrics;
using detail::kHalf;
using detail::kModernMetrics;
using detail::kRadiusFrac;
using detail::kRowBoundaryEpsilon;
using detail::MenuFocus;
using detail::MetricsFor;
using detail::RowHeight;
using detail::ScrollToFitRow;
using detail::StyleMetrics;

constexpr float kGameGlyphBaseH = 12.0F;
constexpr float kArrowW = 1.5F;
constexpr float kFooterHeightFrac = 1.7F;
constexpr float kHelpHeightFrac = 1.55F;
constexpr float kRowInnerPadFrac = 0.8F;
constexpr float kTrackTopFrac = 0.4F;
constexpr float kTrackBottomFrac = 0.6F;
constexpr float kDialogMaxWidthFrac = 0.72F;
constexpr float kDialogPreviewMaxWidthFrac = 0.42F;
constexpr float kDialogWidthFontMult = 26.0F;
constexpr float kDialogPadXFrac = 2.0F;
constexpr float kDialogLineHeightFrac = 1.38F;
constexpr float kDialogChromeHeightFrac = 5.2F;
constexpr float kDialogBtnGapFrac = 3.0F;
constexpr float kDialogBtnOffsetFrac = 3.1F;
constexpr float kDialogBtnHeightFrac = 2.2F;
constexpr float kGridBarHeightFrac = 2.1F;
constexpr float kGridGapFrac = 0.6F;
constexpr float kTitleOffsetXFrac = 0.4F;
constexpr float kTitleOffsetYFrac = 0.3F;
constexpr float kTabTextOffsetXFrac = 0.8F;
constexpr float kGameTabPadPx = 4.0F;
constexpr float kGameIconSizePx = 8.0F;
constexpr float kGameCursorClearancePx = 7.0F;
constexpr float kGameColumnGapFrac = 0.6F;
constexpr float kPreviewOpacity = 0.86F;
constexpr float kPreviewValueShare = 0.36F;
constexpr float kPreviewColumnGap = 0.28F;
constexpr float kPreviewArrowWidth = 1.0F;
constexpr float kPreviewFontColumns = 24.0F;
constexpr float kNarrowColumns = 28.0F;
constexpr float kSwitchWidth = 3.8F;
constexpr float kSwitchHeight = 1.36F;
constexpr float kPackGap = 0.36F;
constexpr float kBadgeFontScale = 0.72F;
constexpr float kSliderGapFrac = 0.6F;
constexpr std::size_t kSearchTypingHintCount = 2U;

constexpr std::size_t kTabIconPlay = 6U;
constexpr std::size_t kTabIconGameplay = 9U;
constexpr std::size_t kTabIconDisplay = 10U;
constexpr std::size_t kTabIconSound = 15U;
constexpr std::size_t kTabIconControls = 8U;
constexpr std::size_t kTabIconDeveloper = 14U;
constexpr std::array<std::size_t, kMaxMenuTabs> kTabIconIds = {
    kTabIconPlay,  kTabIconGameplay, kTabIconDisplay,
    kTabIconSound, kTabIconControls, kTabIconDeveloper,
};

Rect ClipRect(const Rect& r, const Rect& to) noexcept
{
    return {std::max(r.x0, to.x0), std::max(r.y0, to.y0), std::min(r.x1, to.x1),
            std::min(r.y1, to.y1)};
}

struct VisibleRowMeasure
{
    std::size_t row_idx = 0U;
    Rect full{};
    float value_text_w = 0.0F;
    float label_w = 0.0F;
    float raw_label_w = 0.0F;
    float badge_w = 0.0F;
    std::string detail_text{};
    bool has_detail_text = false;
};

float RowBadgeWidth(const Canvas& c, const Row& r, float font)
{
    return MeasureBadgeList(c, r.badges, font * kBadgeFontScale);
}

float ValueTextWidth(const Canvas& c, const Row& r, float f, const ui::UITheme& ui_theme,
                     std::string* detail_out = nullptr, bool* has_detail_out = nullptr)
{
    if (r.kind != Row::Kind::Value)
    {
        float dw = 0.0F;
        if (r.detail)
        {
            std::string detail = r.detail();
            dw = MeasureUIText(c, detail, f, ui_theme).x;
            if (detail_out != nullptr)
            {
                *detail_out = std::move(detail);
            }
            if (has_detail_out != nullptr)
            {
                *has_detail_out = true;
            }
        }
        const bool has_arrow = r.kind == Row::Kind::Link || r.kind == Row::Kind::Expander;
        return has_arrow ? dw + (f * kArrowW) : dw;
    }
    float w = 0.0F;
    if (r.options.empty())
    {
        for (const int v : {r.min, r.max})
        {
            w = std::max(w, MeasureUIText(c, r.ValueText(v), f, ui_theme, true).x);
        }
        return w;
    }
    for (const std::string& o : r.options)
    {
        w = std::max(w, MeasureUIText(c, o, f, ui_theme, true).x);
    }
    return w;
}

float GameCursorGutter(const ui::UITheme& ui_theme, float scale)
{
    return scale *
           (std::max(detail::GameCursorWidth(ui_theme), kGameIconSizePx) + kGameCursorClearancePx);
}

float MenuRowsHeight(std::span<const Row> rows, float f, bool gs, float row_scale = 1.0F)
{
    float height = 0.0F;
    for (const Row& row : rows)
    {
        height += RowHeight(row, f, gs, row_scale);
    }
    return height;
}

float TwoLineHelpHeight(const Canvas& c, float f, const UITheme& theme)
{
    constexpr float kHelpPadY = 0.60F;
    const float hf = f * MetricsFor(theme.HasGameStyle()).help_font_scale;
    const float line_h = MeasureUIText(c, "Ag", hf, theme).y;
    constexpr float kFrameClearancePx = 4.0F;
    const float clearance =
        theme.HasGameStyle() ? static_cast<float>(GamePixelScale(c)) * kFrameClearancePx : 0.0F;
    return kDouble * (line_h + std::max(clearance, f * kHelpPadY));
}

void LayoutGamePanelRegions(const Canvas& c, Layout& lay, const Model& model, const MenuState& st,
                            const ui::UITheme& ui_theme, float sf, float label_w, float frame_inset,
                            float tab_units)
{
    constexpr float kBarPadPx = 10.0F;
    constexpr float kFullBarEm = 1.65F;
    constexpr float kGameScrollGapPx = 3.0F;
    constexpr float kEmblemHeight = 3.5F;
    const float f = lay.font;
    const float inner = frame_inset + (sf * kDouble);
    const float rail_pad =
        GameCursorGutter(ui_theme, sf) + (sf * kGameTabPadPx * kDouble) + (inner * kDouble);
    const float rail_w = std::min(label_w + rail_pad, lay.panel.W() * kGameMetrics.rail_max_frac);
    const float emblem_h = ui_theme.emblem.front() == 0 ? 0.0F : f * kEmblemHeight;
    const float tabs_h = (tab_units * f) + emblem_h;
    const bool has_sub_header =
        model.in_subpage && (!model.sub_title.empty() || !model.sub_breadcrumb.empty());
    const float sub_header_h = has_sub_header ? f * kGameMetrics.header_h : 0.0F;
    const float rows_h =
        MenuRowsHeight(ActiveRows(model, st), f, true, lay.row_scale) + sub_header_h;
    const bool grid_layout = model.in_subpage && model.page_layout == PageLayoutKind::Grid;
    const float min_bar_h = f + (sf * kBarPadPx);
    const float full_bar_h = std::max({min_bar_h, f * kFullBarEm, f + (frame_inset * kDouble)});
    const float gap = std::max(sf * 5.0F, 6.0F);
    const float min_body_h =
        (static_cast<float>(std::min(model.tab_count, static_cast<int>(kMaxMenuTabs)) + 1) * f) +
        (inner * kDouble);
    const float max_bar_h =
        std::max(min_bar_h, (lay.panel.H() - min_body_h - (gap * kDouble)) * kHalf);
    const float bar_h = std::min(full_bar_h, max_bar_h);
    // Leave room for the breadcrumb, a section heading and one selectable row.
    const float min_list_h = sub_header_h + f * (kGameMetrics.header_h + kGameMetrics.row_h);
    const float available =
        lay.panel.H() - bar_h - (gap + inner) * kDouble - std::max(tabs_h, min_list_h);
    const float help_h = std::max(bar_h, std::min(available, TwoLineHelpHeight(c, f, ui_theme)));
    const float chrome_h = help_h + bar_h + (gap * kDouble);
    const float panel_h = lay.panel.H();
    const float body_h = std::max(0.0F, panel_h - chrome_h);
    const float rail_h = std::min(body_h, tabs_h + (inner * kDouble));
    const float top = lay.panel.y0;
    const float bottom = lay.panel.y1;
    lay.help_bar = {lay.panel.x0, top, lay.panel.x1, std::min(bottom, top + help_h)};
    lay.footer = {lay.panel.x0, std::max(top, bottom - bar_h), lay.panel.x1, bottom};
    const float body_y = lay.help_bar.y1 + gap;
    const float body_bottom = std::max(body_y, lay.footer.y0 - gap);
    lay.rail = {lay.panel.x0, body_y, lay.panel.x0 + rail_w,
                std::min(body_bottom, body_y + rail_h)};
    lay.list_frame = {lay.rail.x1 + gap, body_y, lay.panel.x1, body_bottom};
    if (has_sub_header && model.page_layout == PageLayoutKind::List)
    {
        const float list_h = std::ceil(std::max(rows_h, tabs_h) + (inner * kDouble));
        lay.list_frame.y1 = std::min(body_bottom, body_y + list_h);
    }
    lay.scrollbar = {lay.list_frame.x1 - inner - frame_inset, body_y + inner,
                     lay.list_frame.x1 - inner, lay.list_frame.y1 - inner};
    lay.list = {lay.list_frame.x0 + inner, body_y + inner, lay.list_frame.x1 - inner,
                lay.list_frame.y1 - inner};
    if (!grid_layout && rows_h > lay.list.H() + kRowBoundaryEpsilon)
    {
        lay.list.x1 = lay.scrollbar.x0 - (sf * kGameScrollGapPx);
    }
}

void LayoutTouchPanels(const Canvas& c, Layout& lay, const Model& model, bool gs)
{
    // SDL can supply logical points or physical pixels. Use the short edge as a density
    // floor on phones and reserve the platform safe area before laying out controls.
    constexpr float kMinTarget = 48.0F;
    constexpr float kPhoneAspect = 1.7F;
    constexpr float kPhoneRows = 8.0F;
    constexpr float kTabletRows = 14.0F;
    constexpr float kStackedHeight = 1.7F;
    constexpr float kBodyEm = 0.35F;
    constexpr float kMaxBodyEm = 0.42F;
    constexpr float kGapEm = 0.4F;
    constexpr float kBackWidthEm = 5.0F;
    constexpr float kHelpHeightEm = 3.2F;
    constexpr float kInset = 0.05F;
    const auto& frame = c.Frame();
    const float edge = std::min(frame.size.x, frame.size.y);
    const bool phone = std::max(frame.size.x, frame.size.y) >= kPhoneAspect * edge;
    const float target = std::max(kMinTarget, edge / (phone ? kPhoneRows : kTabletRows));
    const float f = std::clamp(lay.font, target * kBodyEm, target * kMaxBodyEm);
    const float gap = std::ceil(f * kGapEm);
    lay.panel = ClipRect(frame.Safe(), frame.Window().Inset(edge * kInset));
    const Rect panel = lay.panel;
    const float margin = std::ceil(f * kHalf);
    const bool narrow = panel.W() < f * kNarrowColumns;
    lay.touch_target = target;
    lay.font = f;
    lay.row_scale = (narrow ? kStackedHeight : 1.0F) * target / (MetricsFor(gs).row_h * f);
    const float bar_bottom = panel.y0 + std::ceil(kHelpHeightEm * f);
    lay.back = {panel.x0, panel.y0, panel.x0 + f * kBackWidthEm, bar_bottom};
    lay.footer = lay.back;
    lay.help_bar = {lay.back.x1 + gap, panel.y0, panel.x1, bar_bottom};
    float top = bar_bottom + gap;
    if (!model.in_subpage && model.tab_count > 0)
    {
        const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
        const int columns = narrow ? std::min(count, 3) : count;
        const int bands = (count + columns - 1) / columns;
        const float width = (panel.W() - kDouble * margin) / static_cast<float>(columns);
        lay.rail = {panel.x0, top, panel.x1,
                    top + target * static_cast<float>(bands) + kDouble * margin};
        for (int i = 0; i < count; ++i)
        {
            const float x = panel.x0 + margin + width * static_cast<float>(i % columns);
            const float y = top + margin + target * static_cast<float>(i / columns);
            lay.tabs[static_cast<std::size_t>(i)] = {x, y, x + width, y + target};
        }
        top = lay.rail.y1 + gap;
    }
    lay.list_frame = {panel.x0, top, panel.x1, panel.y1};
    lay.list = lay.list_frame.Inset(margin);
    if (!model.IsGridPage())
    {
        lay.scrollbar = {lay.list.x1 - gap, lay.list.y0, lay.list.x1, lay.list.y1};
        lay.list.x1 = lay.scrollbar.x0 - gap;
    }
}

void LayoutModernPanelRegions(Layout& lay, float f, float rail_w, float pad)
{
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (f * kFooterHeightFrac),
                  lay.panel.x1 - pad, lay.panel.y1 - pad};
    lay.help_bar = {lay.panel.x0 + pad, lay.footer.y0 - (f * kHelpHeightFrac) - (pad * kHalf),
                    lay.panel.x1 - pad, lay.footer.y0 - (pad * kHalf)};
    lay.rail = {lay.panel.x0 + pad, lay.panel.y0 + pad, lay.panel.x0 + pad + rail_w,
                lay.help_bar.y0 - (pad * kHalf)};
    lay.list = {lay.rail.x1 + pad, lay.rail.y0, lay.panel.x1 - pad, lay.rail.y1};
    lay.list_frame = lay.list;
}

Rect PanelRect(const Canvas& c, bool gs, bool handheld)
{
    const Rect safe = c.Frame().Safe();
    const float aspect = safe.H() > 0.0F ? (safe.W() / safe.H()) : runtime::kReferenceAspect4x3;
    const runtime::ResolvedHUDLayout hud_layout = ResolveActiveHUDLayout(aspect);
    return ComputeMenuPanelRect(c.Frame(), handheld, gs, static_cast<float>(GamePixelScale(c)),
                                hud_layout.menu_frame_width);
}

Rect SliderTrackRect(const Layout& lay, const Rect& value, const Rect& full)
{
    const float tw = lay.slider_track_w;
    if (tw <= 0.0F)
    {
        return {};
    }
    const float x1 = value.x0 - (lay.font * kSliderGapFrac);
    const float h = full.H();
    return {x1 - tw, full.y0 + (h * kTrackTopFrac), x1, full.y0 + (h * kTrackBottomFrac)};
}

Rect LayoutRowValue(RowBox& box, const Layout& lay, const Row& row, const Rect& full, float text_w,
                    float row_value_col_w)
{
    const bool dock = !lay.preview.Empty();
    const float vx1 = full.x1 - lay.font * (dock ? kPreviewColumnGap : kRowInnerPadFrac);
    if (row.kind != Row::Kind::Value)
    {
        const float col_w = text_w > 0.0F ? row_value_col_w : 0.0F;
        return {vx1 - col_w, full.y0, vx1, full.y1};
    }

    const float aw = lay.font * (dock ? kPreviewArrowWidth : kArrowW);
    const float measured = row_value_col_w > 0.0F ? row_value_col_w : text_w + (kDouble * aw);
    const float vw =
        row.IsEditableValue() ? std::max(measured, lay.touch_target * kDouble) : measured;
    const Rect value{vx1 - vw, full.y0, vx1, full.y1};
    box.arrow_l = {value.x0, full.y0, value.x0 + aw, full.y1};
    box.arrow_r = {value.x1 - aw, full.y0, value.x1, full.y1};
    if (row.slider)
    {
        box.track = SliderTrackRect(lay, value, full);
    }
    return value;
}

float DynamicRowValueWidth(const Layout& lay, const Row& r, float full_x1, float left_x,
                           float own_label_w, float text_w, bool gs) noexcept
{
    if (!lay.preview.Empty())
    {
        return lay.value_col_w;
    }
    const float f = lay.font;
    const float need = r.kind == Row::Kind::Value ? text_w + (kDouble * f * kArrowW) : text_w;
    if (!gs && need <= lay.value_col_w)
    {
        return lay.value_col_w;
    }
    const float vx1 = full_x1 - (f * kRowInnerPadFrac);
    const float track_area =
        (r.slider && lay.slider_track_w > 0.0F) ? lay.slider_track_w + (f * kSliderGapFrac) : 0.0F;
    const float gap = gs ? (f * kDouble * kGameColumnGapFrac) : f;
    const float avail = vx1 - (left_x + own_label_w + gap + track_area);
    if (need <= lay.value_col_w)
    {
        // A short value can lend space to a long label without moving the right edge.
        return std::clamp(avail, need, lay.value_col_w);
    }
    return std::max(lay.value_col_w, std::min(need, avail));
}

bool LayoutStackedValue(RowBox& box, const Layout& lay, const Row& row, float left, float text_w)
{
    const float f = lay.font;
    if (lay.touch_target <= 0.0F || box.row.H() <= lay.touch_target + 1.0F ||
        row.kind != Row::Kind::Value)
    {
        return false;
    }
    const float split = box.row.y1 - lay.touch_target;
    const Rect control{left, split, box.row.x1, box.row.y1};
    const float available = control.W() - f * kRowInnerPadFrac;
    const float preferred = std::max(kDouble * lay.touch_target, text_w + kDouble * f * kArrowW);
    const float width = row.slider ? std::min(preferred, available) : available;
    box.label = {left, box.row.y0, control.x1 - f * kHalf, split};
    box.value = LayoutRowValue(box, lay, row, control, text_w, width);
    if (row.slider)
    {
        const float h = control.H();
        box.track = {left, split + h * kTrackTopFrac, box.value.x0 - f * kSliderGapFrac,
                     split + h * kTrackBottomFrac};
    }
    return true;
}

RowBox BuildRowBox(const Canvas& c, const Layout& lay, const Row& r, VisibleRowMeasure& measured,
                   const ui::UITheme& ui_theme)
{
    const float f = lay.font;
    const bool gs = ui_theme.HasGameStyle();
    const StyleMetrics& sm = MetricsFor(gs);
    const auto sf = static_cast<float>(GamePixelScale(c));
    constexpr float kIndentEm = 0.85F;
    const float cursor_inset = gs ? GameCursorGutter(ui_theme, sf) : f * sm.cursor_inset;
    const float left_x =
        measured.full.x0 + cursor_inset + (static_cast<float>(r.indent) * f * kIndentEm);
    RowBox b;
    b.index = static_cast<int>(measured.row_idx);
    b.row = ClipRect(measured.full, lay.list);
    if (!r.pack.type.empty())
    {
        const float right = b.row.x1 - f * kHalf;
        b.value = {right - f * kSwitchWidth, b.row.y0, right, b.row.y1};
        b.label = {left_x, b.row.y0, b.value.x0 - f * kPackGap, b.row.y1};
        return b;
    }
    if (r.kind == Row::Kind::Header)
    {
        return b;
    }
    if (LayoutStackedValue(b, lay, r, left_x, measured.value_text_w))
    {
        return b;
    }
    const float badge_w = measured.badge_w;
    const float own_label_w = measured.raw_label_w + badge_w;
    const float text_w = measured.value_text_w;
    const float row_vw =
        DynamicRowValueWidth(lay, r, measured.full.x1, left_x, own_label_w, text_w, gs);
    const Rect value = LayoutRowValue(b, lay, r, measured.full, text_w, row_vw);
    float label_end = (b.track.Empty() ? value.x0 : b.track.x0) - f;
    if (gs && !value.Empty())
    {
        const float track_area =
            !b.track.Empty() ? lay.slider_track_w + (f * kSliderGapFrac) : 0.0F;
        const bool dock = !lay.preview.Empty();
        const float column_gap = f * (dock ? kPreviewColumnGap : kGameColumnGapFrac);
        b.divider_x = std::floor(value.x0 - (dock ? 0.0F : track_area) - column_gap);
        label_end = b.divider_x - column_gap - (dock ? track_area : 0.0F);
    }
    const float lim = std::max(left_x, label_end - badge_w);
    b.badge_right = label_end;
    b.value = ClipRect(value, lay.list);
    b.label =
        ClipRect({left_x, measured.full.y0,
                  core::math::Clamp(left_x + measured.raw_label_w, left_x, lim), measured.full.y1},
                 lay.list);
    b.detail_text = std::move(measured.detail_text);
    b.has_detail_text = measured.has_detail_text;
    return b;
}

float ModernSliderTrackWidth(std::span<const Row> rows, std::span<const VisibleRowMeasure> visible,
                             const Layout& lay)
{
    constexpr float kMinTrackEm = 3.0F;
    const float f = lay.font;
    const float label_x = lay.list.x0 + (f * kModernMetrics.cursor_inset);
    const float track_x1 =
        lay.list.x1 - (f * kRowInnerPadFrac) - lay.value_col_w - (f * kSliderGapFrac);
    float tw = lay.list.W() * kModernMetrics.slider_frac;
    for (const VisibleRowMeasure& m : visible)
    {
        const Row& r = rows[m.row_idx];
        if (r.kind == Row::Kind::Value && r.slider)
        {
            tw = std::min(tw, track_x1 - (label_x + m.raw_label_w + f));
        }
    }
    return tw < f * kMinTrackEm ? 0.0F : tw;
}

void FitGameValueColumns(const Canvas& c, Layout& lay, const ui::UITheme& ui_theme, float label_w,
                         bool has_slider)
{
    constexpr float kMinValueTextEm = 3.0F;
    constexpr float kMinTrackEm = 3.0F;
    constexpr float kMinValueFloorFrac = 0.34F;
    const float f = lay.font;
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float column_padding = f * (kRowInnerPadFrac + (kDouble * kGameColumnGapFrac));
    const float value_room =
        lay.list.W() - GameCursorGutter(ui_theme, sf) - label_w - column_padding - sf;
    const float min_value_w =
        std::max(f * ((kDouble * kArrowW) + kMinValueTextEm),
                 std::min(lay.value_col_w, lay.list.W() * kMinValueFloorFrac));
    lay.value_col_w = std::min(lay.value_col_w, std::max(value_room, min_value_w));
    if (has_slider)
    {
        const float track_room = value_room - lay.value_col_w - (f * kSliderGapFrac);
        const float track_w = std::min(lay.list.W() * kGameMetrics.slider_frac, track_room);
        lay.slider_track_w = track_w >= f * kMinTrackEm ? track_w : 0.0F;
    }
}

struct ValueColumnMetrics
{
    float value_w = 0.0F;
    float label_w = 0.0F;
    bool has_slider = false;
};

ValueColumnMetrics MeasureVisibleColumnMetrics(const Canvas& c, std::span<const Row> rows,
                                               std::span<VisibleRowMeasure> visible, float font,
                                               bool game_style, const ui::UITheme& ui_theme)
{
    ValueColumnMetrics metrics;
    for (VisibleRowMeasure& m : visible)
    {
        const Row& r = rows[m.row_idx];
        if (r.kind == Row::Kind::Header)
        {
            continue;
        }
        m.badge_w = RowBadgeWidth(c, r, font);
        m.raw_label_w = MeasureUIText(c, r.label, font, ui_theme).x;
        m.label_w = m.raw_label_w + m.badge_w;
        m.value_text_w = ValueTextWidth(c, r, font, ui_theme, &m.detail_text, &m.has_detail_text);
        metrics.value_w =
            std::max(metrics.value_w, r.kind == Row::Kind::Value
                                          ? m.value_text_w + (kDouble * font * kArrowW)
                                          : m.value_text_w);
        if (game_style && (r.kind != Row::Kind::Action || m.value_text_w > 0.0F))
        {
            metrics.label_w = std::max(metrics.label_w, m.label_w);
        }
        metrics.has_slider |= r.kind == Row::Kind::Value && r.slider;
    }
    return metrics;
}

void MeasureValueColumns(const Canvas& c, std::span<const Row> rows,
                         std::span<VisibleRowMeasure> visible, Layout& lay,
                         const ui::UITheme& ui_theme)
{
    constexpr float kMaxValueColFrac = 0.52F;
    const bool gs = ui_theme.HasGameStyle();
    const ValueColumnMetrics metrics =
        MeasureVisibleColumnMetrics(c, rows, visible, lay.font, gs, ui_theme);
    if (!lay.preview.Empty())
    {
        // Keep one divider as rows scroll, including settings with short values and sliders.
        lay.value_col_w = lay.list.W() * kPreviewValueShare;
        lay.slider_track_w = metrics.has_slider ? ModernSliderTrackWidth(rows, visible, lay) : 0.0F;
        return;
    }
    lay.value_col_w = std::min(metrics.value_w, lay.list.W() * kMaxValueColFrac);
    if (gs)
    {
        FitGameValueColumns(c, lay, ui_theme, metrics.label_w, metrics.has_slider);
    }
    else if (metrics.has_slider)
    {
        lay.slider_track_w = ModernSliderTrackWidth(rows, visible, lay);
    }
}

struct DrawCtx
{
    const Canvas& canvas;
    const ui::UITheme& theme;
    float font;
    float radius;
    float alpha;
    MenuFocus focus;
    const Localization* localization;
    bool dock;
    bool touch;

    [[nodiscard]] float RowFont(std::string_view text, float width) const
    {
        return dock ? font : FitLabelSize(canvas, text, font, width, theme);
    }

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const
    {
        return localization != nullptr ? localization->Text(id, fallback) : fallback;
    }

    [[nodiscard]] Color32 Col(Color4 v) const { return Color(v, alpha); }

    [[nodiscard]] float CenterTextY(float cy, std::string_view s, float sz = 0.0F) const
    {
        return cy - (MeasureUIText(canvas, s, sz > 0.0F ? sz : font, theme).y * kHalf);
    }
};

float DrawTabIcon(const DrawCtx& ctx, const Rect& r, int idx, int px, bool focused)
{
    const auto sf = static_cast<float>(px);
    const float cy = (r.y0 + r.y1) * kHalf;
    const float gutter = GameCursorGutter(ctx.theme, sf);
    if (focused)
    {
        DrawCursorSprite(ctx.canvas, {r.x0 + gutter, cy}, ctx.font, ctx.theme, ctx.alpha);
    }
    else
    {
        const float icon_half = (kGameIconSizePx * sf) * kHalf;
        const float icon_x = r.x0 + (gutter * kHalf) - icon_half;
        DrawGameIcon8(ctx.canvas, {icon_x, cy - icon_half},
                      kTabIconIds[static_cast<std::size_t>(idx) % kMaxMenuTabs], px, ctx.theme,
                      ctx.alpha);
    }
    return r.x0 + gutter + (sf * kGameTabPadPx);
}

void DrawTabBackground(const DrawCtx& ctx, const Rect& r, float sf, bool active, bool focused,
                       bool hovered)
{
    if (ctx.theme.HasGameStyle())
    {
        DrawGameSubBox(ctx.canvas, r, ctx.theme, ctx.alpha, active, false);
        if (hovered && !active)
        {
            ctx.canvas.Fill(r.Inset(sf), ctx.Col(ctx.theme.accent_tint));
        }
    }
    else if (active || hovered)
    {
        DrawUIBox(ctx.canvas, r, ctx.theme, ctx.alpha, ctx.radius, focused || hovered);
    }
}

void DrawSingleTab(const DrawCtx& ctx, const Rect& r, const std::string& name, int idx, bool active,
                   bool tab_focused, bool hovered)
{
    const bool gs = ctx.theme.HasGameStyle();
    const int px = GamePixelScale(ctx.canvas);
    const auto sf = static_cast<float>(px);
    const bool focused = active && tab_focused;
    DrawTabBackground(ctx, r, sf, active, focused, hovered);
    float tx = ctx.touch ? r.x0
                         : (gs ? DrawTabIcon(ctx, r, idx, px, focused)
                               : r.x0 + (ctx.font * kTabTextOffsetXFrac));
    const float max_w = std::max(1.0F, r.x1 - tx - (gs ? sf * kGameTabPadPx : 0.0F));
    const std::string fit = FitUIText(ctx.canvas, name, ctx.font, max_w, ctx.theme, true);
    const Vec2 t = MeasureUIText(ctx.canvas, fit, ctx.font, ctx.theme, true);
    if (ctx.touch)
    {
        tx = r.Centre().x - t.x * kHalf;
    }
    const Color4 inactive_col = gs ? ctx.theme.text_primary : ctx.theme.text_secondary;
    const Color4 active_col = gs ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUIText(ctx.canvas, {tx, r.y0 + ((r.H() - t.y) * kHalf)}, ctx.font,
               active ? active_col : inactive_col, ctx.alpha, fit, ctx.theme, true, gs && active);
    ctx.canvas.Note(ProbeKind::Label, "tab", {tx, r.y0, tx + t.x, r.y1});
}

void DrawEmblem(const DrawCtx& ctx, Rect rail, float top)
{
    if (ctx.theme.emblem.front() == 0)
    {
        return;
    }
    constexpr auto kSide = ui::UITheme::kEmblemSize;
    const float step =
        std::floor(std::min({rail.W(), rail.y1 - top, ctx.font * 4.0F}) / (kSide + 2U));
    if (step < 1.0F)
    {
        return;
    }
    const std::array palette{ctx.theme.accent, ctx.theme.text_primary, ctx.theme.danger};
    const float left = std::floor(rail.x0 + ((rail.W() - (step * kSide)) * kHalf));
    const float start = std::floor(top + ((rail.y1 - top - (step * kSide)) * kHalf));
    for (std::size_t i = 0; i < ctx.theme.emblem.size(); ++i)
    {
        const char pixel = ctx.theme.emblem[i];
        if (pixel >= '1' && pixel <= '3')
        {
            const auto row = i / kSide;
            const auto column = i % kSide;
            const float x = left + (static_cast<float>(column) * step);
            const float y = start + (static_cast<float>(row) * step);
            ctx.canvas.Fill({x, y, x + step, y + step},
                            ctx.Col(palette[static_cast<std::size_t>(pixel - '1')]));
        }
    }
}

void DrawTabBack(const DrawCtx& ctx, const Rect& back, const MenuState& st, Vec2 mouse)
{
    const bool hovered = !st.dialog && back.Contains(mouse);
    DrawUIBox(ctx.canvas, back, ctx.theme, ctx.alpha, ctx.radius, hovered);
    const std::string_view text = st.search_typing ? ctx.Text("menu.hint.cancel", "Cancel")
                                                   : ctx.Text("menu.hint.back", "Back");
    const std::string label =
        FitUIText(ctx.canvas, text, ctx.font, back.W() - ctx.font, ctx.theme, true);
    const float width = MeasureUIText(ctx.canvas, label, ctx.font, ctx.theme, true).x;
    const float y = (back.y0 + back.y1) * kHalf;
    DrawUIText(ctx.canvas, {back.x0 + ((back.W() - width) * kHalf), ctx.CenterTextY(y, label)},
               ctx.font, ctx.theme.text_primary, ctx.alpha, label, ctx.theme, true);
    ctx.canvas.Note(ProbeKind::Label, "menu-back", back);
}

float DrawRailTitle(const DrawCtx& ctx, const Layout& lay, std::string_view title, bool gs)
{
    const Rect& first = lay.tabs.front();
    const float inset = gs ? first.x0 - lay.rail.x0 : ctx.font * kTitleOffsetXFrac;
    const float width = std::max(1.0F, lay.rail.W() - (inset * kDouble));
    const auto label = FitUIText(ctx.canvas, title, ctx.font, width, ctx.theme, true);
    float tx = lay.rail.x0 + inset;
    float ty = lay.rail.y0 + (ctx.font * kTitleOffsetYFrac);
    if (gs)
    {
        const float text_w = MeasureUIText(ctx.canvas, label, ctx.font, ctx.theme, true).x;
        tx += (width - text_w) * kHalf;
        ty = ctx.CenterTextY((lay.rail.y0 + inset + first.y0) * kHalf, label);
    }
    DrawUIText(ctx.canvas, {tx, ty}, ctx.font, ctx.theme.accent, ctx.alpha, label, ctx.theme, true);
    return ty;
}

void DrawRootTabRail(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
                     int active_tab, float title_y, bool gs)
{
    const Vec2 mouse = ctx.canvas.Input().mouse_pos;
    if (!gs && model.vanilla)
    {
        const float bf = ctx.font * kBadgeFontScale;
        const float bw = MeasurePillBadge(ctx.canvas, "Vanilla", bf);
        DrawPillBadge(ctx.canvas, {lay.rail.x1 - bw, title_y}, "Vanilla", bf, ctx.theme.card_active,
                      ctx.theme.accent, ctx.alpha);
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        const auto index = static_cast<std::size_t>(i);
        const Rect& tab = lay.tabs[index];
        DrawSingleTab(ctx, tab, model[index].name, i, i == active_tab, st.in_tabs,
                      !st.dialog && tab.Contains(mouse));
    }
    if (!ctx.touch && count > 0)
    {
        DrawEmblem(ctx, lay.rail, lay.tabs[static_cast<std::size_t>(count - 1)].y1);
    }
}

void DrawTabs(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
              std::string_view title)
{
    const bool gs = ctx.theme.HasGameStyle();
    if (st.Previewing() && !st.in_tabs)
    {
        if (model.in_subpage)
        {
            DrawTabBack(ctx, lay.back, st, ctx.canvas.Input().mouse_pos);
        }
        std::string text;
        if (st.tab_id != "display")
        {
            text = "LIVE PREVIEW";
        }
        else if (st.showing_before)
        {
            text = "BEFORE";
        }
        else if (st.compare_mode == CompareMode::Split)
        {
            const std::string_view left =
                st.compare_ref_label.empty() ? std::string_view{"Before"} : st.compare_ref_label;
            const std::string_view right =
                st.compare_draft_label.empty() ? std::string_view{"After"} : st.compare_draft_label;
            text = std::string(left) + " | " + std::string(right);
        }
        else
        {
            text = "DRAFT   Hold to compare";
        }
        DrawUIBox(ctx.canvas, lay.preview, ctx.theme, ctx.alpha, ctx.radius, st.showing_before);
        const auto label =
            FitUIText(ctx.canvas, text, ctx.font, lay.preview.W() - ctx.font, ctx.theme);
        DrawUIText(ctx.canvas,
                   {lay.preview.x0 + ctx.font * kHalf,
                    ctx.CenterTextY((lay.preview.y0 + lay.preview.y1) * kHalf, label)},
                   ctx.font, ctx.theme.accent, ctx.alpha, label, ctx.theme);
        ctx.canvas.Note(ProbeKind::Label, "live-preview", lay.preview);
        return;
    }
    if (ctx.touch)
    {
        DrawTabBack(ctx, lay.back, st, ctx.canvas.Input().mouse_pos);
        if (model.in_subpage)
        {
            return;
        }
    }
    if (gs)
    {
        DrawGameWindow(ctx.canvas, lay.rail, ctx.theme, ctx.alpha, 0);
    }
    const bool is_sub = model.in_subpage;
    const int active_tab = ActiveTabIndex(model, st);
    if (is_sub && model.tab_count > 0)
    {
        title = model[static_cast<std::size_t>(active_tab)].name;
    }
    const float title_y = ctx.touch ? lay.rail.y0 : DrawRailTitle(ctx, lay, title, gs);
    if (is_sub)
    {
        const Vec2 mouse = ctx.canvas.Input().mouse_pos;
        DrawTabBack(ctx, lay.back, st, mouse);
        DrawEmblem(ctx, lay.rail, lay.back.y1);
        return;
    }
    DrawRootTabRail(ctx, lay, model, st, active_tab, title_y, gs);
}

void DrawValueRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused, bool hovered,
                  bool editing)
{
    const int v = r.get ? r.get() : r.min;
    std::string text = r.ValueText(v);
    const bool arrows = r.enabled && (ctx.touch || editing || hovered) && r.IsEditableValue() &&
                        r.HardMax() > r.HardMin();
    Rect left = b.arrow_l;
    Rect right = b.arrow_r;
    if (ctx.dock)
    {
        if (!arrows)
        {
            left.x1 = left.x0;
            right.x0 = right.x1;
        }
        text = FitUIText(ctx.canvas, text, ctx.font, right.x0 - left.x1, ctx.theme, true);
    }
    const double span = std::max(1.0, static_cast<double>(r.max) - static_cast<double>(r.min));
    const float frac = core::math::Clamp(
        static_cast<float>((static_cast<double>(v) - static_cast<double>(r.min)) / span), 0.0F,
        1.0F);
    DrawStepperValue(ctx.canvas,
                     StepperValueSpec{
                         .row = ctx.touch ? b.value : b.row,
                         .value = b.value,
                         .arrow_l = left,
                         .arrow_r = right,
                         .track = b.track,
                         .label = r.label,
                         .value_text = text,
                         .font = ctx.font,
                         .radius = ctx.radius,
                         .alpha = ctx.alpha,
                         .slider_fraction = frac,
                         .has_slider = r.slider,
                         .show_arrows = arrows,
                         .at_min = v <= r.HardMin(),
                         .at_max = v >= r.HardMax(),
                         .focused = focused,
                         .hovered = ctx.touch || hovered,
                         .editing = editing,
                     },
                     ctx.theme);
}

void DrawExpanderIndicator(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy,
                           bool focused)
{
    constexpr std::size_t kSymDown = 1U;
    constexpr std::size_t kSymRight = 5U;
    constexpr float kExpPadPx = 2.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const std::size_t sym = r.expanded ? kSymDown : kSymRight;
    if (gs && sym < ctx.theme.font_symbols.size() && ctx.theme.font_symbols[sym].Valid())
    {
        const runtime::SkinUvRect& uv = ctx.theme.font_symbols[sym];
        const auto sf = static_cast<float>(GameFontScale(ctx.canvas, ctx.font));
        const float w = static_cast<float>(uv.width) * sf;
        const float h = static_cast<float>(uv.height) * sf;
        const float x0 = std::floor(b.value.x1 - w - (sf * kExpPadPx));
        const float y0 = std::floor(cy - (h * kHalf) - (focused ? sf : 0.0F));
        ctx.canvas.Image(ctx.theme.skin_tex, {x0, y0, x0 + w, y0 + h}, {uv.u0, uv.v0},
                         {uv.u1, uv.v1}, Color(ctx.theme.accent, ctx.alpha));
        return;
    }
    const char* glyph = r.expanded ? "v" : ">";
    const Vec2 gt = MeasureUIText(ctx.canvas, glyph, ctx.font, ctx.theme, true);
    DrawUIText(ctx.canvas, {b.value.x1 - gt.x, ctx.CenterTextY(cy, glyph)}, ctx.font,
               ctx.theme.accent, ctx.alpha, glyph, ctx.theme, true, gs && focused);
}

void DrawNonValueDetail(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    const bool lift = ctx.theme.HasGameStyle() && focused;
    const bool has_right_glyph = r.kind == Row::Kind::Link || r.kind == Row::Kind::Expander;
    if (r.detail)
    {
        const Color4 col = lift ? ctx.theme.accent : ctx.theme.text_secondary;
        const float arrow_w =
            has_right_glyph ? ctx.font * (ctx.dock ? kPreviewArrowWidth : kArrowW) : 0.0F;
        std::string fetched;
        const std::string& detail_src = b.has_detail_text ? b.detail_text : (fetched = r.detail());
        const float available = b.value.W() - arrow_w;
        const float font = ctx.RowFont(detail_src, available);
        const std::string d = FitUIText(ctx.canvas, detail_src, font, available, ctx.theme);
        const float dw = MeasureUIText(ctx.canvas, d, font, ctx.theme).x;
        const float dx = std::max(b.value.x0, ((b.value.x0 + b.value.x1 - arrow_w) - dw) * kHalf);
        DrawUIText(ctx.canvas, {dx, ctx.CenterTextY(cy, d, font)}, font, col, ctx.alpha, d,
                   ctx.theme, false, lift);
        ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    }
    if (!r.enabled)
    {
        return;
    }
    if (r.kind == Row::Kind::Expander)
    {
        DrawExpanderIndicator(ctx, b, r, cy, focused);
        return;
    }
    if (r.kind == Row::Kind::Link)
    {
        DrawChevron(ctx.canvas, {b.value.x1 - (ctx.font * kArrowW), b.row.y0, b.value.x1, b.row.y1},
                    1.0F, false, ctx.font, ctx.theme, ctx.alpha);
    }
}

void DrawHeaderRow(const DrawCtx& ctx, const RowBox& b, const Row& r)
{
    const float hf = ctx.font * MetricsFor(ctx.theme.HasGameStyle()).header_font_scale;
    DrawSectionHeader(ctx.canvas, b.row, r.label, hf, ctx.font * kRowInnerPadFrac, ctx.alpha,
                      ctx.theme, true, true);
}

void DrawRowBackground(const DrawCtx& ctx, const RowBox& b, float sf, bool focused)
{
    constexpr float kRowSeparatorOpacity = 0.55F;
    constexpr float kValueDividerOpacity = 0.65F;
    constexpr float kDivInsetPx = 4.0F;
    if (!ctx.theme.HasGameStyle())
    {
        DrawFocusFrame(ctx.canvas, b.row, ctx.theme, ctx.alpha, ctx.radius, focused);
        return;
    }
    if (focused)
    {
        DrawGameSubBox(ctx.canvas, b.row.Inset(sf), ctx.theme, ctx.alpha, true, false);
    }
    else
    {
        const float bottom = b.row.y1 - sf;
        ctx.canvas.Line({b.row.x0 + sf, bottom}, {b.row.x1 - sf, bottom},
                        Color(ctx.theme.border, ctx.alpha * kRowSeparatorOpacity), sf);
    }
    if (b.divider_x > b.label.x1)
    {
        ctx.canvas.Line({b.divider_x, b.row.y0 + (sf * kDivInsetPx)},
                        {b.divider_x, b.row.y1 - (sf * kDivInsetPx)},
                        Color(ctx.theme.border, ctx.alpha * kValueDividerOpacity), sf);
    }
}

constexpr Color4 kSwitchOn{0.94F, 0.94F, 0.94F, 1.0F};
constexpr Color4 kSwitchOff{0.26F, 0.26F, 0.26F, 1.0F};
constexpr Color4 kSwitchInk{0.095F, 0.095F, 0.095F, 1.0F};
constexpr Color4 kStatusWarning{0.79F, 0.79F, 0.79F, 1.0F};
constexpr Color4 kStatusError{1.0F, 0.49F, 0.45F, 1.0F};
constexpr Color4 kTypeText{0.85F, 0.85F, 0.85F, 1.0F};
constexpr Color4 kBadgeBackground{0.11F, 0.11F, 0.11F, 0.97F};

struct StatusBadge
{
    std::string_view text;
    Color4 color;
};

StatusBadge RuntimeBadge(PackSwitch pack)
{
    switch (pack.status)
    {
    case PackStatusLabel::Active:
        return {"ACTIVE", kSwitchOn};
    case PackStatusLabel::PendingDiscovery:
        return {"NEEDS RESTART", kStatusWarning};
    case PackStatusLabel::NeedsRestart:
        return {pack.on ? "RESTART TO ACTIVATE" : "ACTIVE UNTIL RESTART", kStatusWarning};
    case PackStatusLabel::Conflict:
        return {"CONFLICT", kStatusWarning};
    case PackStatusLabel::Error:
        return {"ERROR", kStatusError};
    default:
        return {"DISABLED", kTextPrimary};
    }
}

void DrawPackSwitch(const DrawCtx& ctx, Rect box, bool on)
{
    constexpr float kKnobScale = 0.69F;
    constexpr float kSwitchFont = 0.81F;
    const auto& c = ctx.canvas;
    const float cy = (box.y0 + box.y1) * kHalf;
    const float radius = ctx.font * kSwitchHeight * kHalf;
    box.y0 = cy - radius;
    box.y1 = cy + radius;
    const auto ink = ctx.Col(on ? kSwitchInk : kTextPrimary);
    c.Fill(box, ctx.Col(on ? kSwitchOn : kSwitchOff), radius);
    c.CircleFilled({on ? box.x1 - radius : box.x0 + radius, cy}, radius * kKnobScale, ink);
    const auto text = on ? "ON" : "OFF";
    const float font = ctx.font * kSwitchFont;
    const Vec2 size = c.Measure(text, font, true);
    const float mid = (box.x0 + box.x1) * kHalf + (on ? -radius : radius);
    c.Text({mid - size.x * kHalf, cy - size.y * kHalf}, font, ink, text, true);
    c.Note(ProbeKind::Value, text, box);
}

void DrawPackRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    constexpr float kBadgeShare = 0.58F;
    constexpr float kBadgePadY = 0.18F;
    const auto& c = ctx.canvas;
    const auto status = RuntimeBadge(r.pack);
    const float gap = ctx.font * kPackGap;
    float font = ctx.font * kBadgeFontScale;
    const float need =
        MeasurePillBadge(c, r.pack.type, font) + MeasurePillBadge(c, status.text, font);
    font *= std::min(1.0F, (b.label.W() * kBadgeShare) / std::max(1.0F, need));
    float right = b.label.x1;
    for (const auto& badge : {status, StatusBadge{r.pack.type, kTypeText}})
    {
        const float x = right - MeasurePillBadge(c, badge.text, font);
        const float y = cy - c.Measure(badge.text, font, true).y * kHalf - font * kBadgePadY;
        const Rect pill =
            DrawPillBadge(c, {x, y}, badge.text, font, kBadgeBackground, badge.color, ctx.alpha);
        c.Note(ProbeKind::Value, badge.text, pill);
        right = x - gap;
    }
    Rect label = b.label;
    label.x1 = std::max(label.x0, right);
    const float size = ctx.RowFont(r.label, label.W());
    const auto name = FitUIText(c, r.label, size, label.W(), ctx.theme);
    DrawUIText(c, {label.x0, ctx.CenterTextY(cy, name, size)}, size, ctx.theme.text_primary,
               ctx.alpha, name, ctx.theme);
    c.Note(ProbeKind::Label, r.label, label);
    DrawPackSwitch(ctx, b.value, r.pack.on);
}

void DrawSingleRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused, bool hovered,
                   bool editing)
{
    const float cy = b.label.Empty() ? b.row.Centre().y : b.label.Centre().y;
    if (r.kind == Row::Kind::Header && r.pack.type.empty())
    {
        DrawHeaderRow(ctx, b, r);
        return;
    }
    const bool gs = ctx.theme.HasGameStyle();
    const bool lift = gs && focused;
    const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
    DrawRowBackground(ctx, b, sf, focused);
    if (focused)
    {
        DrawCursorSprite(ctx.canvas, {b.label.x0 - (gs ? kDouble * sf : 0.0F), cy}, ctx.font,
                         ctx.theme, ctx.alpha);
    }
    if (!r.pack.type.empty())
    {
        DrawPackRow(ctx, b, r, cy);
        return;
    }
    const float label_size = ctx.RowFont(r.label, b.label.W());
    const std::string label = FitUIText(ctx.canvas, r.label, label_size, b.label.W(), ctx.theme);
    Color4 label_col = lift ? ctx.theme.accent : ctx.theme.text_primary;
    if (!r.enabled)
    {
        label_col = ctx.theme.text_muted;
    }
    DrawUIText(ctx.canvas, {b.label.x0, ctx.CenterTextY(cy, label, label_size)}, label_size,
               label_col, ctx.alpha, label, ctx.theme, false, lift);
    ctx.canvas.Note(ProbeKind::Label, r.label, b.label);
    if (!r.badges.empty())
    {
        constexpr float kBadgePadYFrac = 0.18F;
        const float bf = ctx.font * kBadgeFontScale;
        const float badge_w = MeasureBadgeList(ctx.canvas, r.badges, bf);
        const float min_bx = b.label.x0 +
                             MeasureUIText(ctx.canvas, label, label_size, ctx.theme).x +
                             (ctx.font * kHalf);
        const float bx = b.badge_right > 0.0F ? std::max(min_bx, b.badge_right - badge_w) : min_bx;
        const float by =
            cy - (ctx.canvas.Measure(r.badges.front(), bf, true).y * kHalf) - (bf * kBadgePadYFrac);
        DrawBadgeList(ctx.canvas,
                      {.pos = {bx, by}, .labels = r.badges, .font = bf, .alpha = ctx.alpha},
                      ctx.theme);
    }
    if (r.kind == Row::Kind::Value)
    {
        DrawValueRow(ctx, b, r, focused, hovered, editing);
    }
    else
    {
        DrawNonValueDetail(ctx, b, r, cy, focused);
    }
}

void DrawSubViewTitle(const DrawCtx& ctx, const Layout& lay, std::string_view title, bool gs)
{
    const float hdr_f = ctx.font * MetricsFor(gs).header_font_scale;
    const Rect header_rect{lay.list.x0, lay.list.y0, lay.list.x1, lay.row_area.y0};
    DrawSectionHeader(ctx.canvas, header_rect, title, hdr_f, ctx.font * kRowInnerPadFrac, ctx.alpha,
                      ctx.theme, false, false);
    ctx.canvas.Note(ProbeKind::Label, "subpage-breadcrumb", header_rect);
}

void DrawSubpageHeader(const DrawCtx& ctx, const Layout& lay, const Model& model)
{
    if (!model.in_subpage)
    {
        return;
    }
    constexpr std::size_t kBreadcrumbBufSize = 256U;
    std::array<char, kBreadcrumbBufSize> buf{};
    const std::string_view heading = FormatSubpageBreadcrumb(model, buf);
    if (!heading.empty())
    {
        const bool gs = ctx.theme.HasGameStyle();
        const float header_font = ctx.font * MetricsFor(gs).header_font_scale;
        const float width = lay.list.W() - kDouble * ctx.font * kRowInnerPadFrac;
        const bool compact =
            !model.sub_title.empty() &&
            MeasureUIText(ctx.canvas, heading, header_font, ctx.theme, true).x > width;
        DrawSubViewTitle(ctx, lay, compact ? std::string_view(model.sub_title) : heading, gs);
    }
}

void DrawClippedRow(const DrawCtx& ctx, const RowBox& b, const Row& row, bool focused, bool hovered,
                    bool editing, bool gs)
{
    if (gs)
    {
        ctx.canvas.PushClipRect(b.row, true);
    }
    DrawSingleRow(ctx, b, row, focused, hovered, editing);
    if (gs)
    {
        ctx.canvas.PopClipRect();
    }
}

void DrawRows(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const std::span<const Row> rows = ActiveRows(model, st);
    const bool is_sub = model.in_subpage && model.page_layout != PageLayoutKind::Grid;
    const bool gs = ctx.theme.HasGameStyle();
    if (is_sub)
    {
        DrawSubpageHeader(ctx, lay, model);
    }
    ctx.canvas.PushClipRect(lay.row_area, true);
    const int focused_index = ActiveFocusIndex(model, st);
    const bool list_focused = !st.in_tabs || is_sub;
    const Vec2 mouse = ctx.canvas.Input().mouse_pos;
    for (const RowBox& b : lay.rows)
    {
        const bool row_focused = list_focused && b.index == focused_index;
        const bool row_hovered = !st.dialog && b.row.Contains(mouse);
        DrawClippedRow(ctx, b, rows[static_cast<std::size_t>(b.index)], row_focused, row_hovered,
                       row_focused && st.IsEditingRow(b.index), gs);
    }
    ctx.canvas.PopClipRect();
    if (gs && !lay.scrollbar.Empty())
    {
        DrawGameScrollbar(ctx.canvas, lay.scrollbar, ActiveMenuScroll(model, st), lay.row_area.H(),
                          lay.content_h - (lay.row_area.y0 - lay.list.y0), ctx.theme, ctx.alpha);
    }
}

void DrawGridCard(const DrawCtx& ctx, const Rect& card, const GridCard& item, bool focused)
{
    const bool gs = ctx.theme.HasGameStyle();
    DrawGridCardComponent(ctx.canvas,
                          GridCardSpec{
                              .card = card,
                              .title = item.title,
                              .subtitle = item.subtitle,
                              .thumbnail = item.thumbnail,
                              .font = ctx.font,
                              .radius = ctx.radius,
                              .alpha = ctx.alpha,
                              .thumb_ratio = MetricsFor(gs).card_thumb_ratio,
                              .occupied = item.occupied,
                              .corrupted = item.corrupted,
                              .active = item.active,
                              .focused = focused,
                              .enabled = item.enabled,
                              .note_probe = true,
                          },
                          ctx.theme);
}

void DrawGrid(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    DrawSubpageHeader(ctx, lay, model);
    const bool gs = ctx.theme.HasGameStyle();
    for (std::size_t i = 0U; i < lay.grid_action_btns.size() && i < model.grid.actions.size(); ++i)
    {
        const Rect& br = lay.grid_action_btns[i];
        const GridAction& action = model.grid.actions[i];
        const bool available = GridActionLabel(model, st, static_cast<int>(i)) != nullptr;
        const bool sel = available && std::cmp_equal(i, st.grid_action);
        DrawUIBox(ctx.canvas, br, ctx.theme, ctx.alpha, ctx.radius, sel);
        const Vec2 ts = MeasureUIText(ctx.canvas, action.label, ctx.font, ctx.theme, true);
        DrawUIText(ctx.canvas,
                   {br.x0 + ((br.W() - ts.x) * kHalf), br.y0 + ((br.H() - ts.y) * kHalf)}, ctx.font,
                   sel         ? ctx.theme.accent
                   : available ? ctx.theme.text_secondary
                               : ctx.theme.text_muted,
                   ctx.alpha, action.label, ctx.theme, true, gs && sel);
    }
    for (std::size_t i = 0U; i < lay.grid_cards.size() && i < model.grid.cards.size(); ++i)
    {
        DrawGridCard(ctx, lay.grid_cards[i], model.grid.cards[i],
                     std::cmp_equal(i, st.CurrentFrame().focus_index));
    }
}

void DrawHelpBar(const DrawCtx& ctx, const Layout& lay)
{
    constexpr float kGameHelpPadPx = 8.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const float hf = ctx.font * MetricsFor(gs).help_font_scale;
    const float pad_x =
        gs ? (static_cast<float>(GamePixelScale(ctx.canvas)) * kGameHelpPadPx) : 0.0F;
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, lay.help_bar, ctx.theme, ctx.alpha, false, true);
    }
    else
    {
        ctx.canvas.Line({lay.help_bar.x0, lay.help_bar.y0}, {lay.help_bar.x1, lay.help_bar.y0},
                        ctx.Col(ctx.theme.border));
    }
    const float width = std::max(1.0F, lay.help_bar.W() - (pad_x * kDouble));
    const Color4 color = gs ? ctx.theme.text_primary : ctx.theme.text_secondary;
    std::string_view text = ctx.focus.help;
    const Vec2 measured = MeasureUIText(ctx.canvas, text, hf, ctx.theme);
    float y = lay.help_bar.y0 + ((lay.help_bar.H() - measured.y) * kHalf);
    const bool two_lines = lay.help_bar.H() >=
                           TwoLineHelpHeight(ctx.canvas, ctx.font, ctx.theme) - kRowBoundaryEpsilon;
    const auto split_line = text.find('\n');
    if (split_line != std::string_view::npos)
    {
        const auto first = text.substr(0, split_line);
        text.remove_prefix(split_line + 1U);
        const float line_h = MeasureUIText(ctx.canvas, first, hf, ctx.theme).y;
        const float mid = (lay.help_bar.y0 + lay.help_bar.y1) * kHalf;
        if (two_lines)
        {
            DrawUIText(ctx.canvas, {lay.help_bar.x0 + pad_x, mid - line_h}, hf, ctx.theme.accent,
                       ctx.alpha, FitUIText(ctx.canvas, first, hf, width, ctx.theme), ctx.theme);
            y = mid;
        }
        else
        {
            text = first;
            y = mid - line_h * kHalf;
        }
    }
    else if (two_lines && measured.x > width)
    {
        std::vector<std::size_t> spaces;
        for (std::size_t i = text.find(' '); i != std::string_view::npos;
             i = text.find(' ', i + 1U))
        {
            if (i > 0U)
            {
                spaces.push_back(i);
            }
        }
        std::size_t lo = 0U;
        std::size_t hi = spaces.size();
        while (lo < hi)
        {
            const std::size_t mid = lo + ((hi - lo) / 2U);
            if (MeasureUIText(ctx.canvas, text.substr(0, spaces[mid]), hf, ctx.theme).x <= width)
            {
                lo = mid + 1U;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo > 0U)
        {
            const std::size_t split = spaces[lo - 1U];
            DrawUIText(ctx.canvas, {lay.help_bar.x0 + pad_x, y - (measured.y * kHalf)}, hf, color,
                       ctx.alpha, text.substr(0, split), ctx.theme);
            text.remove_prefix(split + 1U);
            y += measured.y * kHalf;
        }
    }
    DrawUIText(ctx.canvas, {lay.help_bar.x0 + pad_x, y}, hf, color, ctx.alpha,
               FitUIText(ctx.canvas, text, hf, width, ctx.theme), ctx.theme);
    ctx.canvas.Note(ProbeKind::Region, "help-bar", lay.help_bar);
}

void DrawCompareSplitOverlay(const DrawCtx& ctx, const Layout& lay, const MenuState& st)
{
    const Rect frame_game = ctx.canvas.Frame().game;
    const Rect game = frame_game.Empty() ? ctx.canvas.Frame().Window() : frame_game;
    if (game.W() <= 0.0F || game.H() <= 0.0F)
    {
        return;
    }
    const float clamped = std::clamp(st.compare_split_x, 0.05F, 0.95F);
    const float seam_x = std::round(game.x0 + (game.W() * clamped));
    const auto shadow_col = Color(Color4(0.0F, 0.0F, 0.0F, 0.85F), ctx.alpha);
    const auto seam_col = Color(ctx.theme.accent, ctx.alpha);
    ctx.canvas.Fill({seam_x - 1.0F, game.y0, seam_x, game.y1}, shadow_col);
    ctx.canvas.Fill({seam_x + 2.0F, game.y0, seam_x + 3.0F, game.y1}, shadow_col);
    ctx.canvas.Fill({seam_x, game.y0, seam_x + 2.0F, game.y1}, seam_col);
    ctx.canvas.Note(ProbeKind::Region, "compare-split-seam",
                    {seam_x - 2.0F, game.y0, seam_x + 4.0F, game.y1});
    const float grip_w = ctx.font * 2.2F;
    const float grip_h = ctx.font * 1.4F;
    const float grip_y = (game.y0 + game.y1) * kHalf;
    const Rect grip{seam_x + 1.0F - (grip_w * kHalf), grip_y - (grip_h * kHalf),
                    seam_x + 1.0F + (grip_w * kHalf), grip_y + (grip_h * kHalf)};
    DrawUIBox(ctx.canvas, grip, ctx.theme, ctx.alpha, grip_h * kHalf, true);
    const std::string_view grip_text = "< >";
    const Vec2 gt = MeasureUIText(ctx.canvas, grip_text, ctx.font * kBadgeFontScale, ctx.theme);
    DrawUIText(ctx.canvas,
               {grip.x0 + ((grip.W() - gt.x) * kHalf), grip.y0 + ((grip.H() - gt.y) * kHalf)},
               ctx.font * kBadgeFontScale, ctx.theme.accent, ctx.alpha, grip_text, ctx.theme);
    const float bf = ctx.font * kBadgeFontScale;
    const float pad = ctx.font * 0.6F;
    const float pill_y = game.y0 + pad;
    const std::string_view before_label =
        st.compare_ref_label.empty() ? std::string_view{"Before"} : st.compare_ref_label;
    const std::string_view after_label =
        st.compare_draft_label.empty() ? std::string_view{"After"} : st.compare_draft_label;
    const float bw = MeasurePillBadge(ctx.canvas, before_label, bf);
    const float aw = MeasurePillBadge(ctx.canvas, after_label, bf);
    const float min_left = std::max(game.x0 + pad, lay.panel.x1 + pad);
    const float bx = std::max(min_left, std::min(seam_x - pad - bw, game.x1 - pad - bw));
    const float ax = std::clamp(seam_x + 2.0F + pad, game.x0 + pad, game.x1 - pad - aw);
    if (bx + bw <= seam_x)
    {
        DrawPillBadge(ctx.canvas, {bx, pill_y}, before_label, bf, ctx.theme.card_active,
                      ctx.theme.text_primary, ctx.alpha);
        ctx.canvas.Note(ProbeKind::Label, "compare-before",
                        {bx, pill_y, bx + bw, pill_y + bf * 1.6F});
    }
    if (ax >= seam_x + 2.0F && ax + aw <= game.x1)
    {
        DrawPillBadge(ctx.canvas, {ax, pill_y}, after_label, bf, ctx.theme.card_active,
                      ctx.theme.accent, ctx.alpha);
        ctx.canvas.Note(ProbeKind::Label, "compare-after",
                        {ax, pill_y, ax + aw, pill_y + bf * 1.6F});
    }
}

void DrawDialog(const DrawCtx& ctx, const Layout& lay, const MenuState& st)
{
    const std::string_view cancel_label = st.dialog_labels[0].empty()
                                              ? ctx.Text("menu.hint.cancel", "Cancel")
                                              : std::string_view(st.dialog_labels[0]);
    const std::string_view confirm_label = st.dialog_labels[1].empty()
                                               ? ctx.Text("menu.hint.confirm", "Confirm")
                                               : std::string_view(st.dialog_labels[1]);
    const Rect scrim = st.Previewing() && !st.in_tabs ? ctx.canvas.Frame().Window() : lay.panel;
    DrawConfirmDialogBox(ctx.canvas,
                         ConfirmDialogSpec{
                             .scrim = scrim,
                             .box = lay.dialog,
                             .buttons = lay.dialog_btn,
                             .lines = lay.dialog_lines,
                             .labels = {cancel_label, confirm_label},
                             .selected = st.dialog_btn,
                             .primary_confirm = st.dialog_primary_confirm,
                             .font = ctx.font,
                             .radius = ctx.radius,
                             .alpha = ctx.alpha,
                         },
                         ctx.theme);
}

bool EditingNumericSlider(const Model& model, const MenuState& st) noexcept
{
    if (!st.IsEditing())
    {
        return false;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    if (!std::cmp_less(st.editing_row, rows.size()))
    {
        return false;
    }
    const Row& row = rows[static_cast<std::size_t>(st.editing_row)];
    return row.slider && row.options.empty();
}

std::size_t SetEditingFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints,
                                  const Model& model, const MenuState& st, Device device)
{
    const auto& [select, back, move, tabs, change] = kMenuHints;
    std::size_t count = 0U;
    hints[count++] = {.label = "Done", .nav = select.nav};
    hints[count++] = change;
    if (EditingNumericSlider(model, st))
    {
        hints[count++] =
            device == Device::Keyboard
                ? HintSpec{.label = "Coarse", .literal = "Shift"}
                : HintSpec{.label = "Coarse", .nav = {NavKey::CoarsePrev, NavKey::CoarseNext}};
        hints[count++] = HintSpec{.label = "Accelerate", .literal = "Hold"};
    }
    hints[count++] = {.label = "Cancel", .nav = back.nav};
    return count;
}

std::size_t SetModalFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints, const Model& model,
                                const MenuFocus& focus, const MenuState& st, Device device)
{
    const auto& [select, back, move, tabs, change] = kMenuHints;
    switch (MenuInteractionOf(model, st))
    {
    case MenuInteraction::Dialog:
    {
        const std::array dialog_hints = {select, HintSpec{.label = "Cancel", .nav = back.nav},
                                         HintSpec{.label = "Move", .nav = change.nav}};
        std::ranges::copy(dialog_hints, hints.begin());
        return dialog_hints.size();
    }
    case MenuInteraction::Grid:
    {
        std::size_t count = 0U;
        const auto& grid = model.grid;
        if (focus.confirm)
        {
            hints[count++] = {.label = focus.confirm, .nav = select.nav};
        }
        hints[count++] = back;
        const auto shortcut = [&](int index, NavKey key)
        {
            const char* label = GridActionLabel(model, st, index);
            if (label && index != st.grid_action)
            {
                hints[count++] = {.label = label, .nav = {key, NavKey::Count}};
            }
        };
        shortcut(grid.alternate_action, NavKey::Search);
        shortcut(grid.destructive_action, NavKey::Secondary);
        if (grid.cards.size() > 1U)
        {
            hints[count++] = {.label = "Move", .nav = change.nav};
        }
        if (!grid.cards.empty())
        {
            const auto& card = grid.cards[static_cast<std::size_t>(ActiveFocusIndex(model, st))];
            const auto available = std::ranges::count_if(grid.actions, [&](const auto& action)
                                                         { return action.Available(card); });
            if (available > 1 || (available == 1 && !focus.confirm))
            {
                hints[count++] = {.label = "Action", .nav = tabs.nav};
            }
        }
        return count;
    }
    case MenuInteraction::EditValue:
        return SetEditingFooterHints(hints, model, st, device);
    case MenuInteraction::Tabs:
    case MenuInteraction::Rows:
        break;
    }
    if (model.IsSearchPage() && st.search_typing)
    {
        const bool results = std::ranges::any_of(model.sub_rows, &Row::IsLink);
        hints[0] = {.label = results ? "Browse" : "Done", .nav = select.nav};
        hints[1] = {.label = "Cancel", .nav = back.nav};
        return kSearchTypingHintCount;
    }
    return 0U;
}

std::size_t SetMenuFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints, const Model& model,
                               const MenuFocus& focus, const MenuState& st, Device device)
{
    if (model.capturing_binding)
    {
        hints[0] = {.label = "Cancel", .literal = "Esc"};
        hints[1] = {.label = "Unbind", .literal = "Backspace"};
        return device == Device::Keyboard ? 2U : 0U;
    }
    if (const std::size_t modal = SetModalFooterHints(hints, model, focus, st, device); modal != 0U)
    {
        return modal;
    }
    const auto& [select, back, move, tabs, change] = kMenuHints;
    std::size_t count = 0U;
    if (focus.confirm != nullptr)
    {
        hints[count++] = {.label = focus.confirm, .nav = select.nav};
    }
    if (focus.adjustable)
    {
        hints[count++] = change;
    }
    const bool compare = st.Previewing() && st.tab_id == "display";
    if (compare)
    {
        if (st.compare_mode == CompareMode::Split)
        {
            hints[count++] =
                device == Device::Keyboard
                    ? HintSpec{.label = "Flip / Preset", .literal = "Space / [ ]"}
                    : HintSpec{.label = "Flip", .nav = {NavKey::Search, NavKey::Count}};
        }
        else
        {
            hints[count++] =
                device == Device::Keyboard
                    ? HintSpec{.label = "Hold to compare", .literal = kCompareKey}
                    : HintSpec{.label = "Hold to compare", .nav = {NavKey::Search, NavKey::Count}};
        }
    }
    if (focus.secondary != nullptr)
    {
        hints[count++] = {.label = focus.secondary, .nav = {NavKey::Secondary, NavKey::Count}};
    }
    hints[count++] = back;
    const bool can_move = st.in_tabs && !model.in_subpage
                              ? model.tab_count > 1
                              : std::ranges::count_if(ActiveRows(model, st), &Row::Focusable) > 1;
    if (can_move)
    {
        hints[count++] = move;
    }
    if (model.in_subpage)
    {
        return count;
    }
    const HintSpec tab_hint =
        device == Device::Keyboard ? HintSpec{.label = "Tabs", .literal = "Tab"} : tabs;
    if (model.tab_count > 1 && count < kMaxMenuFooterHints)
    {
        hints[count++] = tab_hint;
    }
    if (model.open_search && (!compare || device == Device::Keyboard) &&
        count < kMaxMenuFooterHints)
    {
        hints[count++] = kSearchHint;
    }
    return count;
}

void LocalizeFooterHints(const DrawCtx& ctx, std::span<HintSpec> hints)
{
    static constexpr auto kLabels = std::to_array<std::pair<std::string_view, std::string_view>>({
        {"Select", "menu.hint.select"},     {"Toggle", "menu.hint.toggle"},
        {"Choose", "menu.hint.choose"},     {"Edit", "menu.hint.edit"},
        {"Expand", "menu.hint.expand"},     {"Collapse", "menu.hint.collapse"},
        {"Coarse", "menu.hint.coarse"},     {"Accelerate", "menu.hint.accelerate"},
        {"Back", "menu.hint.back"},         {"Move", "menu.hint.move"},
        {"Tabs", "menu.hint.tabs"},         {"Change", "menu.hint.change"},
        {"Open", "menu.hint.open"},         {"Done", "menu.hint.done"},
        {"Adjust", "menu.hint.adjust"},     {"Browse", "menu.hint.browse"},
        {"Cancel", "menu.hint.cancel"},     {"Confirm", "menu.hint.confirm"},
        {"Load", "menu.hint.load"},         {"Save", "menu.hint.save"},
        {"Delete", "menu.hint.delete"},     {"Action", "menu.hint.action"},
        {"Search", "menu.hint.search"},     {"Unbind", "menu.hint.unbind"},
        {"Category", "menu.hint.category"},
    });
    const std::span labels(kLabels);
    for (auto& hint : hints)
    {
        if (hint.label == nullptr)
        {
            continue;
        }
        const auto found =
            std::ranges::find(labels, hint.label, &decltype(kLabels)::value_type::first);
        if (found != labels.end())
        {
            hint.label = ctx.Text(found->second, found->first).data();
        }
    }
}

void DrawMenuFooter(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
                    Device device, const Keybindings& bindings)
{
    std::array<HintSpec, kMaxMenuFooterHints> hints{};
    const std::size_t count = SetMenuFooterHints(hints, model, ctx.focus, st, device);
    if (count == 0U)
    {
        return;
    }
    LocalizeFooterHints(ctx, std::span(hints).first(count));
    const bool gs = ctx.theme.HasGameStyle();
    DrawFooterHintBar(ctx.canvas,
                      FooterHintBarSpec{
                          .area = lay.footer,
                          .font = lay.font,
                          .hint_font = lay.font * MetricsFor(gs).footer_font_scale,
                          .status_font = lay.font * MetricsFor(gs).footer_font_scale,
                          .alpha = ctx.alpha,
                          .pad = 0.0F,
                          .hints = std::span(hints).first(count),
                          .status = {},
                          .probe_name = "menu-footer",
                          .draw_box = true,
                      },
                      device, bindings, ctx.theme);
}

} // namespace

namespace detail
{

float GameCursorWidth(const ui::UITheme& ui_theme)
{
    return static_cast<float>(std::max(ui_theme.cursor.width, ui_theme.cursor_alt.width));
}

void LayoutPreview(const Canvas& c, Layout& lay, const Model& model, const UITheme& theme)
{
    constexpr float kToolbarHeight = 2.2F;
    constexpr float kBackWidth = 5.0F;
    const UILayoutSpec spec = ResolveLayoutSpec(IsHandheldViewport(c.Frame()));
    const Rect safe = c.Frame().Safe();
    const float max_w =
        std::min(safe.W() * spec.preview_width_frac, c.Px(spec.preview_max_width_px));
    const float min_w = std::min(safe.W() * 0.28F, c.Px(spec.preview_min_width_px));
    const float width = std::max(min_w, std::min(lay.panel.W(), max_w));
    const float margin = std::max(0.0F, std::min(lay.panel.y0 - safe.y0, c.Px(16.0F)));
    lay.panel.x0 = safe.x0 + margin;
    lay.panel.x1 = lay.panel.x0 + width;
    lay.font = std::max(spec.min_font_px, std::min(lay.font, width / kPreviewFontColumns));
    const float f = lay.font;
    const Rect inner = lay.panel.Inset(f * kHalf);
    const float top = inner.y0 + f * kToolbarHeight;
    const float split = inner.x0 + (model.in_subpage ? f * kBackWidth : 0.0F);
    lay.tabs.front() = {inner.x0, inner.y0, split, top};
    lay.preview = {split, inner.y0, inner.x1, top};
    lay.footer = {inner.x0, inner.y1 - f * kToolbarHeight, inner.x1, inner.y1};
    const float help_h = TwoLineHelpHeight(c, f, theme);
    lay.help_bar = {inner.x0, lay.footer.y0 - help_h, inner.x1, lay.footer.y0};
    lay.list_frame = {inner.x0, top, inner.x1, lay.help_bar.y0};
    lay.list = lay.list_frame.Inset(f * kHalf);
    lay.scrollbar = {lay.list.x1, lay.list.y0, inner.x1, lay.list.y1};
}

float MeasureTabRail(const Canvas& c, const Model& model, int count, float f,
                     const UITheme& ui_theme)
{
    float rail_w = 0.0F;
    for (int i = 0; i < count; ++i)
    {
        rail_w = std::max(
            rail_w, MeasureUIText(c, model[static_cast<std::size_t>(i)].name, f, ui_theme, true).x);
    }
    return rail_w;
}

void LayoutPanels(const Canvas& c, const Model& model, const MenuState& st, Layout& lay,
                  const ui::UITheme& ui_theme)
{
    constexpr float kFrameInsetPx = 8.0F;
    const bool gs = ui_theme.HasGameStyle();
    const bool handheld = IsHandheldViewport(c.Frame());
    const UILayoutSpec spec = ResolveLayoutSpec(handheld);
    const StyleMetrics& sm = MetricsFor(gs);
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float base_f =
        gs ? std::max(kGameGlyphBaseH, c.FontPx(kGameGlyphBaseH * kDouble)) : c.FontPx(kFont);
    const float f = std::max(spec.min_font_px, base_f);
    lay.font = f;
    lay.row_scale = spec.row_height_scale;
    lay.panel = PanelRect(c, gs, handheld);
    if (st.Previewing() && !st.in_tabs)
    {
        LayoutPreview(c, lay, model, ui_theme);
        return;
    }
    if (model.touch_first || c.Frame().size.x < c.Frame().size.y)
    {
        LayoutTouchPanels(c, lay, model, gs);
        return;
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    const bool is_sub = model.in_subpage;
    const int visible_tabs = gs && is_sub ? 1 : count;
    float rail_w = MeasureTabRail(c, model, count, f, ui_theme);
    const float frame_inset = gs ? (sf * kFrameInsetPx) : 0.0F;
    const float units =
        sm.title_h + (static_cast<float>(std::max(0, visible_tabs - 1)) * sm.tab_step) + sm.tab_h;
    if (gs)
    {
        LayoutGamePanelRegions(c, lay, model, st, ui_theme, sf, rail_w, frame_inset, units);
    }
    else
    {
        rail_w = std::min(rail_w + (f * sm.rail_pad_frac), lay.panel.W() * sm.rail_max_frac);
        LayoutModernPanelRegions(lay, f, rail_w, c.Px(spec.pad_px));
    }
    if (visible_tabs <= 0)
    {
        return;
    }

    const Rect rail = lay.rail.Inset(gs ? (frame_inset + (sf * kDouble)) : 0.0F);
    const float min_unit = f / std::min(sm.title_h, sm.tab_h);
    const float unit = core::math::Clamp((rail.y1 - rail.y0) / units, min_unit, f);
    const float tab_h = std::max(f, unit * sm.tab_h);
    const float tab_step = std::max(tab_h, unit * sm.tab_step);
    const float title_h = std::max(f, unit * sm.title_h);
    for (int i = 0; i < visible_tabs; ++i)
    {
        const float y = rail.y0 + title_h + (static_cast<float>(i) * tab_step);
        lay.tabs[static_cast<std::size_t>(i)] = {rail.x0, y, rail.x1, y + tab_h};
    }
}

void LayoutGrid(Layout& lay, const GridModel& grid, bool has_sub_header, bool game_style)
{
    const float f = lay.font;
    const float header_off = has_sub_header ? (f * MetricsFor(game_style).header_h) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    lay.row_area = area;
    const float gap = f * kGridGapFrac;
    const float bar_h = f * kGridBarHeightFrac;
    const std::size_t action_count = grid.actions.size();
    lay.grid_action_btns.clear();
    if (action_count > 0U)
    {
        const float btn_w = (area.W() - (gap * static_cast<float>(action_count - 1U))) /
                            static_cast<float>(action_count);
        lay.grid_action_btns.reserve(action_count);
        for (std::size_t i = 0U; i < action_count; ++i)
        {
            const float x = area.x0 + (static_cast<float>(i) * (btn_w + gap));
            lay.grid_action_btns.push_back({x, area.y0, x + btn_w, area.y0 + bar_h});
        }
    }
    const float grid_y0 = area.y0 + (action_count > 0U ? (bar_h + gap) : 0.0F);
    const int columns = std::max(1, grid.columns);
    const std::size_t card_count = grid.cards.size();
    const int row_count =
        card_count == 0U ? 1 : (static_cast<int>(card_count) + columns - 1) / columns;
    const float cell_w =
        (area.W() - (gap * static_cast<float>(columns - 1))) / static_cast<float>(columns);
    const float cell_h =
        (std::max(1.0F, area.y1 - grid_y0) - (gap * static_cast<float>(row_count - 1))) /
        static_cast<float>(std::max(1, row_count));
    lay.grid_cards.clear();
    lay.grid_cards.reserve(card_count);
    for (std::size_t idx = 0U; idx < card_count; ++idx)
    {
        const int col = static_cast<int>(idx) % columns;
        const int row = static_cast<int>(idx) / columns;
        const float x = area.x0 + (static_cast<float>(col) * (cell_w + gap));
        const float y = grid_y0 + (static_cast<float>(row) * (cell_h + gap));
        lay.grid_cards.push_back({x, y, x + cell_w, y + cell_h});
    }
}

void LayoutRows(const Canvas& c, std::span<const Row> rows, float scroll, Layout& lay,
                bool has_sub_header, const ui::UITheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float header_off = has_sub_header ? (lay.font * MetricsFor(gs).header_h) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    lay.row_area = area;
    const float rows_h = MenuRowsHeight(rows, lay.font, gs, lay.row_scale);
    lay.content_h = header_off + rows_h;
    if (!rows.empty() && gs)
    {
        const auto last = static_cast<int>(rows.size()) - 1;
        scroll = std::min(scroll, ScrollToFitRow(rows, last, rows_h, lay, gs));
    }
    // Normalize to the top of a row after resizing or changing the menu model.
    float top = 0.0F;
    std::size_t first_idx = 0U;
    for (; first_idx < rows.size(); ++first_idx)
    {
        const float h = RowHeight(rows[first_idx], lay.font, gs, lay.row_scale);
        if (top + h > scroll + kRowBoundaryEpsilon)
        {
            break;
        }
        top += h;
    }
    float y = area.y0;
    std::vector<VisibleRowMeasure> visible;
    visible.reserve(32U);
    for (std::size_t i = first_idx; i < rows.size(); ++i)
    {
        if (!rows[i].visible)
        {
            continue;
        }
        const float h = RowHeight(rows[i], lay.font, gs, lay.row_scale);
        const Rect full{area.x0, y, area.x1, y + h};
        y += h;
        if (full.y1 > area.y1 + kRowBoundaryEpsilon)
        {
            break;
        }
        if (full.y0 >= area.y0 - kRowBoundaryEpsilon)
        {
            visible.push_back(VisibleRowMeasure{.row_idx = i, .full = full});
        }
    }
    MeasureValueColumns(c, rows, visible, lay, ui_theme);
    lay.rows.reserve(visible.size());
    for (VisibleRowMeasure& m : visible)
    {
        lay.rows.push_back(BuildRowBox(c, lay, rows[m.row_idx], m, ui_theme));
    }
}

void LayoutDialog(const Canvas& c, const MenuState& st, Layout& lay, const ui::UITheme& ui_theme)
{
    const float f = lay.font;
    const bool preview_modal = st.Previewing() && !st.in_tabs;
    const Rect anchor = preview_modal ? c.Frame().Safe() : lay.panel;
    const float max_frac = preview_modal ? kDialogPreviewMaxWidthFrac : kDialogMaxWidthFrac;
    const float dw = std::min(anchor.W() * max_frac, f * kDialogWidthFontMult);
    lay.dialog_lines = WrapTextLines(c, st.dialog_text, f, dw - (f * kDialogPadXFrac), ui_theme,
                                     {.preserve_newlines = false});
    const float extra = std::max(0.0F, lay.touch_target - f * kDialogBtnHeightFrac);
    const float dh = extra +
                     (static_cast<float>(lay.dialog_lines.size()) * f * kDialogLineHeightFrac) +
                     (f * kDialogChromeHeightFrac);
    const Vec2 mid((anchor.x0 + anchor.x1) * kHalf, (anchor.y0 + anchor.y1) * kHalf);
    lay.dialog = {mid.x - (dw * kHalf), mid.y - (dh * kHalf), mid.x + (dw * kHalf),
                  mid.y + (dh * kHalf)};
    const float bw = (dw - (f * kDialogBtnGapFrac)) * kHalf;
    const float by = lay.dialog.y1 - (f * kDialogBtnOffsetFrac) - extra;
    const float bh = f * kDialogBtnHeightFrac + extra;
    lay.dialog_btn[0] = {lay.dialog.x0 + f, by, lay.dialog.x0 + f + bw, by + bh};
    lay.dialog_btn[1] = {lay.dialog.x1 - f - bw, by, lay.dialog.x1 - f, by + bh};
}

Rect ResolveFocusedRect(const Layout& lay, const Model& model, const MenuState& st) noexcept
{
    switch (MenuInteractionOf(model, st))
    {
    case MenuInteraction::Dialog:
        return lay.dialog_btn[static_cast<std::size_t>(core::math::Clamp(st.dialog_btn, 0, 1))];
    case MenuInteraction::Grid:
        if (lay.grid_cards.empty())
        {
            return {};
        }
        return lay.grid_cards[static_cast<std::size_t>(core::math::Clamp(
            st.CurrentFrame().focus_index, 0, static_cast<int>(lay.grid_cards.size()) - 1))];
    case MenuInteraction::Tabs:
        return lay.tabs[static_cast<std::size_t>(
            core::math::Clamp(ActiveTabIndex(model, st), 0, static_cast<int>(kMaxMenuTabs) - 1))];
    case MenuInteraction::EditValue:
    case MenuInteraction::Rows:
        break;
    }
    const int target = ActiveFocusIndex(model, st);
    const auto& rows = ActiveRows(model, st);
    for (const RowBox& b : lay.rows)
    {
        if (b.index == target && rows[static_cast<std::size_t>(target)].Focusable())
        {
            return b.row;
        }
    }
    return {};
}

} // namespace detail

std::size_t BuildFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints, const Model& model,
                             const MenuState& st, Device device)
{
    return SetMenuFooterHints(hints, model, DescribeFocus(model, st), st, device);
}

void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const ui::UITheme& ui_theme)
{
    constexpr float kGameOpenCutoff = 0.85F;
    Layout& lay = EnsureCacheBuffer(st);
    const bool cache_hit = CachedLayoutMatches(st.cached_layout, c, model, st, ui_theme);
    if (!cache_hit)
    {
        ComputeLayoutInto(c, model, st, ui_theme, lay);
    }
    else
    {
        lay.focused_rect = detail::ResolveFocusedRect(lay, model, st);
    }
    const bool gs = ui_theme.HasGameStyle();
    const DrawCtx ctx{c,
                      ui_theme,
                      lay.font,
                      gs ? (lay.font * kRadiusFrac) : c.Px(ui_theme.radius_md),
                      alpha,
                      DescribeFocus(model, st),
                      model.localization,
                      !lay.preview.Empty(),
                      lay.touch_target > 0.0F};
    const bool preview = st.Previewing() && !st.in_tabs;
    if (preview && st.compare_mode == CompareMode::Split && st.tab_id == "display" &&
        !st.showing_before)
    {
        DrawCompareSplitOverlay(ctx, lay, st);
    }
    if (!preview)
    {
        c.Fill(c.Frame().Window(), ctx.Col(Color4(0.0F, 0.0F, 0.0F, MetricsFor(gs).scrim_alpha)));
    }
    c.Note(ProbeKind::Region, "menu", lay.panel);
    if (preview)
    {
        c.Fill(lay.panel, Color(kBadgeBackground, alpha * kPreviewOpacity), ctx.radius);
    }
    else if (gs)
    {
        DrawGameWindow(c, lay.list_frame, ui_theme, alpha, 0);
        if (alpha < kGameOpenCutoff)
        {
            DrawGameWindow(c, lay.rail, ui_theme, alpha, 0);
            return;
        }
    }
    else
    {
        DrawThemedPanel(c, lay.panel, ui_theme, alpha, ctx.radius);
    }
    if (!lay.focused_rect.Empty())
    {
        c.Note(ProbeKind::Region, "focus", lay.focused_rect);
    }
    DrawTabs(ctx, lay, model, st, title);
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        DrawGrid(ctx, lay, model, st);
    }
    else
    {
        DrawRows(ctx, lay, model, st);
    }
    if (!ctx.focus.help.empty() && !st.dialog)
    {
        DrawHelpBar(ctx, lay);
    }
    if (!ctx.touch)
    {
        DrawMenuFooter(ctx, lay, model, st, device, bindings);
    }
    if (st.dialog)
    {
        DrawDialog(ctx, lay, st);
    }
}

} // namespace ui
