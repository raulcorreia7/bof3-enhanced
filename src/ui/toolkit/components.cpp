#include "ui/toolkit/components.h"

#include "base/math/math.h"
#include "engine/input/keybindings.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kComponentsHalf = 0.5F;
constexpr float kEditPadPx = 2.0F;
constexpr float kEditBorderPx = 1.5F;
constexpr float kThumbFillScale = 0.75F;
constexpr float kMutedArrowAlpha = 0.55F;
constexpr float kFocusArrowAlpha = 0.92F;
constexpr float kMinSearchFitPx = 20.0F;
constexpr float kDialogScrimAlpha = 0.6F;
constexpr float kDialogPadXFrac = 2.0F;
constexpr float kDialogLineHeightFrac = 1.4F;
constexpr float kFooterPadPx = 8.0F;

float CenterY(const Canvas& c, float cy, std::string_view text, float font,
              const ui::UITheme& ui_theme, bool bold = false)
{
    if (!ui_theme.HasGameFont())
    {
        return cy - (font * kComponentsHalf);
    }
    return std::floor(cy - (MeasureUIText(c, text, font, ui_theme, bold).y * kComponentsHalf));
}

void DrawStepperArrows(const Canvas& c, const StepperValueSpec& spec, const ui::UITheme& ui_theme)
{
    if (!spec.show_arrows || spec.arrow_l.Empty() || spec.arrow_r.Empty())
    {
        return;
    }
    if (spec.editing)
    {
        DrawChevron(c, spec.arrow_l, -1.0F, spec.at_min, spec.font, ui_theme, spec.alpha);
        DrawChevron(c, spec.arrow_r, 1.0F, spec.at_max, spec.font, ui_theme, spec.alpha);
        return;
    }
    if (spec.focused || spec.hovered)
    {
        const float a = spec.alpha * kFocusArrowAlpha;
        DrawChevron(c, spec.arrow_l, -1.0F, spec.at_min, spec.font, ui_theme, a);
        DrawChevron(c, spec.arrow_r, 1.0F, spec.at_max, spec.font, ui_theme, a);
        return;
    }
    const float muted_a = spec.alpha * kMutedArrowAlpha;
    DrawChevron(c, spec.arrow_l, -1.0F, true, spec.font, ui_theme, muted_a);
    DrawChevron(c, spec.arrow_r, 1.0F, true, spec.font, ui_theme, muted_a);
}

void DrawStepperSlider(const Canvas& c, const StepperValueSpec& spec, float cy,
                       const ui::UITheme& ui_theme)
{
    if (!spec.has_slider || spec.track.Empty())
    {
        return;
    }
    const float frac = core::Clamp(spec.slider_fraction, 0.0F, 1.0F);
    DrawSliderTrack(c, spec.track, frac, ui_theme, spec.alpha);
    const float radius = std::min(spec.track.H(), spec.track.W() * kComponentsHalf);
    const float x = core::Clamp(spec.track.x0 + (spec.track.W() * frac), spec.track.x0 + radius,
                                spec.track.x1 - radius);
    const Color4 outer = spec.editing || spec.focused ? ui_theme.accent : ui_theme.rail;
    c.CircleFilled({x, cy}, radius, Color(outer, spec.alpha));
    c.CircleFilled({x, cy}, radius * kThumbFillScale, Color(ui_theme.text_primary, spec.alpha));
}
} // namespace

