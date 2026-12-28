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

constexpr float kMinFontPx = 10.5F;
constexpr float kBaseFontPx = 14.0F;
constexpr float kMinBaseFontPx = 8.4F;
constexpr float kHeadingFontScale = 1.5F;
constexpr float kHeadingFontOffsetPx = 4.0F;
constexpr float kTitleFontScale = 1.08F;
constexpr float kBodyFontScale = 0.95F;
constexpr float kBodyFontOffsetPx = 0.5F;
constexpr float kNoteFontScale = 0.88F;
constexpr float kNoteFontOffsetPx = 1.5F;
constexpr float kBadgeFontScale = 0.82F;
constexpr float kActionFontScale = 0.92F;
constexpr float kRadiusScale = 0.6F;
constexpr float kMinRadiusPx = 8.0F;
constexpr float kCardMaxWidthPx = 640.0F;
constexpr float kCardMaxWidthScale = 38.0F;
constexpr float kCardMinHeightPx = 220.0F;
constexpr float kCardMinHeightFloorPx = 240.0F;
constexpr float kEdgeMarginPx = 12.0F;
constexpr float kEdgeMarginScale = 0.8F;
constexpr float kInnerPadMinPx = 14.0F;
constexpr float kInnerPadScale = 1.05F;
constexpr float kButtonMinHeightPx = 44.0F;
constexpr float kButtonMinWidthPx = 112.0F;
constexpr float kButtonHeightScale = 2.5F;
constexpr float kButtonGapScale = 0.8F;
constexpr float kButtonTextPadScale = 2.4F;
constexpr float kGapMinPx = 8.0F;
constexpr float kGapScale = 0.55F;
constexpr float kSectionGapScale = 0.65F;
constexpr float kBadgeHeightScale = 1.9F;
constexpr float kBadgeMinHeightPx = 18.0F;
constexpr float kProgressBarMinPx = 8.0F;
constexpr float kProgressBarHeightScale = 0.75F;
constexpr float kProgressFraction = 0.45F;
constexpr float kNoteGapScale = 0.4F;
constexpr float kProgressGapScale = 0.7F;
constexpr float kBodyTopGapScale = 0.35F;
constexpr float kActionBodyGapScale = 0.6F;
constexpr float kMinBodyHeightScale = 3.0F;
constexpr float kMinBodyHeightPx = 34.0F;
constexpr float kLineHeightFactor = 1.32F;
constexpr float kDrawLineGapScale = 0.32F;
constexpr float kTextFitTolerancePx = 0.5F;
constexpr float kActionRadiusScale = 0.8F;
constexpr float kHalf = 0.5F;
constexpr float kDoubleScale = 2.0F;
constexpr ui::Color4 kScrimColor{0.035F, 0.042F, 0.052F, 0.96F};

float FontPx(float base, float f) noexcept
{
    return std::max(base, f);
}

std::string FitLine(const ui::Canvas& c, std::string_view text, float size, float max_w,
                    const ui::UITheme& theme, bool bold)
{
    return ui::FitUIText(c, text, size, max_w, theme, bold);
}

bool IsSeparator(char ch) noexcept
{
    return ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t';
}

void FlushWord(const ui::Canvas& c, std::string& line, std::string& word,
               std::vector<std::string>& lines, float size, float max_w, const ui::UITheme& theme)
{
    if (word.empty())
    {
        return;
    }
    std::string candidate = line.empty() ? word : (line + ' ' + word);
    if (!line.empty() && ui::MeasureUIText(c, candidate, size, theme).x > max_w)
    {
        lines.push_back(std::move(line));
        line = std::move(word);
    }
    else
    {
        line = std::move(candidate);
    }
    word.clear();
}

void HandleSeparator(char ch, const ui::Canvas& c, std::string& line, std::string& word,
                     std::vector<std::string>& lines, float size, float max_w,
                     const ui::UITheme& theme)
{
    FlushWord(c, line, word, lines, size, max_w, theme);
    if (ch == '\n' && !line.empty())
    {
        lines.push_back(std::move(line));
        line.clear();
    }
}

std::vector<std::string> Wrap(const ui::Canvas& c, std::string_view text, float size, float max_w,
                              const ui::UITheme& theme)
{
    std::vector<std::string> lines;
    if (text.empty() || max_w <= 1.0F)
    {
        return lines;
    }
    std::string line;
    std::string word;
    for (const char ch : text)
    {
        if (!IsSeparator(ch))
        {
            word.push_back(ch);
            continue;
        }
        HandleSeparator(ch, c, line, word, lines, size, max_w, theme);
    }
    FlushWord(c, line, word, lines, size, max_w, theme);
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
    return lines;
}

