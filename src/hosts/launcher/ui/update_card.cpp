#include "engine/core/build_info.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "engine/updater/update.h"
#include "hosts/launcher/flow.h"
#include "hosts/launcher/state.h"
#include "hosts/launcher/ui/card.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kHandheldWidthMin = 1100.0F;
constexpr float kHandheldWidthMax = 1360.0F;
constexpr float kHandheldHeightMin = 700.0F;
constexpr float kHandheldHeightMax = 860.0F;
constexpr float kHandheldMaxAspect = 1.65F;
constexpr float kHandheldSafeInsetFrac = 0.05F; // SMPTE ST 2046-1 90% Title Safe.
constexpr float kDesktopSafeInsetFrac = 0.035F; // SMPTE ST 2046-1 93% Action Safe.
constexpr float kLineHeightFactor = 1.38F;
constexpr float kCompactLineHeightFactor = 1.24F;
constexpr float kProgressBarHeightPx = 12.0F;
constexpr float kProgressBarMinPx = 8.0F;
constexpr float kProgressFraction = 0.45F;
constexpr float kBadgeGapPx = 8.0F;
constexpr float kBulletIndentEm = 1.05F;
constexpr float kBulletRadiusFactor = 0.17F;
constexpr float kNotesBoxPadPx = 10.0F;
constexpr float kNotesMaxHeightFrac = 0.24F;
constexpr float kButtonMinWidthPx = 112.0F;
constexpr float kTextFitTolerancePx = 0.5F;
constexpr std::size_t kMaxHighlights = 3U;
constexpr std::size_t kMaxHighlightChars = 96U;
constexpr ui::Color4 kScrimColor{0.035F, 0.042F, 0.052F, 0.96F};

[[nodiscard]] bool IsHandheldViewport(const ui::UIFrame& frame, const ui::UITheme& theme) noexcept
{
    if (theme.layout_style == ui::UILayoutStyle::Handheld)
    {
        return true;
    }
    const float w = frame.size.x;
    const float h = frame.size.y;
    return h > 0.0F && w >= kHandheldWidthMin && w <= kHandheldWidthMax &&
           h >= kHandheldHeightMin && h <= kHandheldHeightMax && (w / h) <= kHandheldMaxAspect;
}

[[nodiscard]] ui::Rect ComputeClientSafeArea(const ui::UIFrame& frame, bool handheld) noexcept
{
    // Strictly derived from client/platform resolution (never frame.game / internal_res).
    const ui::Rect base_safe = frame.Safe();
    const float inset_frac = handheld ? kHandheldSafeInsetFrac : kDesktopSafeInsetFrac;
    const ui::Rect smpte{frame.size.x * inset_frac, frame.size.y * inset_frac,
                         frame.size.x * (1.0F - inset_frac), frame.size.y * (1.0F - inset_frac)};
    const float x0 = std::max(base_safe.x0, smpte.x0);
    const float y0 = std::max(base_safe.y0, smpte.y0);
    const float x1 = std::min(base_safe.x1, smpte.x1);
    const float y1 = std::min(base_safe.y1, smpte.y1);
    if (x1 - x0 > 1.0F && y1 - y0 > 1.0F)
    {
        return {x0, y0, x1, y1};
    }
    return base_safe;
}

[[nodiscard]] std::string FitLine(const ui::Canvas& c, std::string_view text, float size,
                                  float max_w, const ui::UITheme& theme, bool bold)
{
    return ui::FitUIText(c, text, size, max_w, theme, bold);
}

[[nodiscard]] float LineStep(float font_px, bool tiny) noexcept
{
    return font_px * (tiny ? kCompactLineHeightFactor : kLineHeightFactor);
}

[[nodiscard]] float WrappedHeight(const std::vector<std::string>& lines, float size, bool tiny)
{
    if (lines.empty())
    {
        return 0.0F;
    }
    return static_cast<float>(lines.size()) * LineStep(size, tiny);
}

struct ButtonPlan
{
    std::vector<ui::Vec2> sizes;
    float height = 0.0F;
};

[[nodiscard]] std::string_view DisplayActionLabel(const CardModel& model, CardAction action,
                                                  const Strings& strings) noexcept
{
    if (model.page == Page::Progress && action == CardAction::Later)
    {
        return strings.cancel;
    }
    return ActionLabel(action, strings);
}

ButtonPlan PlanButtons(const ui::Canvas& c, const CardModel& model, const Strings& strings,
                       float font, float inner_w, float button_h, float button_gap,
                       const ui::UITheme& theme)
{
    ButtonPlan plan;
    for (const CardAction action : model.actions)
    {
        const std::string_view label = DisplayActionLabel(model, action, strings);
        const float text_w = ui::MeasureUIText(c, label, font, theme, true).x;
        const float want = std::min(inner_w, std::max(text_w + (font * 2.4F), kButtonMinWidthPx));
        plan.sizes.emplace_back(want, button_h);
    }
    float row_x = 0.0F;
    int rows = 0;
    for (const ui::Vec2& size : plan.sizes)
    {
        if (row_x > 0.0F && row_x + size.x > inner_w)
        {
            row_x = 0.0F;
            ++rows;
        }
        row_x += size.x + button_gap;
    }
    if (!plan.sizes.empty())
    {
        ++rows;
    }
    const auto row_count = static_cast<float>(rows);
    plan.height = rows == 0 ? 0.0F : (row_count * button_h) + ((row_count - 1.0F) * button_gap);
    return plan;
}