void DrawStepperValue(const Canvas& c, const StepperValueSpec& spec, const ui::UITheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float cy = (spec.row.y0 + spec.row.y1) * kComponentsHalf;
    if (spec.editing)
    {
        const float pad = gs ? static_cast<float>(GamePixelScale(c)) * kEditPadPx : kEditPadPx;
        const Rect pill{spec.value.x0 - pad, spec.row.y0 + pad, spec.value.x1 + pad,
                        spec.row.y1 - pad};
        const float radius = gs ? 0.0F : spec.radius;
        c.Fill(pill, Color(ui_theme.card_active, spec.alpha), radius);
        c.Border(pill, Color(ui_theme.accent, spec.alpha), kEditBorderPx, radius);
    }
    const float inner_w = std::max(1.0F, spec.arrow_r.x0 - spec.arrow_l.x1);
    const float mid = (spec.arrow_l.x1 + spec.arrow_r.x0) * kComponentsHalf;
    const std::string vt = FitUIText(c, spec.value_text, spec.font, inner_w, ui_theme, true);
    const float tw = MeasureUIText(c, vt, spec.font, ui_theme, true).x;
    const bool highlight = spec.editing || (gs && spec.focused);
    const Color4 text_col = highlight ? ui_theme.accent : ui_theme.text_primary;
    DrawUIText(c, {mid - (tw * kComponentsHalf), CenterY(c, cy, vt, spec.font, ui_theme, true)},
               spec.font, text_col, spec.alpha, vt, ui_theme, true, highlight);
    c.Note(ProbeKind::Value, spec.label, spec.value);
    DrawStepperArrows(c, spec, ui_theme);
    DrawStepperSlider(c, spec, cy, ui_theme);
}

void DrawSectionHeader(const Canvas& c, const Rect& area, std::string_view title, float font,
                       float pad_x, float alpha, const ui::UITheme& ui_theme, bool draw_divider,
                       bool note_probe)
{
    if (area.Empty())
    {
        return;
    }
    const float tx = area.x0 + pad_x;
    const float max_w = std::max(1.0F, area.x1 - tx - pad_x);
    const std::string label = FitUIText(c, title, font, max_w, ui_theme, true);
    const float cy = (area.y0 + area.y1) * kComponentsHalf;
    DrawUIText(c, {tx, CenterY(c, cy, label, font, ui_theme, true)}, font, ui_theme.accent, alpha,
               label, ui_theme, true);
    if (note_probe)
    {
        c.Note(ProbeKind::Label, "header",
               {tx, area.y0, tx + MeasureUIText(c, label, font, ui_theme, true).x, area.y1});
    }
    if (draw_divider)
    {
        c.Line({area.x0, area.y1 - 1.0F}, {area.x1, area.y1 - 1.0F}, Color(ui_theme.border, alpha));
    }
}

void DrawSearchBarBox(const Canvas& c, const SearchBarSpec& spec, const ui::UITheme& ui_theme)
{
    DrawUIBox(c, spec.bar, ui_theme, spec.alpha, spec.radius, spec.active);
    const std::string fit_search = FitUIText(
        c, spec.text, spec.mono_font, std::max(kMinSearchFitPx, spec.bar.W() - spec.pad), ui_theme);
    const Vec2 ssz = c.Measure(fit_search, spec.mono_font);
    const Color4 text_col = spec.has_text ? ui_theme.text_primary : ui_theme.text_muted;
    c.Text({spec.bar.x0 + (spec.pad * kComponentsHalf),
            spec.bar.y0 + ((spec.bar.H() - ssz.y) * kComponentsHalf)},
           spec.mono_font, Color(text_col), fit_search);

    const Color32 match_col = Color(spec.has_matches ? ui_theme.accent : ui_theme.text_muted);
    for (const auto& [rect, sym] : {std::pair{spec.prev_btn, "<"}, std::pair{spec.next_btn, ">"}})
    {
        if (rect.Empty())
        {
            continue;
        }
        DrawUIBox(c, rect, ui_theme, spec.alpha, spec.radius, false);
        const Vec2 msz = c.Measure(sym, spec.font, true);
        c.Text({rect.x0 + ((rect.W() - msz.x) * kComponentsHalf),
                rect.y0 + ((rect.H() - msz.y) * kComponentsHalf)},
               spec.font, match_col, sym, true);
    }
}