float WrappedHeight(const ui::Canvas& c, const std::vector<std::string>& lines, float size,
                    const ui::UITheme& theme)
{
    if (lines.empty())
    {
        return 0.0F;
    }
    return ui::MeasureUIText(c, lines.back(), size, theme).y +
           (size * static_cast<float>(lines.size() - 1U) * kLineHeightFactor);
}

struct ButtonPlan
{
    std::vector<ui::Vec2> sizes;
    float height = 0.0F;
};

ButtonPlan PlanButtons(const ui::Canvas& c, const CardModel& model, const Strings& strings,
                       float font, float inner_w, float button_h, float button_gap)
{
    ButtonPlan plan;
    const ui::UITheme& neutral = ui::NeutralTheme();
    for (const CardAction action : model.actions)
    {
        const std::string_view label = ActionLabel(action, strings);
        const float text_w = ui::MeasureUIText(c, label, font, neutral, true).x;
        const float want =
            std::min(inner_w, std::max(text_w + (font * kButtonTextPadScale), kButtonMinWidthPx));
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
    float f = 0.0F;
    float avail_h = 0.0F;
    float card_w = 0.0F;
    float pad = 0.0F;
    float inner_w = 0.0F;
    float gap = 0.0F;
    float button_h = 0.0F;
    float button_gap = 0.0F;
};

CardMetrics ComputeCardMetrics(const ui::Canvas& c, const ui::UIFrame& frame)
{
    CardMetrics m;
    m.safe = frame.Safe();
    m.f = std::max(c.Px(kBaseFontPx), kMinBaseFontPx);
    const float margin = std::max(m.f * kEdgeMarginScale, kEdgeMarginPx);
    const float avail_w = std::max(1.0F, m.safe.W() - (margin * kDoubleScale));
    m.avail_h = std::max(1.0F, m.safe.H() - (margin * kDoubleScale));
    m.card_w = std::min(avail_w, std::max(kCardMaxWidthPx, m.f * kCardMaxWidthScale));
    m.pad = std::max(m.f * kInnerPadScale, kInnerPadMinPx);
    m.inner_w = std::max(1.0F, m.card_w - (m.pad * kDoubleScale));
    m.gap = std::max(m.f * kGapScale, kGapMinPx);
    m.button_h = std::max(m.f * kButtonHeightScale, kButtonMinHeightPx);
    m.button_gap = m.gap * kButtonGapScale;
    return m;
}

void ApplyCardFonts(CardLayout& out, float f)
{
    out.heading_font = FontPx(f * kHeadingFontScale, f + kHeadingFontOffsetPx);
    out.title_font = FontPx(f * kTitleFontScale, f);
    out.body_font = FontPx(f * kBodyFontScale, f - kBodyFontOffsetPx);
    out.note_font = FontPx(f * kNoteFontScale, f - kNoteFontOffsetPx);
    out.badge_font = FontPx(f * kBadgeFontScale, kMinFontPx);
    out.action_font = FontPx(f * kActionFontScale, f - 1.0F);
    out.radius = std::max(f * kRadiusScale, kMinRadiusPx);
}

struct SectionMetrics
{
    bool has_versions = false;
    bool has_title = false;
    float badge_h = 0.0F;
    float heading_h = 0.0F;
    float versions_h = 0.0F;
    float title_h = 0.0F;
    float body_gap = 0.0F;
    float bar_h = 0.0F;
    float button_area_h = 0.0F;
};

SectionMetrics MeasureSections(const ui::Canvas& c, const CardModel& model,
                               const CardLayout& layout, const CardMetrics& metrics,
                               float button_area_h, const ui::UITheme& theme)
{
    SectionMetrics s;
    s.badge_h = std::max(layout.badge_font * kBadgeHeightScale, kBadgeMinHeightPx);
    s.heading_h = ui::MeasureUIText(c, "Ag", layout.heading_font, theme, true).y;
    s.has_versions = !model.versions.empty();
    s.versions_h =
        s.has_versions ? ui::MeasureUIText(c, model.versions, layout.title_font, theme).y : 0.0F;
    s.has_title = !model.title.empty();
    s.title_h =
        s.has_title ? ui::MeasureUIText(c, model.title, layout.title_font, theme, true).y : 0.0F;
    s.body_gap = (s.has_versions || s.has_title) ? metrics.gap * kSectionGapScale : 0.0F;
    s.bar_h = (model.page == Page::Progress || model.indeterminate)
                  ? std::max(metrics.f * kProgressBarHeightScale, kProgressBarMinPx)
                  : 0.0F;
    s.button_area_h = button_area_h;
    return s;
}

struct BodyPlan
{
    std::vector<std::string> message_lines;
    std::vector<std::string> note_lines;
    float message_h = 0.0F;
    float height = 0.0F;
};

BodyPlan PlanBody(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                  const CardMetrics& metrics, const SectionMetrics& sections,
                  const ui::UITheme& theme)
{
    BodyPlan plan;
    plan.message_lines = Wrap(c, model.message, layout.body_font, metrics.inner_w, theme);
    plan.note_lines = Wrap(c, model.notes, layout.note_font, metrics.inner_w, theme);
    plan.message_h = WrappedHeight(c, plan.message_lines, layout.body_font, theme);
    const float max_body_h = std::max(
        1.0F, metrics.avail_h - (metrics.pad * kDoubleScale) - sections.badge_h - metrics.gap -
                  sections.heading_h - sections.body_gap - sections.versions_h - sections.title_h -
                  metrics.gap - sections.button_area_h);
    const float note_height = plan.note_lines.empty()
                                  ? 0.0F
                                  : (metrics.gap * kNoteGapScale) +
                                        WrappedHeight(c, plan.note_lines, layout.note_font, theme);
    const float bar_height =
        sections.bar_h > 0.0F ? (metrics.gap * kProgressGapScale) + sections.bar_h : 0.0F;
    const float min_body = std::max(metrics.f * kMinBodyHeightScale, kMinBodyHeightPx);
    plan.height = std::clamp(plan.message_h + note_height + bar_height, min_body,
                             std::max(min_body, max_body_h));
    return plan;
}

float PlaceHeaderSections(CardLayout& out, const SectionMetrics& sections,
                          const CardMetrics& metrics)
{
    float y = out.inner.y0;
    out.badge = {out.inner.x0, y, out.inner.x1, y + sections.badge_h};
    y += sections.badge_h + metrics.gap;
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
    const float body_top = std::min(header_bottom + (metrics.gap * kBodyTopGapScale),
                                    std::max(out.inner.y1, actions_top));
    const float body_bottom = std::max(
        body_top, actions_top - (model.actions.empty() ? 0.0F : metrics.gap * kActionBodyGapScale));
    out.body = {out.inner.x0, body_top, out.inner.x1, body_bottom};

    const float bar_reserve =
        sections.bar_h > 0.0F ? sections.bar_h + (metrics.gap * kProgressGapScale) : 0.0F;
    const float text_bottom = std::max(body_top, body_bottom - bar_reserve);
    const float message_h = std::min(body_plan.message_h, std::max(0.0F, text_bottom - body_top));
    out.message = {out.body.x0, body_top, out.body.x1, body_top + message_h};
    const float notes_top = std::min(
        text_bottom, body_top + message_h +
                         (body_plan.message_lines.empty() ? 0.0F : metrics.gap * kNoteGapScale));
    out.notes = {out.body.x0, notes_top, out.body.x1, text_bottom};
    if (sections.bar_h > 0.0F)
    {
        out.progress = {out.body.x0, body_bottom - sections.bar_h, out.body.x1, body_bottom};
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
    const CardMetrics metrics = ComputeCardMetrics(c, frame);
    ApplyCardFonts(out, metrics.f);
    const ButtonPlan button_plan = PlanButtons(c, model, strings, out.action_font, metrics.inner_w,
                                               metrics.button_h, metrics.button_gap);
    const SectionMetrics sections =
        MeasureSections(c, model, out, metrics, button_plan.height, theme);
    const BodyPlan body_plan = PlanBody(c, model, out, metrics, sections, theme);

    const float desired_h =
        (metrics.pad * kDoubleScale) + sections.badge_h + metrics.gap + sections.heading_h +
        sections.body_gap + sections.versions_h + sections.title_h + metrics.gap +
        body_plan.height +
        (sections.button_area_h > 0.0F ? (metrics.gap + sections.button_area_h) : 0.0F);
    const float card_h =
        std::min(metrics.avail_h, std::max({desired_h, kCardMinHeightPx, kCardMinHeightFloorPx}));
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
                 ui::Color4 color, float alpha, const ui::UITheme& theme, std::string_view probe)
{
    if (area.Empty() || text.empty())
    {
        return;
    }
    const std::vector<std::string> lines = Wrap(c, text, size, area.W(), theme);
    const float line_gap = size * kDrawLineGapScale;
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
            more && (y + measured.y + line_gap + measured.y > area.y1 + kTextFitTolerancePx)
                ? ui::FitUIText(c, lines[i] + "...", size, area.W(), theme)
                : lines[i];
        ui::DrawUIText(c, {area.x0, y}, size, color, alpha, line, theme);
        used_w = std::max(used_w, ui::MeasureUIText(c, line, size, theme).x);
        y += measured.y + line_gap;
        ++drawn;
    }
    if (drawn > 0U)
    {
        c.Note(ui::ProbeKind::Label, probe,
               {area.x0, area.y0, std::min(area.x1, area.x0 + used_w), std::min(area.y1, y)});
    }
}

void DrawCardChrome(const ui::Canvas& c, const ui::UIFrame& frame, const CardLayout& layout,
                    const ui::UITheme& ui_theme)
{
    c.Fill(frame.Window(), ui::Color(kScrimColor));
    ui::DrawThemedPanel(c, layout.card, ui_theme, 1.0F, layout.radius);
    c.Border(layout.card, ui::Color(ui_theme.border, 1.0F), 1.0F, layout.radius);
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

    const std::string heading =
        FitLine(c, model.heading, layout.heading_font, layout.inner.W(), ui_theme, true);
    ui::DrawUIText(c, {layout.heading.x0, layout.heading.y0}, layout.heading_font, ui_theme.accent,
                   1.0F, heading, ui_theme, true);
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
                       ui_theme.text_secondary, 1.0F, versions, ui_theme);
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
}