struct CardMetrics
{
    ui::Rect safe{};
    bool handheld = false;
    bool tiny = false;
    float avail_h = 0.0F;
    float card_w = 0.0F;
    float pad = 0.0F;
    float inner_w = 0.0F;
    float gap = 0.0F;
    float button_h = 0.0F;
    float button_gap = 0.0F;
};

CardMetrics ComputeCardMetrics(const ui::UIFrame& frame, const ui::UITheme& theme)
{
    CardMetrics m;
    m.handheld = IsHandheldViewport(frame, theme);
    m.safe = ComputeClientSafeArea(frame, m.handheld);
    m.tiny = m.safe.H() < 520.0F;
    // Uniform client-resolution scale only (frame.scale); never stretched on 21:9/32:9 and never
    // coupled to frame.game / internal_res.
    const float s = frame.scale;
    if (m.handheld && !m.tiny)
    {
        m.pad = std::clamp(theme.space_lg * s, 22.0F, 32.0F);
        m.gap = std::clamp(theme.space_md * s, 12.0F, 20.0F);
        m.button_h = std::clamp(46.0F * s, 48.0F, 60.0F);
        m.card_w = std::min(m.safe.W(), std::clamp(660.0F * s, 600.0F, 880.0F));
    }
    else if (!m.tiny)
    {
        m.pad = std::clamp(theme.space_lg * s, 18.0F, 28.0F);
        m.gap = std::clamp(theme.space_md * s, 10.0F, 18.0F);
        m.button_h = std::clamp(44.0F * s, 44.0F, 54.0F);
        m.card_w = std::min(m.safe.W(), std::clamp(580.0F * s, 540.0F, 840.0F));
    }
    else
    {
        m.pad = std::max(12.0F, 14.0F * s);
        m.gap = std::max(6.0F, 8.0F * s);
        m.button_h = 44.0F; // Preserve generous hit target even at 640x360.
        m.card_w = std::min(m.safe.W(), std::max(400.0F, 580.0F * s));
    }
    m.avail_h = std::max(1.0F, m.safe.H());
    m.inner_w = std::max(1.0F, m.card_w - (m.pad * kDouble));
    m.button_gap = std::max(8.0F, m.gap * 0.75F);
    return m;
}

void ApplyCardFonts(CardLayout& out, const ui::UIFrame& frame, const CardMetrics& m,
                    const ui::UITheme& theme)
{
    const float s = frame.scale;
    out.handheld = m.handheld;
    out.button_height = m.button_h;
    if (m.handheld && !m.tiny)
    {
        out.heading_font = std::clamp(24.0F * s, 26.0F, 36.0F);
        out.title_font = std::clamp(17.0F * s, 18.5F, 25.0F);
        out.body_font = std::clamp(16.5F * s, 18.0F, 24.0F);
        out.note_font = std::clamp(16.0F * s, 18.0F, 22.0F);
        out.badge_font = std::clamp(13.0F * s, 14.0F, 18.0F);
        out.action_font = std::clamp(15.0F * s, 16.0F, 21.0F);
    }
    else if (!m.tiny)
    {
        out.heading_font = std::clamp(21.0F * s, 22.0F, 32.0F);
        out.title_font = std::clamp(16.0F * s, 16.0F, 22.0F);
        out.body_font = std::clamp(15.0F * s, 15.0F, 21.0F);
        out.note_font = std::clamp(13.5F * s, 13.5F, 19.0F);
        out.badge_font = std::clamp(12.0F * s, 12.0F, 16.0F);
        out.action_font = std::clamp(14.0F * s, 14.0F, 19.0F);
    }
    else
    {
        out.heading_font = std::max(15.0F, 18.0F * s);
        out.title_font = std::max(12.0F, 14.0F * s);
        out.body_font = std::max(11.0F, 12.5F * s);
        out.note_font = std::max(10.5F, 11.5F * s);
        out.badge_font = std::max(10.0F, 11.0F * s);
        out.action_font = std::max(11.5F, 12.5F * s);
    }
    out.radius =
        theme.layout_style == ui::UILayoutStyle::Classic ? theme.radius_sm : (theme.radius_lg * s);
}

struct SectionMetrics
{
    bool has_versions = false;
    bool has_title = false;
    bool has_toggle = false;
    bool show_notes_box = false;
    float badge_h = 0.0F;
    float heading_h = 0.0F;
    float versions_h = 0.0F;
    float title_h = 0.0F;
    float body_gap = 0.0F;
    float bar_h = 0.0F;
    float toggle_h = 0.0F;
    float notes_box_h = 0.0F;
    float button_area_h = 0.0F;
};