void DrawFooterHintBar(const Canvas& c, const FooterHintBarSpec& spec, Device device,
                       const Keybindings& bindings, const ui::UITheme& ui_theme)
{
    if (spec.area.Empty())
    {
        return;
    }
    const bool gs = ui_theme.HasGameStyle();
    Rect inner = spec.area;
    if (spec.draw_box && gs)
    {
        DrawGameSubBox(c, spec.area, ui_theme, spec.alpha, false, false);
        const float pad = static_cast<float>(GamePixelScale(c)) * kFooterPadPx;
        inner = {spec.area.x0 + pad, spec.area.y0, spec.area.x1 - pad, spec.area.y1};
    }
    else if (spec.pad > 0.0F)
    {
        const float half_pad = spec.pad * kComponentsHalf;
        inner = {spec.area.x0 + half_pad, spec.area.y0, spec.area.x1 - half_pad, spec.area.y1};
    }
    Rect hints_area = inner;
    float status_x = inner.x1;
    Vec2 st_sz{};
    std::string status_text{};
    if (!spec.status.empty())
    {
        const float max_status_w = std::max(0.0F, inner.W() * kComponentsHalf);
        status_text = c.Fit(spec.status, spec.status_font, max_status_w);
        st_sz = c.Measure(status_text, spec.status_font);
        status_x = std::max(inner.x0, inner.x1 - st_sz.x);
        hints_area.x1 = std::max(inner.x0, status_x - spec.pad);
    }
    c.PushClipRect(spec.area, true);
    DrawHints(c, hints_area, spec.hint_font, spec.hints, bindings, device, true, &ui_theme);
    if (!status_text.empty())
    {
        c.Text({status_x, inner.y0 + ((inner.H() - st_sz.y) * kComponentsHalf)}, spec.status_font,
               Color(ui_theme.text_secondary, spec.alpha), status_text);
    }
    c.PopClipRect();
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.area);
    }
}

void DrawConfirmDialogBox(const Canvas& c, const ConfirmDialogSpec& spec,
                          const ui::UITheme& ui_theme)
{
    constexpr float kDialogBtnCursorFrac = 0.4F;
    const bool gs = ui_theme.HasGameStyle();
    const Rect scrim_rect = spec.scrim.Empty() ? c.Frame().Window() : spec.scrim;
    c.Fill(scrim_rect, Color(Color4(0.0F, 0.0F, 0.0F, kDialogScrimAlpha), spec.alpha),
           gs ? 0.0F : spec.radius);
    if (gs)
    {
        DrawGameSubBox(c, spec.box, ui_theme, spec.alpha, false, true);
    }
    else
    {
        DrawThemedPanel(c, spec.box, ui_theme, spec.alpha, spec.radius);
    }
    c.Note(ProbeKind::Region, "dialog", spec.box);
    float y = spec.box.y0 + spec.font;
    for (const std::string& line : spec.lines)
    {
        DrawUIText(c, {spec.box.x0 + (spec.font * (kDialogPadXFrac * kComponentsHalf)), y},
                   spec.font, ui_theme.text_primary, spec.alpha, line, ui_theme);
        y += spec.font * kDialogLineHeightFrac;
    }
    for (int i = 0; i < 2; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const Rect& r = spec.buttons[idx];
        const bool sel = spec.selected == i;
        DrawUIBox(c, r, ui_theme, spec.alpha, spec.radius, sel);
        if (gs && sel)
        {
            DrawCursorSprite(
                c, {r.x0 + (spec.font * kDialogBtnCursorFrac), (r.y0 + r.y1) * kComponentsHalf},
                spec.font, ui_theme, spec.alpha);
        }
        const Vec2 t = MeasureUIText(c, spec.labels[idx], spec.font, ui_theme, true);
        DrawUIText(
            c, {r.x0 + ((r.W() - t.x) * kComponentsHalf), r.y0 + ((r.H() - t.y) * kComponentsHalf)},
            spec.font, i == 1 ? ui_theme.danger : ui_theme.text_primary, spec.alpha,
            spec.labels[idx], ui_theme, true, gs && sel);
    }
}

} // namespace ui

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kCardHalf = 0.5F;
constexpr float kGridCardPadEm = 0.25F;
constexpr float kGridCursorGapEm = 0.125F;
constexpr float kGridTextIndentPx = 24.0F;
constexpr float kGridTitleScaleGame = 1.0F;
constexpr float kGridTitleScaleModern = 0.86F;
constexpr float kGridSubScaleModern = 0.72F;
constexpr float kGridBadgeScale = 0.72F;
constexpr float kGridSubShrinkStep = 12.0F;
constexpr float kGridSubMinFont = 12.0F;
constexpr float kGridBadgeGapEm = 0.2F;
constexpr float kComponentUnitWidth = 1.0F;
constexpr float kEmptyBoxPadEm = 2.0F;
constexpr float kEmptyTitleOffsetEm = 0.25F;
constexpr float kEmptyLineGapFrac = 0.5F;
constexpr float kEmptyHelpScale = 0.86F;
constexpr float kIndeterminateFraction = 0.35F;
constexpr float kDropTitleOffsetEm = 0.2F;
constexpr float kSetupBodyScale = 0.9F;
constexpr float kSetupBodyOffsetEm = 1.4F;
constexpr float kReaderCrumbScale = 0.8F;
} // namespace