void DrawCardActions(const ui::Canvas& c, const CardModel& model, const CardLayout& layout,
                     const Strings& strings, int focus, ui::Vec2 mouse, const ui::UITheme& ui_theme)
{
    for (std::size_t i = 0U; i < model.actions.size() && i < layout.actions.size(); ++i)
    {
        const ui::Rect& rect = layout.actions[i];
        const bool hovered = rect.Contains(mouse);
        const bool focused = std::cmp_equal(i, focus);
        const bool primary =
            model.actions[i] == CardAction::UpdateNow || model.actions[i] == CardAction::TryAgain;
        const std::string label(ActionLabel(model.actions[i], strings));
        ui::DrawActionButton(c,
                             {.rect = rect,
                              .label = label,
                              .probe_name = "update-action-" + std::to_string(i),
                              .font = layout.action_font,
                              .radius = layout.radius * kActionRadiusScale,
                              .alpha = 1.0F,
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
    DrawCardChrome(c, frame, layout, ui_theme);
    DrawCardHeader(c, model, layout, ui_theme);
    DrawCardTitles(c, model, layout, ui_theme);

    DrawWrapped(c, layout.message, model.message, layout.body_font, ui_theme.text_primary, 1.0F,
                ui_theme, "update-message");
    if (!layout.notes.Empty() && !model.notes.empty())
    {
        DrawWrapped(c, layout.notes, model.notes, layout.note_font, ui_theme.text_secondary, 1.0F,
                    ui_theme, "update-notes");
    }

    DrawCardProgress(c, model, layout, ui_theme);
    DrawCardActions(c, model, layout, strings, focus, mouse, ui_theme);
}

} // namespace launcher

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
                       bool show_changelog)
{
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
                                          : std::format("{} -> {} ({})", cur, next, size_str);
        model.title = snapshot.check.release_title;
        model.message = strings.available_detail;
        model.notes =
            show_changelog ? FormatPlayerChangelog(snapshot.check.release_notes) : std::string{};
        if (snapshot.content_update_available)
        {
            AppendRegisteredContent(model.notes, snapshot.content_summary);
        }
    }
    else
    {
        model.badge = strings.content_available_badge;
        model.heading = strings.content_available_title;
        model.versions = "Registered content";
        model.title = snapshot.content_summary;
        model.message = strings.content_available_detail;
    }
    if (snapshot.self_update_available)
    {
        model.actions = {CardAction::UpdateNow, CardAction::ApplyOnNextLaunch,
                         CardAction::SkipVersion, CardAction::Later};
    }
    else
    {
        model.actions = {CardAction::UpdateNow, CardAction::Later};
    }
}