struct BodyPlan
{
    std::vector<std::string> highlight_lines;
    std::vector<std::size_t> bullet_line_counts;
    std::vector<std::string> message_lines;
    std::vector<std::string> note_lines;
    float highlights_h = 0.0F;
    float message_h = 0.0F;
    float progress_text_h = 0.0F;
    float height = 0.0F;
};

SectionMetrics MeasureSections(const ui::Canvas& c, const CardModel& model,
                               const CardLayout& layout, const CardMetrics& metrics,
                               float button_area_h, const ui::UITheme& theme)
{
    SectionMetrics s;
    s.badge_h = std::max(layout.badge_font * 2.0F, metrics.handheld ? 28.0F : 22.0F);
    s.heading_h = ui::MeasureUIText(c, "Ag", layout.heading_font, theme, true).y;
    s.has_versions = !model.versions.empty();
    s.versions_h =
        s.has_versions ? ui::MeasureUIText(c, model.versions, layout.title_font, theme).y : 0.0F;
    s.has_title = !model.title.empty();
    s.title_h =
        s.has_title ? ui::MeasureUIText(c, model.title, layout.title_font, theme, true).y : 0.0F;
    s.body_gap = (s.has_versions || s.has_title) ? metrics.gap * 0.5F : 0.0F;
    s.bar_h = (model.page == Page::Progress || model.indeterminate)
                  ? std::max(c.Frame().scale * kProgressBarHeightPx, kProgressBarMinPx)
                  : 0.0F;
    s.has_toggle = model.has_expandable_notes && !model.notes.empty() &&
                   model.page == Page::Available && !metrics.tiny;
    s.toggle_h = s.has_toggle ? std::max(layout.note_font * 1.7F, 30.0F) : 0.0F;
    s.show_notes_box = !model.notes.empty() && (model.notes_expanded || !s.has_toggle);
    s.button_area_h = button_area_h;
    return s;
}

BodyPlan PlanBody(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                  const CardMetrics& metrics, SectionMetrics& sections, const ui::UITheme& theme)
{
    BodyPlan plan;
    const float line_step = LineStep(layout.body_font, metrics.tiny);
    const float bullet_w = std::max(1.0F, metrics.inner_w - (layout.body_font * kBulletIndentEm));
    for (const std::string& bullet : model.highlights)
    {
        std::vector<std::string> wrapped = ui::WrapTextLines(
            c, bullet, layout.body_font, bullet_w, theme,
            {.preserve_newlines = false, .collapse_overflow = true, .max_lines = 2U});
        if (wrapped.empty())
        {
            wrapped.push_back(ui::FitUIText(c, bullet, layout.body_font, bullet_w, theme));
        }
        plan.bullet_line_counts.push_back(wrapped.size());
        for (std::string& line : wrapped)
        {
            plan.highlight_lines.push_back(std::move(line));
        }
    }
    plan.highlights_h = static_cast<float>(plan.highlight_lines.size()) * line_step;
    if (!plan.bullet_line_counts.empty())
    {
        plan.highlights_h +=
            static_cast<float>(plan.bullet_line_counts.size()) * (metrics.gap * 0.2F);
    }

    if (model.highlights.empty() || model.page == Page::Failed || model.page == Page::Progress)
    {
        plan.message_lines =
            ui::WrapTextLines(c, model.message, layout.body_font, metrics.inner_w, theme,
                              {.preserve_newlines = false,
                               .collapse_overflow = true,
                               .max_lines = metrics.tiny ? 2U : 3U});
        plan.message_h = WrappedHeight(plan.message_lines, layout.body_font, metrics.tiny);
    }

    if (sections.show_notes_box && !model.notes.empty())
    {
        const float note_pad = metrics.tiny ? 6.0F : kNotesBoxPadPx;
        plan.note_lines =
            ui::WrapTextLines(c, model.notes, layout.note_font,
                              std::max(1.0F, metrics.inner_w - (note_pad * kDouble)), theme,
                              {.preserve_newlines = true, .collapse_overflow = false});
        const float raw_h =
            WrappedHeight(plan.note_lines, layout.note_font, metrics.tiny) + (note_pad * kDouble);
        sections.notes_box_h = std::min(metrics.safe.H() * kNotesMaxHeightFrac, raw_h);
    }

    const float toggle_h = sections.has_toggle ? (sections.toggle_h + metrics.gap * 0.45F) : 0.0F;
    const float notes_h =
        sections.show_notes_box ? (sections.notes_box_h + metrics.gap * 0.5F) : 0.0F;
    plan.progress_text_h = (sections.bar_h > 0.0F && !model.progress_text.empty())
                               ? LineStep(layout.note_font, metrics.tiny)
                               : 0.0F;
    const float bar_h =
        sections.bar_h > 0.0F ? (metrics.gap * 0.5F) + sections.bar_h + plan.progress_text_h : 0.0F;

    const float max_body_h =
        std::max(1.0F, metrics.avail_h - (metrics.pad * kDouble) - sections.badge_h - metrics.gap -
                           sections.heading_h - sections.body_gap - sections.versions_h -
                           sections.title_h - metrics.gap - sections.button_area_h);
    const float raw_body = plan.highlights_h + plan.message_h + toggle_h + notes_h + bar_h;
    const float min_body = metrics.tiny ? 24.0F : 40.0F;
    plan.height = std::clamp(raw_body, min_body, std::max(min_body, max_body_h));
    return plan;
}