float MeasureBadgeList(const Canvas& c, std::span<const std::string> labels, float font)
{
    float width = 0.0F;
    for (const std::string& label : labels)
    {
        width += MeasurePillBadge(c, label, font) + (font * kCardHalf);
    }
    return width;
}

float DrawBadgeList(const Canvas& c, const BadgeListSpec& spec, const ui::UITheme& ui_theme)
{
    float x = spec.pos.x;
    float total = 0.0F;
    for (const std::string& label : spec.labels)
    {
        const Rect pill = DrawPillBadge(c, {x, spec.pos.y}, label, spec.font, ui_theme.card_active,
                                        ui_theme.accent, spec.alpha);
        const float advance = pill.W() + (spec.font * kCardHalf);
        x += advance;
        total += advance;
    }
    return total;
}

namespace
{

Rect GridThumbRect(const GridCardSpec& spec, float pad)
{
    const Rect& card = spec.card;
    return {card.x0 + pad, card.y0 + pad, card.x1 - pad, card.y0 + (card.H() * spec.thumb_ratio)};
}

void DrawGridThumb(const Canvas& c, const GridCardSpec& spec, const Rect& thumb,
                   const ui::UITheme& ui_theme, bool gs)
{
    if (spec.thumbnail != kInvalidTexture && spec.occupied)
    {
        c.Image(spec.thumbnail, thumb);
        return;
    }
    const float radius = gs ? 0.0F : (spec.radius * kCardHalf);
    c.Fill(thumb, Color(ui_theme.rail, spec.alpha), radius);
}

void DrawGridTitle(const Canvas& c, const GridCardSpec& spec, const ui::UITheme& ui_theme,
                   float title_f, float title_y, float text_x, float title_h, bool lift)
{
    Color4 title_col = lift ? ui_theme.accent : ui_theme.text_primary;
    if (!spec.enabled)
    {
        title_col = ui_theme.text_muted;
    }
    DrawUIText(c, {text_x, title_y}, title_f, title_col, spec.alpha, spec.title, ui_theme, true,
               lift);
    if (lift)
    {
        DrawCursorSprite(c,
                         {text_x - (kGridCursorGapEm * spec.font), title_y + (title_h * kCardHalf)},
                         spec.font, ui_theme, spec.alpha);
    }
}

void DrawGridSubtitle(const Canvas& c, const GridCardSpec& spec, const Rect& thumb,
                      const ui::UITheme& ui_theme, float sub_f, float title_y, float title_h,
                      float text_x, bool gs)
{
    const std::string sub = spec.corrupted ? std::string("Unreadable") : std::string(spec.subtitle);
    const float sub_w = std::max(kComponentUnitWidth, thumb.W());
    float size = sub_f;
    if (gs && MeasureUIText(c, sub, sub_f, ui_theme).x > sub_w)
    {
        size = std::max(kGridSubMinFont, sub_f - kGridSubShrinkStep);
    }
    const std::string fit_sub = FitUIText(c, sub, size, sub_w, ui_theme);
    const float fit_w = MeasureUIText(c, fit_sub, size, ui_theme).x;
    const float sub_x = std::min(text_x, thumb.x1 - fit_w);
    DrawUIText(c, {sub_x, title_y + title_h}, size, ui_theme.text_secondary, spec.alpha, fit_sub,
               ui_theme);
}

} // namespace

