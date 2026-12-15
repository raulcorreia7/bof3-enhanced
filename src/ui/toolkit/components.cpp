#include "ui/toolkit/components.h"

#include "base/math.h"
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

namespace engine::ui
{
namespace
{
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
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
              const theme::UiTheme& ui_theme, bool bold = false)
{
    if (!ui_theme.HasGameFont())
    {
        return cy - (font * kHalf);
    }
    return std::floor(cy - (MeasureUiText(c, text, font, ui_theme, bold).y * kHalf));
}

void DrawStepperArrows(const Canvas& c, const StepperValueSpec& spec,
                       const theme::UiTheme& ui_theme)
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
                       const theme::UiTheme& ui_theme)
{
    if (!spec.has_slider || spec.track.Empty())
    {
        return;
    }
    const float frac = core::Clamp(spec.slider_fraction, 0.0F, 1.0F);
    DrawSliderTrack(c, spec.track, frac, ui_theme, spec.alpha);
    const float radius = std::min(spec.track.H(), spec.track.W() * kHalf);
    const float x = core::Clamp(spec.track.x0 + (spec.track.W() * frac), spec.track.x0 + radius,
                                spec.track.x1 - radius);
    const Color4 outer = spec.editing || spec.focused ? ui_theme.accent : ui_theme.rail;
    c.CircleFilled({x, cy}, radius, Color(outer, spec.alpha));
    c.CircleFilled({x, cy}, radius * kThumbFillScale, Color(ui_theme.text_primary, spec.alpha));
}
} // namespace

void DrawStepperValue(const Canvas& c, const StepperValueSpec& spec, const theme::UiTheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float cy = (spec.row.y0 + spec.row.y1) * kHalf;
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
    const float mid = (spec.arrow_l.x1 + spec.arrow_r.x0) * kHalf;
    const std::string vt = FitUiText(c, spec.value_text, spec.font, inner_w, ui_theme, true);
    const float tw = MeasureUiText(c, vt, spec.font, ui_theme, true).x;
    const bool highlight = spec.editing || (gs && spec.focused);
    const Color4 text_col = highlight ? ui_theme.accent : ui_theme.text_primary;
    DrawUiText(c, {mid - (tw * kHalf), CenterY(c, cy, vt, spec.font, ui_theme, true)}, spec.font,
               text_col, spec.alpha, vt, ui_theme, true, highlight);
    c.Note(ProbeKind::Value, spec.label, spec.value);
    DrawStepperArrows(c, spec, ui_theme);
    DrawStepperSlider(c, spec, cy, ui_theme);
}

void DrawSectionHeader(const Canvas& c, const Rect& area, std::string_view title, float font,
                       float pad_x, float alpha, const theme::UiTheme& ui_theme, bool draw_divider,
                       bool note_probe)
{
    if (area.Empty())
    {
        return;
    }
    const float tx = area.x0 + pad_x;
    const float max_w = std::max(1.0F, area.x1 - tx - pad_x);
    const std::string label = FitUiText(c, title, font, max_w, ui_theme, true);
    const float cy = (area.y0 + area.y1) * kHalf;
    DrawUiText(c, {tx, CenterY(c, cy, label, font, ui_theme, true)}, font, ui_theme.accent, alpha,
               label, ui_theme, true);
    if (note_probe)
    {
        c.Note(ProbeKind::Label, "header",
               {tx, area.y0, tx + MeasureUiText(c, label, font, ui_theme, true).x, area.y1});
    }
    if (draw_divider)
    {
        c.Line({area.x0, area.y1 - 1.0F}, {area.x1, area.y1 - 1.0F}, Color(ui_theme.border, alpha));
    }
}