float PlaceHeaderSections(CardLayout& out, const SectionMetrics& sections,
                          const CardMetrics& metrics)
{
    float y = out.inner.y0;
    out.badge = {out.inner.x0, y, out.inner.x1, y + sections.badge_h};
    y += sections.badge_h + (metrics.gap * 0.85F);
    out.heading = {out.inner.x0, y, out.inner.x1, y + sections.heading_h};
    y += sections.heading_h;
    if (sections.has_versions)
    {
        y += sections.body_gap * kHalf;
        out.versions = {out.inner.x0, y, out.inner.x1, y + sections.versions_h};
        y += sections.versions_h;
    }
    if (sections.has_title)
    {
        y += sections.has_versions ? sections.body_gap * kHalf : sections.body_gap;
        out.title = {out.inner.x0, y, out.inner.x1, y + sections.title_h};
        y += sections.title_h;
    }
    return y;
}

void PlaceBodySections(CardLayout& out, const CardModel& model, const CardMetrics& metrics,
                       const SectionMetrics& sections, const BodyPlan& body_plan,
                       float header_bottom)
{
    const float actions_top = out.inner.y1 - sections.button_area_h;
    const float body_top =
        std::min(header_bottom + (metrics.gap * 0.65F), std::max(out.inner.y1, actions_top));
    const float body_bottom =
        std::max(body_top, actions_top - (model.actions.empty() ? 0.0F : metrics.gap * 0.7F));
    out.body = {out.inner.x0, body_top, out.inner.x1, body_bottom};

    const float bar_reserve =
        sections.bar_h > 0.0F ? sections.bar_h + body_plan.progress_text_h + (metrics.gap * 0.5F)
                              : 0.0F;
    const float text_bottom = std::max(body_top, body_bottom - bar_reserve);
    const float primary_h = std::min(body_plan.highlights_h + body_plan.message_h,
                                     std::max(0.0F, text_bottom - body_top));
    out.message = {out.body.x0, body_top, out.body.x1, body_top + primary_h};

    float cursor_y = out.message.y1;
    if (sections.has_toggle)
    {
        cursor_y = std::min(text_bottom, cursor_y + (metrics.gap * 0.25F));
        out.notes_toggle = {out.body.x0, cursor_y, out.body.x1,
                            std::min(text_bottom, cursor_y + sections.toggle_h)};
        cursor_y = out.notes_toggle.y1 + (metrics.gap * 0.35F);
    }
    if (sections.show_notes_box)
    {
        out.notes = {out.body.x0, std::min(text_bottom, cursor_y), out.body.x1, text_bottom};
    }
    if (sections.bar_h > 0.0F)
    {
        const float bar_y = body_bottom - body_plan.progress_text_h - sections.bar_h;
        out.progress = {out.body.x0, std::max(body_top, bar_y), out.body.x1,
                        std::max(body_top, bar_y) + sections.bar_h};
    }
}

void PlaceActionRects(CardLayout& out, const ButtonPlan& button_plan, const CardMetrics& metrics,
                      const SectionMetrics& sections)
{
    float x = out.inner.x0;
    float y_button = out.inner.y1 - sections.button_area_h;
    for (const ui::Vec2& size : button_plan.sizes)
    {
        if (x > out.inner.x0 && x + size.x > out.inner.x1)
        {
            x = out.inner.x0;
            y_button += metrics.button_h + metrics.button_gap;
        }
        out.actions.push_back({x, y_button, x + size.x, y_button + size.y});
        x += size.x + metrics.button_gap;
    }
}

CardLayout ComputeLayout(const ui::Canvas& c, const ui::UIFrame& frame, const CardModel& model,
                         const Strings& strings, const ui::UITheme& theme)
{
    CardLayout out;
    const CardMetrics metrics = ComputeCardMetrics(frame, theme);
    ApplyCardFonts(out, frame, metrics, theme);
    const ButtonPlan button_plan = PlanButtons(c, model, strings, out.action_font, metrics.inner_w,
                                               metrics.button_h, metrics.button_gap, theme);
    SectionMetrics sections = MeasureSections(c, model, out, metrics, button_plan.height, theme);
    const BodyPlan body_plan = PlanBody(c, model, out, metrics, sections, theme);

    const float desired_h =
        (metrics.pad * kDouble) + sections.badge_h + (metrics.gap * 0.85F) + sections.heading_h +
        sections.body_gap + sections.versions_h + sections.title_h + (metrics.gap * 0.65F) +
        body_plan.height +
        (sections.button_area_h > 0.0F ? ((metrics.gap * 0.7F) + sections.button_area_h) : 0.0F);
    const float card_h =
        std::min(metrics.avail_h, std::max(desired_h, metrics.tiny ? 200.0F : 250.0F));
    const float card_x = metrics.safe.x0 + ((metrics.safe.W() - metrics.card_w) * kHalf);
    const float card_y = metrics.safe.y0 + ((metrics.safe.H() - card_h) * kHalf);
    out.card = {card_x, card_y, card_x + metrics.card_w, card_y + card_h};
    out.inner = {out.card.x0 + metrics.pad, out.card.y0 + metrics.pad, out.card.x1 - metrics.pad,
                 out.card.y1 - metrics.pad};

    const float header_bottom = PlaceHeaderSections(out, sections, metrics);
    PlaceBodySections(out, model, metrics, sections, body_plan, header_bottom);
    PlaceActionRects(out, button_plan, metrics, sections);
    return out;
}