void DrawGridCardComponent(const Canvas& c, const GridCardSpec& spec, const ui::UITheme& ui_theme)
{
    const float f = spec.font;
    const bool gs = ui_theme.HasGameStyle();
    const bool lift = gs && spec.focused;
    const float pad = gs ? static_cast<float>(GamePixelScale(c)) * kGridCardPadEm : (f * kCardHalf);
    const Rect thumb = GridThumbRect(spec, pad);
    DrawUIBox(c, spec.card, ui_theme, spec.alpha, spec.radius, spec.focused);
    DrawGridThumb(c, spec, thumb, ui_theme, gs);
    const float title_f = f * (gs ? kGridTitleScaleGame : kGridTitleScaleModern);
    const float sub_f = gs ? f : (f * kGridSubScaleModern);
    const float ty = thumb.y1 + (pad * kCardHalf);
    const float text_x = spec.card.x0 + pad +
                         (gs ? (kGridTextIndentPx * static_cast<float>(GamePixelScale(c))) : 0.0F);
    const float title_h = MeasureUIText(c, spec.title, title_f, ui_theme, true).y;
    DrawGridTitle(c, spec, ui_theme, title_f, ty, text_x, title_h, lift);
    DrawGridSubtitle(c, spec, thumb, ui_theme, sub_f, ty, title_h, text_x, gs);
    if (!spec.badge.empty())
    {
        const float bf = f * kGridBadgeScale;
        DrawPillBadge(c, {text_x, ty + title_h + (f * kGridBadgeGapEm)}, spec.badge, bf,
                      ui_theme.card_active, ui_theme.accent, spec.alpha);
    }
    if (spec.note_probe)
    {
        c.Note(ProbeKind::Label, spec.title, spec.card);
    }
    if (spec.note_title_probe)
    {
        c.Note(ProbeKind::Label, "grid-card", spec.card);
    }
}

void DrawEmptyState(const Canvas& c, const EmptyStateSpec& spec, const ui::UITheme& ui_theme)
{
    if (spec.area.Empty())
    {
        return;
    }
    if (spec.draw_box)
    {
        DrawUIBox(c, spec.area, ui_theme, spec.alpha, spec.radius, false);
    }
    const float pad = spec.font;
    const float max_w = std::max(kComponentUnitWidth, spec.area.W() - (pad * kEmptyBoxPadEm));
    const std::string title = FitUIText(c, spec.title, spec.font, max_w, ui_theme, true);
    const float title_h = MeasureUIText(c, title, spec.font, ui_theme, true).y;
    const float cy = (spec.area.y0 + spec.area.y1) * kCardHalf;
    const float title_y = spec.help.empty() ? (cy - (title_h * kCardHalf))
                                            : (cy - title_h - (spec.font * kEmptyTitleOffsetEm));
    DrawUIText(
        c,
        {spec.area.x0 +
             ((spec.area.W() - MeasureUIText(c, title, spec.font, ui_theme, true).x) * kCardHalf),
         title_y},
        spec.font, ui_theme.accent, spec.alpha, title, ui_theme, true);
    if (!spec.help.empty())
    {
        const float help_f = spec.font * kEmptyHelpScale;
        const std::string help = FitUIText(c, spec.help, help_f, max_w, ui_theme);
        DrawUIText(c,
                   {spec.area.x0 +
                        ((spec.area.W() - MeasureUIText(c, help, help_f, ui_theme).x) * kCardHalf),
                    title_y + title_h + (help_f * kEmptyLineGapFrac)},
                   help_f, ui_theme.text_secondary, spec.alpha, help, ui_theme);
    }
    if (spec.note_probe)
    {
        c.Note(ProbeKind::Label, spec.title, spec.area);
    }
}