void DrawSearchBarBox(const Canvas& c, const SearchBarSpec& spec, const theme::UiTheme& ui_theme)
{
    DrawUiBox(c, spec.bar, ui_theme, spec.alpha, spec.radius, spec.active);
    const std::string fit_search = FitUiText(
        c, spec.text, spec.mono_font, std::max(kMinSearchFitPx, spec.bar.W() - spec.pad), ui_theme);
    const Vec2 ssz = c.Measure(fit_search, spec.mono_font);
    const Color4 text_col = spec.has_text ? ui_theme.text_primary : ui_theme.text_muted;
    c.Text({spec.bar.x0 + (spec.pad * kHalf), spec.bar.y0 + ((spec.bar.H() - ssz.y) * kHalf)},
           spec.mono_font, Color(text_col), fit_search);

    const Color32 match_col = Color(spec.has_matches ? ui_theme.accent : ui_theme.text_muted);
    for (const auto& [rect, sym] : {std::pair{spec.prev_btn, "<"}, std::pair{spec.next_btn, ">"}})
    {
        if (rect.Empty())
        {
            continue;
        }
        DrawUiBox(c, rect, ui_theme, spec.alpha, spec.radius, false);
        const Vec2 msz = c.Measure(sym, spec.font, true);
        c.Text({rect.x0 + ((rect.W() - msz.x) * kHalf), rect.y0 + ((rect.H() - msz.y) * kHalf)},
               spec.font, match_col, sym, true);
    }
}

void DrawFooterHintBar(const Canvas& c, const FooterHintBarSpec& spec, Device device,
                       const Keybindings& bindings, const theme::UiTheme& ui_theme)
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
        const float half_pad = spec.pad * kHalf;
        inner = {spec.area.x0 + half_pad, spec.area.y0, spec.area.x1 - half_pad, spec.area.y1};
    }
    Rect hints_area = inner;
    float status_x = inner.x1;
    Vec2 st_sz{};
    if (!spec.status.empty())
    {
        st_sz = c.Measure(spec.status, spec.status_font);
        status_x = std::max(inner.x0, inner.x1 - st_sz.x);
        hints_area.x1 = std::max(inner.x0, status_x - spec.pad);
    }
    c.PushClipRect(spec.area, true);
    DrawHints(c, hints_area, spec.hint_font, spec.hints, bindings, device, true, &ui_theme);
    if (!spec.status.empty())
    {
        c.Text({status_x, inner.y0 + ((inner.H() - st_sz.y) * kHalf)}, spec.status_font,
               Color(ui_theme.text_secondary, spec.alpha), spec.status);
    }
    c.PopClipRect();
    if (!spec.probe_name.empty())
    {
        c.Note(ProbeKind::Region, spec.probe_name, spec.area);
    }
}

void DrawConfirmDialogBox(const Canvas& c, const ConfirmDialogSpec& spec,
                          const theme::UiTheme& ui_theme)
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
        DrawUiText(c, {spec.box.x0 + (spec.font * (kDialogPadXFrac * kHalf)), y}, spec.font,
                   ui_theme.text_primary, spec.alpha, line, ui_theme);
        y += spec.font * kDialogLineHeightFrac;
    }
    for (int i = 0; i < 2; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const Rect& r = spec.buttons[idx];
        const bool sel = spec.selected == i;
        DrawUiBox(c, r, ui_theme, spec.alpha, spec.radius, sel);
        if (gs && sel)
        {
            DrawCursorSprite(c, {r.x0 + (spec.font * kDialogBtnCursorFrac), (r.y0 + r.y1) * kHalf},
                             spec.font, ui_theme, spec.alpha);
        }
        const Vec2 t = MeasureUiText(c, spec.labels[idx], spec.font, ui_theme, true);
        DrawUiText(c, {r.x0 + ((r.W() - t.x) * kHalf), r.y0 + ((r.H() - t.y) * kHalf)}, spec.font,
                   i == 1 ? ui_theme.danger : ui_theme.text_primary, spec.alpha, spec.labels[idx],
                   ui_theme, true, gs && sel);
    }
}

} // namespace engine::ui