void DrawWrapped(const ui::Canvas& c, const ui::Rect& area, std::string_view text, float size,
                 ui::Color4 color, float alpha, const ui::UITheme& theme, std::string_view probe,
                 bool tiny)
{
    if (area.Empty() || text.empty())
    {
        return;
    }
    const std::vector<std::string> lines = ui::WrapTextLines(c, text, size, area.W(), theme);
    const float line_step = LineStep(size, tiny);
    float y = area.y0;
    std::size_t drawn = 0U;
    float used_w = 0.0F;
    for (std::size_t i = 0U; i < lines.size(); ++i)
    {
        const ui::Vec2 measured = ui::MeasureUIText(c, lines[i], size, theme);
        if (y + measured.y > area.y1 + kTextFitTolerancePx)
        {
            break;
        }
        const bool more = i + 1U < lines.size();
        const std::string line =
            more && (y + line_step + measured.y > area.y1 + kTextFitTolerancePx)
                ? ui::FitUIText(c, lines[i] + "...", size, area.W(), theme)
                : lines[i];
        ui::DrawUIText(c, {area.x0, y}, size, color, alpha, line, theme);
        used_w = std::max(used_w, ui::MeasureUIText(c, line, size, theme).x);
        y += line_step;
        ++drawn;
    }
    if (drawn > 0U && !probe.empty())
    {
        c.Note(ui::ProbeKind::Label, probe,
               {area.x0, area.y0, std::min(area.x1, area.x0 + used_w), std::min(area.y1, y)});
    }
}

void DrawHighlights(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                    const ui::UITheme& ui_theme, bool tiny)
{
    if (model.highlights.empty() || layout.message.Empty())
    {
        return;
    }
    const float indent = layout.body_font * kBulletIndentEm;
    const float dot_r = std::max(2.5F, layout.body_font * kBulletRadiusFactor);
    const float text_w = std::max(1.0F, layout.message.W() - indent);
    const float step = LineStep(layout.body_font, tiny);
    float y = layout.message.y0;
    float used_w = 0.0F;
    for (const std::string& bullet : model.highlights)
    {
        const std::vector<std::string> lines = ui::WrapTextLines(
            c, bullet, layout.body_font, text_w, ui_theme,
            {.preserve_newlines = false, .collapse_overflow = true, .max_lines = 2U});
        for (std::size_t i = 0U; i < lines.size(); ++i)
        {
            if (y + layout.body_font > layout.message.y1 + kTextFitTolerancePx)
            {
                break;
            }
            if (i == 0U)
            {
                c.CircleFilled({layout.message.x0 + (dot_r * 1.4F), y + (layout.body_font * 0.60F)},
                               dot_r, ui::Color(ui_theme.accent, 0.92F));
            }
            const std::string fitted =
                ui::FitUIText(c, lines[i], layout.body_font, text_w, ui_theme);
            ui::DrawUIText(c, {layout.message.x0 + indent, y}, layout.body_font,
                           ui_theme.text_primary, 0.96F, fitted, ui_theme);
            used_w = std::max(used_w,
                              indent + ui::MeasureUIText(c, fitted, layout.body_font, ui_theme).x);
            y += step;
        }
        y += tiny ? 2.0F : 4.0F;
    }
    c.Note(ui::ProbeKind::Label, "update-message",
           {layout.message.x0, layout.message.y0,
            std::min(layout.message.x1, layout.message.x0 + used_w),
            std::min(layout.message.y1, y)});
}

void DrawCardChrome(const ui::Canvas& c, const ui::UIFrame& frame, const CardLayout& layout,
                    const ui::UITheme& ui_theme)
{
    c.Fill(frame.Window(), ui::Color(kScrimColor));
    ui::DrawThemedPanel(c, layout.card, ui_theme, 1.0F, layout.radius);
    c.Note(ui::ProbeKind::Region, "update-card", layout.card);
}