void DrawProgressBar(const Canvas& c, const ProgressBarSpec& spec, const ui::UITheme& ui_theme)
{
    if (spec.bar.Empty())
    {
        return;
    }
    const float radius = std::min(spec.radius, spec.bar.H() * kCardHalf);
    c.Fill(spec.bar, Color(ui_theme.border, spec.alpha), radius);
    const float fraction =
        spec.indeterminate ? kIndeterminateFraction : std::clamp(spec.fraction, 0.0F, 1.0F);
    if (fraction > 0.0F)
    {
        const Rect fill{spec.bar.x0, spec.bar.y0, spec.bar.x0 + (spec.bar.W() * fraction),
                        spec.bar.y1};
        c.Fill(fill, Color(ui_theme.accent, spec.alpha), radius);
    }
    if (!spec.label.empty())
    {
        const std::string label = FitUIText(c, spec.label, spec.font, spec.bar.W(), ui_theme);
        const Vec2 size = MeasureUIText(c, label, spec.font, ui_theme);
        DrawUIText(c,
                   {(spec.bar.x0 + spec.bar.x1 - size.x) * kCardHalf,
                    spec.bar.y0 + ((spec.bar.H() - size.y) * kCardHalf)},
                   spec.font, ui_theme.text_primary, spec.alpha, label, ui_theme);
    }
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.bar);
    }
}

namespace
{
constexpr float kBadgePadXEm = 0.6F;
constexpr float kBadgePadXScale = 2.0F;
constexpr float kBadgePadYFraction = 1.2F;
constexpr float kMaxBadgeWidthEm = 28.0F;
constexpr float kToneTintAlpha = 0.16F;
constexpr float kActionPadEm = 1.1F;
constexpr float kActionCursorGapEm = 0.35F;
constexpr float kDisabledAlphaScale = 0.55F;

Color4 ToneColor(StatusTone tone, const ui::UITheme& ui_theme) noexcept
{
    constexpr Color4 kSuccess{0.596F, 0.765F, 0.475F, 1.0F};
    constexpr Color4 kWarning{0.898F, 0.753F, 0.482F, 1.0F};
    switch (tone)
    {
    case StatusTone::Success:
        return kSuccess;
    case StatusTone::Warning:
        return kWarning;
    case StatusTone::Error:
        return ui_theme.danger;
    case StatusTone::Info:
        break;
    }
    return ui_theme.accent;
}
} // namespace

float MeasureStatusBadge(const Canvas& c, std::string_view text, float font)
{
    const Vec2 size = MeasureUIText(c, text, font, ui::MakeNeutralTheme(), true);
    return size.x + (font * kBadgePadXEm * kBadgePadXScale);
}

float DrawStatusBadge(const Canvas& c, const StatusBadgeSpec& spec, const ui::UITheme& ui_theme)
{
    const Color4 tone = ToneColor(spec.tone, ui_theme);
    const std::string fitted =
        FitUIText(c, spec.text, spec.font, spec.font * kMaxBadgeWidthEm, ui_theme, true);
    const float w = MeasureStatusBadge(c, fitted, spec.font);
    const float h =
        MeasureUIText(c, fitted, spec.font, ui_theme, true).y + (spec.font * kBadgePadYFraction);
    const Rect pill{spec.pos.x, spec.pos.y, spec.pos.x + w, spec.pos.y + h};
    c.Fill(pill, Color(Color4{tone.r, tone.g, tone.b, kToneTintAlpha}, spec.alpha),
           h * kComponentsHalf);
    c.Border(pill, Color(tone, spec.alpha), 1.0F, h * kComponentsHalf);
    DrawUIText(c,
               {pill.x0 + (spec.font * kBadgePadXEm),
                pill.y0 + ((pill.H() - MeasureUIText(c, fitted, spec.font, ui_theme, true).y) *
                           kComponentsHalf)},
               spec.font, tone, spec.alpha, fitted, ui_theme, true);
    return w;
}