void FillDownloadingCard(CardModel& model, const SessionSnapshot& snapshot, const Strings& strings,
                         bool show_changelog)
{
    model.badge = strings.progress_badge;
    model.heading = strings.downloading;
    model.message = snapshot.self_update_available ? snapshot.check.release_title
                                                   : strings.content_progress_title;
    if (show_changelog && snapshot.self_update_available)
    {
        model.notes = FormatPlayerChangelog(snapshot.check.release_notes);
    }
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

void FillProgressCard(CardModel& model, const SessionSnapshot& snapshot, std::string_view heading,
                      const Strings& strings)
{
    model.badge = strings.progress_badge;
    model.heading.assign(heading);
    model.message = snapshot.self_update_available ? snapshot.check.release_title
                                                   : strings.content_progress_title;
    if (!snapshot.self_update_available && !snapshot.content_summary.empty())
    {
        model.notes = snapshot.content_summary;
    }
    model.actions = {CardAction::Later};
}

void FillFailedCard(CardModel& model, const SessionSnapshot& snapshot, const Strings& strings)
{
    model.badge = strings.failed_badge;
    model.heading = strings.failed_title;
    model.message = snapshot.error.empty() ? strings.failed_title : snapshot.error;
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
                    int countdown_seconds)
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
        FillAvailableCard(model, snapshot, strings, show_changelog);
        break;
    case Phase::Downloading:
        FillDownloadingCard(model, snapshot, strings, show_changelog);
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

} // namespace launcher