void DrawCardHeader(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                    const ui::UITheme& ui_theme)
{
    const std::string badge =
        FitLine(c, model.badge, layout.badge_font, layout.inner.W(), ui_theme, true);
    const float badge_w = ui::DrawStatusBadge(c,
                                              {.pos = {layout.badge.x0, layout.badge.y0},
                                               .text = badge,
                                               .tone = ToneForPage(model.page),
                                               .font = layout.badge_font},
                                              ui_theme);
    c.Note(ui::ProbeKind::Region, "update-badge",
           {layout.badge.x0, layout.badge.y0, layout.badge.x0 + badge_w, layout.badge.y1});

    if (!model.verified_badge.empty())
    {
        const float verify_w =
            ui::MeasureStatusBadge(c, model.verified_badge, layout.badge_font, ui_theme);
        if (badge_w + kBadgeGapPx + verify_w <= layout.inner.W())
        {
            (void)ui::DrawStatusBadge(c,
                                      {.pos = {layout.inner.x1 - verify_w, layout.badge.y0},
                                       .text = model.verified_badge,
                                       .tone = ui::StatusTone::Success,
                                       .font = layout.badge_font},
                                      ui_theme);
        }
    }

    const std::string heading =
        FitLine(c, model.heading, layout.heading_font, layout.inner.W(), ui_theme, true);
    ui::DrawUIText(c, {layout.heading.x0, layout.heading.y0}, layout.heading_font,
                   ui_theme.text_primary, 1.0F, heading, ui_theme, true);
    c.Note(
        ui::ProbeKind::Label, "update-heading",
        {layout.heading.x0, layout.heading.y0,
         layout.heading.x0 + ui::MeasureUIText(c, heading, layout.heading_font, ui_theme, true).x,
         layout.heading.y1});
}

void DrawCardTitles(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                    const ui::UITheme& ui_theme)
{
    if (!layout.versions.Empty() && !model.versions.empty())
    {
        const std::string versions =
            FitLine(c, model.versions, layout.title_font, layout.versions.W(), ui_theme, false);
        ui::DrawUIText(c, {layout.versions.x0, layout.versions.y0}, layout.title_font,
                       ui_theme.accent, 1.0F, versions, ui_theme);
        c.Note(ui::ProbeKind::Label, "update-versions",
               {layout.versions.x0, layout.versions.y0,
                layout.versions.x0 + ui::MeasureUIText(c, versions, layout.title_font, ui_theme).x,
                layout.versions.y1});
    }
    if (!layout.title.Empty() && !model.title.empty())
    {
        const std::string title =
            FitLine(c, model.title, layout.title_font, layout.title.W(), ui_theme, true);
        ui::DrawUIText(c, {layout.title.x0, layout.title.y0}, layout.title_font,
                       ui_theme.text_primary, 1.0F, title, ui_theme, true);
        c.Note(ui::ProbeKind::Label, "update-title",
               {layout.title.x0, layout.title.y0,
                layout.title.x0 + ui::MeasureUIText(c, title, layout.title_font, ui_theme, true).x,
                layout.title.y1});
    }
}

void DrawCardProgress(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                      const ui::UITheme& ui_theme)
{
    if (layout.progress.Empty())
    {
        return;
    }
    ui::DrawProgressBar(c,
                        {.bar = layout.progress,
                         .label = {},
                         .fraction = model.page == Page::Progress
                                         ? std::clamp(model.progress, 0.0F, 1.0F)
                                         : kProgressFraction,
                         .font = layout.note_font,
                         .radius = layout.progress.H() * kHalf,
                         .alpha = 1.0F,
                         .indeterminate = model.indeterminate,
                         .probe_name = "update-progress"},
                        ui_theme);
    if (!model.progress_text.empty())
    {
        ui::DrawUIText(
            c, {layout.progress.x0, layout.progress.y1 + 4.0F}, layout.note_font,
            ui_theme.text_secondary, 1.0F,
            FitLine(c, model.progress_text, layout.note_font, layout.progress.W(), ui_theme, false),
            ui_theme);
    }
}

void DrawCardActions(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                     const Strings& strings, int focus, ui::Vec2 mouse, const ui::UITheme& ui_theme)
{
    const float pill_radius = ui_theme.layout_style == ui::UILayoutStyle::Classic
                                  ? ui_theme.radius_sm
                                  : (layout.button_height * kHalf);
    for (std::size_t i = 0U; i < model.actions.size() && i < layout.actions.size(); ++i)
    {
        const ui::Rect& rect = layout.actions[i];
        const bool hovered = rect.Contains(mouse);
        const bool focused = std::cmp_equal(i, focus);
        const bool primary =
            model.actions[i] == CardAction::UpdateNow || model.actions[i] == CardAction::TryAgain;
        const bool tertiary = model.actions[i] == CardAction::SkipVersion;
        const std::string label(DisplayActionLabel(model, model.actions[i], strings));
        ui::DrawActionButton(
            c,
            {.rect = rect,
             .label = label,
             .probe_name = "update-action-" + std::to_string(i),
             .font = layout.action_font,
             .radius = pill_radius,
             .alpha = (primary || focused || hovered) ? 1.0F : (tertiary ? 0.80F : 0.92F),
             .focused = focused,
             .hovered = hovered,
             .primary = primary,
             .disabled = false},
            ui_theme);
    }
}

} // namespace