void DrawActionButtonFocus(const Canvas& c, const ActionButtonSpec& spec,
                           const ui::UITheme& ui_theme, float alpha)
{
    if (!spec.focused)
    {
        return;
    }
    DrawFocusFrame(c, spec.rect, ui_theme, alpha, spec.radius, true);
    c.Note(ProbeKind::Region, "focus", spec.rect);
    if (ui_theme.HasGameStyle())
    {
        DrawCursorSprite(c,
                         {spec.rect.x0 + (spec.font * kActionCursorGapEm),
                          (spec.rect.y0 + spec.rect.y1) * kComponentsHalf},
                         spec.font, ui_theme, alpha);
    }
}

Color4 ActionButtonTextColor(const ActionButtonSpec& spec, const ui::UITheme& ui_theme) noexcept
{
    if (spec.disabled)
    {
        return ui_theme.text_muted;
    }
    if (spec.primary || spec.focused || spec.hovered)
    {
        return ui_theme.accent;
    }
    return ui_theme.text_primary;
}

void DrawActionButton(const Canvas& c, const ActionButtonSpec& spec, const ui::UITheme& ui_theme)
{
    if (spec.rect.Empty())
    {
        return;
    }
    const float alpha = spec.disabled ? spec.alpha * kDisabledAlphaScale : spec.alpha;
    const bool emphasized = spec.focused || spec.hovered || spec.primary;
    if (spec.primary)
    {
        c.Fill(spec.rect, Color(ui_theme.accent_tint, alpha), spec.radius);
    }
    DrawUIBox(c, spec.rect, ui_theme, alpha, spec.radius, spec.focused || spec.hovered,
              spec.primary && spec.focused);
    DrawActionButtonFocus(c, spec, ui_theme, alpha);
    const float pad = spec.font * kActionPadEm;
    const float max_w = std::max(kComponentUnitWidth, spec.rect.W() - (pad * kBadgePadXScale));
    const std::string label = FitUIText(c, spec.label, spec.font, max_w, ui_theme, true);
    const Vec2 text_size = MeasureUIText(c, label, spec.font, ui_theme, true);
    DrawUIText(c,
               {spec.rect.x0 + ((spec.rect.W() - text_size.x) * kComponentsHalf),
                spec.rect.y0 + ((spec.rect.H() - text_size.y) * kComponentsHalf)},
               spec.font, ActionButtonTextColor(spec, ui_theme), alpha, label, ui_theme, true,
               emphasized);
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.rect);
    }
}

void DrawDropZone(const Canvas& c, const DropZoneSpec& spec, const ui::UITheme& ui_theme)
{
    if (spec.zone.Empty())
    {
        return;
    }
    const bool focused = spec.drag_over && !spec.disabled;
    DrawUIBox(c, spec.zone, ui_theme, spec.alpha, spec.radius, focused, spec.drag_over);
    if (spec.drag_over && !spec.disabled)
    {
        c.Fill(spec.zone, Color(ui_theme.accent_tint, spec.alpha), spec.radius);
    }
    const float pad = spec.font;
    const float max_w = std::max(kComponentUnitWidth, spec.zone.W() - (pad * kEmptyBoxPadEm));
    const std::string title = FitUIText(c, spec.title, spec.font, max_w, ui_theme, true);
    const float title_h = MeasureUIText(c, title, spec.font, ui_theme, true).y;
    const float cy = (spec.zone.y0 + spec.zone.y1) * kCardHalf;
    Color4 title_col = focused ? ui_theme.accent : ui_theme.text_primary;
    if (spec.disabled)
    {
        title_col = ui_theme.text_muted;
    }
    DrawUIText(
        c,
        {spec.zone.x0 +
             ((spec.zone.W() - MeasureUIText(c, title, spec.font, ui_theme, true).x) * kCardHalf),
         cy - title_h - (spec.font * kDropTitleOffsetEm)},
        spec.font, title_col, spec.alpha, title, ui_theme, true);
    if (!spec.hint.empty())
    {
        const float hint_f = spec.font * kEmptyHelpScale;
        const std::string hint = FitUIText(c, spec.hint, hint_f, max_w, ui_theme);
        DrawUIText(c,
                   {spec.zone.x0 +
                        ((spec.zone.W() - MeasureUIText(c, hint, hint_f, ui_theme).x) * kCardHalf),
                    cy + (spec.font * kDropTitleOffsetEm)},
                   hint_f, ui_theme.text_secondary, spec.alpha, hint, ui_theme);
    }
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.zone);
    }
}