std::string_view ActionLabel(CardAction action, const Strings& strings) noexcept
{
    switch (action)
    {
    case CardAction::UpdateNow:
        return strings.update_now;
    case CardAction::ApplyOnNextLaunch:
        return strings.apply_on_next_launch;
    case CardAction::SkipVersion:
        return strings.skip_version;
    case CardAction::TryAgain:
        return strings.try_again;
    case CardAction::Later:
        return strings.later;
    case CardAction::None:
        break;
    }
    return {};
}

ui::StatusTone ToneForPage(Page page) noexcept
{
    switch (page)
    {
    case Page::Failed:
        return ui::StatusTone::Error;
    case Page::Available:
        return ui::StatusTone::Success;
    case Page::Progress:
        return ui::StatusTone::Info;
    case Page::Checking:
    case Page::None:
        break;
    }
    return ui::StatusTone::Info;
}

CardLayout LayoutCard(const ui::Canvas& c, const ui::UIFrame& frame, const CardModel& model,
                      const Strings& strings, const ui::UITheme& ui_theme)
{
    return ComputeLayout(c, frame, model, strings, ui_theme);
}

int ActionAt(const CardLayout& layout, ui::Vec2 point) noexcept
{
    for (std::size_t i = 0U; i < layout.actions.size(); ++i)
    {
        if (layout.actions[i].Contains(point))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DrawCard(const ui::Canvas& c, const ui::UIFrame& frame, const CardModel& model,
              const Strings& strings, int focus, ui::Vec2 mouse, const ui::UITheme& ui_theme)
{
    const CardLayout layout = LayoutCard(c, frame, model, strings, ui_theme);
    const bool tiny = frame.Safe().H() < 520.0F;
    DrawCardChrome(c, frame, layout, ui_theme);
    DrawCardHeader(c, model, layout, ui_theme);
    DrawCardTitles(c, model, layout, ui_theme);

    if (!model.highlights.empty() && model.page == Page::Available)
    {
        DrawHighlights(c, model, layout, ui_theme, tiny);
    }
    else
    {
        DrawWrapped(c, layout.message, model.message, layout.body_font, ui_theme.text_primary, 1.0F,
                    ui_theme, "update-message", tiny);
    }

    if (!layout.notes_toggle.Empty() && model.has_expandable_notes)
    {
        const std::string_view label =
            model.notes_expanded ? strings.hide_notes : strings.view_notes;
        const bool hovered = layout.notes_toggle.Contains(mouse);
        const float text_h = ui::MeasureUIText(c, label, layout.note_font, ui_theme, true).y;
        ui::DrawUIText(c,
                       {layout.notes_toggle.x0,
                        layout.notes_toggle.y0 + ((layout.notes_toggle.H() - text_h) * kHalf)},
                       layout.note_font, hovered ? ui_theme.accent : ui_theme.text_secondary, 1.0F,
                       FitLine(c, label, layout.note_font, layout.notes_toggle.W(), ui_theme, true),
                       ui_theme, true);
        c.Note(ui::ProbeKind::Region, "update-notes-toggle", layout.notes_toggle);
    }

    if (!layout.notes.Empty() && !model.notes.empty() &&
        (model.notes_expanded || layout.notes_toggle.Empty()))
    {
        const float pad = tiny ? 6.0F : kNotesBoxPadPx;
        if (!layout.notes_toggle.Empty())
        {
            c.Fill(layout.notes, ui::Color(ui_theme.code_bg, 0.94F),
                   std::min(layout.radius, ui_theme.radius_md));
            c.Border(layout.notes, ui::Color(ui_theme.border, 0.55F), 1.0F,
                     std::min(layout.radius, ui_theme.radius_md));
        }
        const ui::Rect inset = layout.notes_toggle.Empty() ? layout.notes : layout.notes.Inset(pad);
        DrawWrapped(c, inset, model.notes, layout.note_font, ui_theme.text_secondary, 1.0F,
                    ui_theme, "update-notes", tiny);
    }

    DrawCardProgress(c, model, layout, ui_theme);
    DrawCardActions(c, model, layout, strings, focus, mouse, ui_theme);
}

} // namespace runtime

namespace runtime
{
namespace
{

void FillCheckingCard(CardModel& model, const Strings& strings)
{
    model.badge = strings.checking_badge;
    model.heading = strings.checking_title;
    model.message = strings.checking_detail;
    model.indeterminate = true;
    model.actions = {CardAction::Later};
}

void AppendNote(std::string& notes, std::string_view extra)
{
    if (!notes.empty())
    {
        notes += '\n';
    }
    notes.append(extra);
}

void AppendRegisteredContent(std::string& notes, const std::string& summary)
{
    if (!summary.empty())
    {
        AppendNote(notes, "Registered content: " + summary);
    }
}

void FillAvailableCard(CardModel& model, const SessionSnapshot& snapshot, const Strings& strings,
                       bool show_changelog, bool notes_expanded)
{
    model.verified_badge = strings.verified_badge;
    model.notes_expanded = notes_expanded;
    if (snapshot.self_update_available)
    {
        model.badge = strings.available_badge;
        model.heading = strings.available_title;
        const std::string cur = snapshot.check.current_version.empty()
                                    ? std::string("installed")
                                    : core::FormatDisplayVersion(snapshot.check.current_version);
        const std::string next = snapshot.check.latest_version.empty()
                                     ? std::string("new")
                                     : core::FormatDisplayVersion(snapshot.check.latest_version);
        const std::string size_str = FormatUpdateSize(snapshot.check.asset_size);
        model.versions = size_str.empty() ? std::format("{} -> {}", cur, next)
                                          : std::format("{} -> {}  ·  {}", cur, next, size_str);
        model.title = snapshot.check.release_title;
        model.message = strings.available_detail;
        if (show_changelog)
        {
            const ReleaseHighlightSummary summary = ExtractReleaseHighlights(
                snapshot.check.release_notes, kMaxHighlights, kMaxHighlightChars);
            model.highlights = summary.highlights;
            model.notes = summary.full_notes;
            model.has_expandable_notes = !model.notes.empty() && summary.has_more;
        }
        if (snapshot.content_update_available)
        {
            AppendRegisteredContent(model.notes, snapshot.content_summary);
        }
        model.actions = {CardAction::UpdateNow, CardAction::Later, CardAction::SkipVersion};
    }
    else
    {
        model.badge = strings.content_available_badge;
        model.heading = strings.content_available_title;
        model.versions = "Registered content";
        model.title = snapshot.content_summary;
        model.message = strings.content_available_detail;
        model.actions = {CardAction::UpdateNow, CardAction::Later};
    }
}

void FillProgressCard(CardModel& model, const SessionSnapshot& snapshot, std::string_view heading,
                      const Strings& strings)
{
    model.badge = strings.progress_badge;
    model.verified_badge = strings.verified_badge;
    model.heading.assign(heading);
    model.message = snapshot.self_update_available ? snapshot.check.release_title
                                                   : strings.content_progress_title;
    const std::size_t total = snapshot.check.asset_size;
    const std::size_t dl = total > 0U
                               ? static_cast<std::size_t>(
                                     static_cast<double>(total) *
                                     static_cast<double>(std::clamp(snapshot.progress, 0.0F, 1.0F)))
                               : 0U;
    model.progress_text = FormatUpdateProgressText(dl, total, snapshot.progress);
    if (!snapshot.self_update_available && !snapshot.content_summary.empty())
    {
        model.notes = snapshot.content_summary;
    }
    else if (snapshot.content_update_available)
    {
        AppendRegisteredContent(model.notes, snapshot.content_summary);
    }
    model.actions = {CardAction::Later};
}

void FillFailedCard(CardModel& model, const SessionSnapshot& snapshot, const Strings& strings)
{
    model.badge = strings.failed_badge;
    model.heading = strings.failed_title;
    model.message = snapshot.error.empty() ? strings.failed_title : snapshot.error;
    model.notes = strings.failed_fallback;
    model.actions = {CardAction::TryAgain, CardAction::Later};
}

void AppendCountdown(CardModel& model, const Strings& strings, int countdown_seconds)
{
    if (!model.message.empty())
    {
        model.message += ' ';
    }
    model.message += std::format("{}{}s.", strings.auto_continue_prefix, countdown_seconds);
}

} // namespace

CardModel BuildCard(const SessionSnapshot& snapshot, const Strings& strings, bool show_changelog,
                    int countdown_seconds, bool notes_expanded)
{
    CardModel model;
    model.page = PageForPhase(snapshot.phase);
    model.progress = snapshot.progress;
    switch (snapshot.phase)
    {
    case Phase::Checking:
        FillCheckingCard(model, strings);
        break;
    case Phase::UpdateAvailable:
        FillAvailableCard(model, snapshot, strings, show_changelog, notes_expanded);
        break;
    case Phase::Downloading:
        FillProgressCard(model, snapshot, strings.downloading, strings);
        break;
    case Phase::Verifying:
        FillProgressCard(model, snapshot, strings.verifying, strings);
        break;
    case Phase::Extracting:
        FillProgressCard(model, snapshot, strings.extracting, strings);
        break;
    case Phase::Preparing:
        FillProgressCard(model, snapshot, strings.preparing, strings);
        break;
    case Phase::Applying:
        FillProgressCard(model, snapshot, strings.applying, strings);
        break;
    case Phase::Failed:
        FillFailedCard(model, snapshot, strings);
        break;
    case Phase::UpToDate:
    case Phase::Launching:
        break;
    }
    if (countdown_seconds > 0 &&
        (snapshot.phase == Phase::UpdateAvailable || snapshot.phase == Phase::Failed))
    {
        AppendCountdown(model, strings, countdown_seconds);
    }
    return model;
}

} // namespace runtime