void DrawSetupCard(const Canvas& c, const SetupCardSpec& spec, const ui::UITheme& ui_theme)
{
    if (spec.panel.Empty())
    {
        return;
    }
    const bool gs = ui_theme.HasGameStyle();
    if (gs)
    {
        DrawGameSubBox(c, spec.panel, ui_theme, spec.alpha, spec.focused, true);
    }
    else
    {
        DrawThemedPanel(c, spec.panel, ui_theme, spec.alpha, spec.radius);
        if (spec.focused)
        {
            DrawFocusFrame(c, spec.panel, ui_theme, spec.alpha, spec.radius, true);
        }
    }
    const float pad = spec.font;
    const float max_w = std::max(kComponentUnitWidth, spec.panel.W() - (pad * kEmptyBoxPadEm));
    const std::string title = FitUIText(c, spec.title, spec.font, max_w, ui_theme, true);
    DrawUIText(c, {spec.panel.x0 + pad, spec.panel.y0 + pad}, spec.font, ui_theme.accent,
               spec.alpha, title, ui_theme, true);
    if (!spec.body.empty())
    {
        const float body_f = spec.font * kSetupBodyScale;
        const std::string body = FitUIText(c, spec.body, body_f, max_w, ui_theme);
        DrawUIText(c, {spec.panel.x0 + pad, spec.panel.y0 + pad + (spec.font * kSetupBodyOffsetEm)},
                   body_f, ui_theme.text_secondary, spec.alpha, body, ui_theme);
    }
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.panel);
    }
}

void DrawReaderPanel(const Canvas& c, const ReaderPanelSpec& spec, const ui::UITheme& ui_theme)
{
    if (spec.panel.Empty())
    {
        return;
    }
    DrawThemedPanel(c, spec.panel, ui_theme, spec.alpha, spec.radius);
    if (!spec.sidebar.Empty())
    {
        DrawUIBox(c, spec.sidebar, ui_theme, spec.alpha, spec.radius, spec.sidebar_focused);
    }
    if (!spec.content.Empty())
    {
        DrawUIBox(c, spec.content, ui_theme, spec.alpha, spec.radius, !spec.sidebar_focused);
    }
    const float pad = spec.font;
    const float max_w = std::max(kComponentUnitWidth, spec.panel.W() - (pad * kEmptyBoxPadEm));
    const std::string title = FitUIText(c, spec.title, spec.font, max_w, ui_theme, true);
    DrawUIText(c, {spec.panel.x0 + pad, spec.panel.y0 + (pad * kCardHalf)}, spec.font,
               ui_theme.accent, spec.alpha, title, ui_theme, true);
    if (!spec.breadcrumb.empty())
    {
        const float crumb_f = spec.font * kReaderCrumbScale;
        const std::string crumb = FitUIText(c, spec.breadcrumb, crumb_f, max_w, ui_theme);
        DrawUIText(c, {spec.panel.x0 + pad, spec.panel.y0 + (pad * kCardHalf) + spec.font}, crumb_f,
                   ui_theme.text_secondary, spec.alpha, crumb, ui_theme);
    }
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.panel);
    }
}

} // namespace ui
