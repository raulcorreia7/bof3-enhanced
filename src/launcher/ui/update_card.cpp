#include "base/math.h"
#include "launcher/ui/card.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace launcher
{
namespace
{

constexpr float kMinFontPx = 10.5F;
constexpr float kCardMaxWidthPx = 640.0F;
constexpr float kCardMinHeightPx = 220.0F;
constexpr float kEdgeMarginPx = 12.0F;
constexpr float kInnerPadMinPx = 14.0F;
constexpr float kButtonMinHeightPx = 44.0F;
constexpr float kButtonMinWidthPx = 112.0F;
constexpr float kGapMinPx = 8.0F;
constexpr float kHalf = 0.5F;
constexpr float kProgressBarMinPx = 8.0F;
constexpr float kProgressFraction = 0.45F;

float FontPx(float base, float f) noexcept
{
    return std::max(base, f);
}

std::string FitLine(const ui::Canvas& c, std::string_view text, float size, float max_w,
                    const theme::UITheme& theme, bool bold)
{
    return ui::FitUIText(c, text, size, max_w, theme, bold);
}

std::vector<std::string> Wrap(const ui::Canvas& c, std::string_view text, float size, float max_w,
                              const theme::UITheme& theme)
{
    std::vector<std::string> lines;
    if (text.empty() || max_w <= 1.0F)
    {
        return lines;
    }
    std::string line;
    std::string word;
    const auto flush = [&]()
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
    };
    for (const char ch : text)
    {
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t')
        {
            flush();
            if (ch == '\n' && !line.empty())
            {
                lines.push_back(std::move(line));
                line.clear();
            }
            continue;
        }
        word.push_back(ch);
    }
    flush();
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
    return lines;
}

float WrappedHeight(const ui::Canvas& c, const std::vector<std::string>& lines, float size,
                    const theme::UITheme& theme)
{
    if (lines.empty())
    {
        return 0.0F;
    }
    return ui::MeasureUIText(c, lines.back(), size, theme).y +
           (size * static_cast<float>(lines.size() - 1U) * 1.32F);
}

struct TextPart
{
    std::vector<std::string> lines;
    float height = 0.0F;
};

struct ButtonPlan
{
    std::vector<ui::Vec2> sizes;
    float height = 0.0F;
};

ButtonPlan PlanButtons(const ui::Canvas& c, const CardModel& model, const Strings& strings,
                       float font, float inner_w, float button_h, float button_gap)
{
    ButtonPlan plan;
    for (const CardAction action : model.actions)
    {
        const std::string_view label = ActionLabel(action, strings);
        const float text_w = ui::MeasureUIText(c, label, font, theme::MakeNeutralTheme(), true).x;
        const float want = std::min(inner_w, std::max(text_w + (font * 2.4F), kButtonMinWidthPx));
        plan.sizes.push_back({want, button_h});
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
    const float row_count = static_cast<float>(rows);
    plan.height = rows == 0 ? 0.0F : (row_count * button_h) + ((row_count - 1.0F) * button_gap);
    return plan;
}

CardLayout ComputeLayout(const ui::Canvas& c, const ui::UIFrame& frame, const CardModel& model,
                         const Strings& strings, const theme::UITheme& theme)
{
    const float f = std::max(c.Px(14.0F), 8.4F);
    CardLayout out;
    out.heading_font = FontPx(f * 1.5F, f + 4.0F);
    out.title_font = FontPx(f * 1.08F, f);
    out.body_font = FontPx(f * 0.95F, f - 0.5F);
    out.note_font = FontPx(f * 0.88F, f - 1.5F);
    out.badge_font = FontPx(f * 0.82F, kMinFontPx);
    out.action_font = FontPx(f * 0.92F, f - 1.0F);
    out.radius = std::max(f * 0.6F, 8.0F);

    const ui::Rect safe = frame.Safe();
    const float margin = std::max(f * 0.8F, kEdgeMarginPx);
    const float avail_w = std::max(1.0F, safe.W() - (margin * 2.0F));
    const float avail_h = std::max(1.0F, safe.H() - (margin * 2.0F));
    const float card_w = std::min(avail_w, std::max(kCardMaxWidthPx, f * 38.0F));
    const float pad = std::max(f * 1.05F, kInnerPadMinPx);
    const float inner_w = std::max(1.0F, card_w - (pad * 2.0F));
    const float gap = std::max(f * 0.55F, kGapMinPx);

    const float badge_h = std::max(out.badge_font * 1.9F, 18.0F);
    const float heading_h = ui::MeasureUIText(c, "Ag", out.heading_font, theme, true).y;
    const bool has_versions = !model.versions.empty();
    const float versions_h =
        has_versions ? ui::MeasureUIText(c, model.versions, out.title_font, theme).y : 0.0F;
    const bool has_title = !model.title.empty();
    const float title_h =
        has_title ? ui::MeasureUIText(c, model.title, out.title_font, theme, true).y : 0.0F;
    const float body_gap = (has_versions || has_title) ? gap * 0.65F : 0.0F;
    const float button_h = std::max(f * 2.5F, kButtonMinHeightPx);
    const float button_gap = gap * 0.8F;
    const ButtonPlan button_plan =
        PlanButtons(c, model, strings, out.action_font, inner_w, button_h, button_gap);
    const float button_area_h = button_plan.height;

    const float max_body_h =
        std::max(1.0F, avail_h - (pad * 2.0F) - badge_h - gap - heading_h - body_gap - versions_h -
                           title_h - gap - button_area_h);
    float body_font = out.body_font;
    auto message_lines = Wrap(c, model.message, body_font, inner_w, theme);
    auto note_lines = Wrap(c, model.notes, out.note_font, inner_w, theme);
    const float bar_h = (model.page == Page::Progress || model.indeterminate)
                            ? std::max(f * 0.75F, kProgressBarMinPx)
                            : 0.0F;
    float body_h =
        WrappedHeight(c, message_lines, body_font, theme) +
        (note_lines.empty() ? 0.0F
                            : (gap * 0.4F) + WrappedHeight(c, note_lines, out.note_font, theme)) +
        (bar_h > 0.0F ? (gap * 0.7F) + bar_h : 0.0F);
    const float min_body = std::max(f * 3.0F, 34.0F);
    body_h = std::clamp(body_h, min_body, std::max(min_body, max_body_h));

    const float desired_h = (pad * 2.0F) + badge_h + gap + heading_h + body_gap + versions_h +
                            title_h + gap + body_h +
                            (button_area_h > 0.0F ? (gap + button_area_h) : 0.0F);
    const float card_h = std::min(avail_h, std::max({desired_h, kCardMinHeightPx, 240.0F}));
    const float card_x = safe.x0 + ((safe.W() - card_w) * kHalf);
    const float card_y = safe.y0 + ((safe.H() - card_h) * kHalf);
    out.card = {card_x, card_y, card_x + card_w, card_y + card_h};
    out.inner = {out.card.x0 + pad, out.card.y0 + pad, out.card.x1 - pad, out.card.y1 - pad};

    float y = out.inner.y0;
    out.badge = {out.inner.x0, y, out.inner.x1, y + badge_h};
    y += badge_h + gap;
    out.heading = {out.inner.x0, y, out.inner.x1, y + heading_h};
    y += heading_h;
    if (has_versions)
    {
        y += body_gap * kHalf;
        out.versions = {out.inner.x0, y, out.inner.x1, y + versions_h};
        y += versions_h;
    }
    if (has_title)
    {
        y += has_versions ? body_gap * kHalf : body_gap;
        out.title = {out.inner.x0, y, out.inner.x1, y + title_h};
        y += title_h;
    }

    const float actions_top = out.inner.y1 - button_area_h;
    const float body_top = std::min(y + gap * 0.35F, std::max(out.inner.y1, actions_top));
    const float body_bottom =
        std::max(body_top, actions_top - (model.actions.empty() ? 0.0F : gap * 0.6F));
    out.body = {out.inner.x0, body_top, out.inner.x1, body_bottom};

    const float bar_reserve = bar_h > 0.0F ? bar_h + (gap * 0.7F) : 0.0F;
    const float text_bottom = std::max(body_top, body_bottom - bar_reserve);
    const float message_h = std::min(WrappedHeight(c, message_lines, body_font, theme),
                                     std::max(0.0F, text_bottom - body_top));
    out.message = {out.body.x0, body_top, out.body.x1, body_top + message_h};
    const float notes_top =
        std::min(text_bottom, body_top + message_h + (message_lines.empty() ? 0.0F : gap * 0.4F));
    out.notes = {out.body.x0, notes_top, out.body.x1, text_bottom};
    if (bar_h > 0.0F)
    {
        out.progress = {out.body.x0, body_bottom - bar_h, out.body.x1, body_bottom};
    }

    float x = out.inner.x0;
    float y_button = out.inner.y1 - button_area_h;
    for (std::size_t i = 0U; i < button_plan.sizes.size(); ++i)
    {
        const ui::Vec2 size = button_plan.sizes[i];
        if (x > out.inner.x0 && x + size.x > out.inner.x1)
        {
            x = out.inner.x0;
            y_button += button_h + button_gap;
        }
        out.actions.push_back({x, y_button, x + size.x, y_button + size.y});
        x += size.x + button_gap;
    }
    return out;
}

void DrawWrapped(const ui::Canvas& c, const ui::Rect& area, std::string_view text, float size,
                 ui::Color4 color, float alpha, const theme::UITheme& theme, std::string_view probe)
{
    if (area.Empty() || text.empty())
    {
        return;
    }
    const std::vector<std::string> lines = Wrap(c, text, size, area.W(), theme);
    const float line_gap = size * 0.32F;
    float y = area.y0;
    std::size_t drawn = 0U;
    float used_w = 0.0F;
    for (std::size_t i = 0U; i < lines.size(); ++i)
    {
        const ui::Vec2 measured = ui::MeasureUIText(c, lines[i], size, theme);
        if (y + measured.y > area.y1 + 0.5F)
        {
            break;
        }
        const bool more = i + 1U < lines.size();
        const std::string line = more && (y + measured.y + line_gap + measured.y > area.y1 + 0.5F)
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

} // namespace

std::string_view ActionLabel(CardAction action, const Strings& strings) noexcept
{
    switch (action)
    {
    case CardAction::UpdateNow:
        return strings.update_now;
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
                      const Strings& strings, const theme::UITheme& ui_theme)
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
              const Strings& strings, int focus, ui::Vec2 mouse, const theme::UITheme& ui_theme)
{
    const CardLayout layout = LayoutCard(c, frame, model, strings, ui_theme);
    c.Fill(frame.Window(), ui::Color(ui::Color4{0.035F, 0.042F, 0.052F, 0.96F}));
    ui::DrawThemedPanel(c, layout.card, ui_theme, 1.0F, layout.radius);
    c.Border(layout.card, ui::Color(ui_theme.border, 1.0F), 1.0F, layout.radius);
    c.Note(ui::ProbeKind::Region, "update-card", layout.card);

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

    DrawWrapped(c, layout.message, model.message, layout.body_font, ui_theme.text_primary, 1.0F,
                ui_theme, "update-message");
    if (!layout.notes.Empty() && !model.notes.empty())
    {
        DrawWrapped(c, layout.notes, model.notes, layout.note_font, ui_theme.text_secondary, 1.0F,
                    ui_theme, "update-notes");
    }

    if (!layout.progress.Empty())
    {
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

    for (std::size_t i = 0U; i < model.actions.size() && i < layout.actions.size(); ++i)
    {
        const ui::Rect& rect = layout.actions[i];
        const bool hovered = rect.Contains(mouse);
        const bool focused = static_cast<int>(i) == focus;
        const bool primary = model.actions[i] != CardAction::Later;
        const std::string label(ActionLabel(model.actions[i], strings));
        ui::DrawActionButton(c,
                             {.rect = rect,
                              .label = label,
                              .probe_name = "update-action-" + std::to_string(i),
                              .font = layout.action_font,
                              .radius = layout.radius * 0.8F,
                              .alpha = 1.0F,
                              .focused = focused,
                              .hovered = hovered,
                              .primary = primary,
                              .disabled = false},
                             ui_theme);
    }
}

} // namespace launcher

namespace launcher
{

CardModel BuildCard(const SessionSnapshot& snapshot, const Strings& strings, bool show_changelog,
                    int countdown_seconds)
{
    CardModel model;
    model.page = PageForPhase(snapshot.phase);
    model.progress = snapshot.progress;
    const bool self_update = snapshot.self_update_available;
    const bool content_update = snapshot.content_update_available;
    switch (snapshot.phase)
    {
    case Phase::Checking:
        model.badge = strings.checking_badge;
        model.heading = strings.checking_title;
        model.message = strings.checking_detail;
        model.indeterminate = true;
        model.actions = {CardAction::Later};
        break;
    case Phase::UpdateAvailable:
        if (self_update)
        {
            model.badge = strings.available_badge;
            model.heading = strings.available_title;
            model.versions = std::format(
                "{}  ->  {}",
                snapshot.check.current_version.empty() ? "installed"
                                                       : snapshot.check.current_version,
                snapshot.check.latest_version.empty() ? "new" : snapshot.check.latest_version);
            model.title = snapshot.check.release_title;
            model.message = strings.available_detail;
            model.notes = show_changelog ? snapshot.check.release_notes : std::string{};
            if (content_update && !snapshot.content_summary.empty())
            {
                if (!model.notes.empty())
                {
                    model.notes += '\n';
                }
                model.notes += "Registered content: " + snapshot.content_summary;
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
        model.actions = {CardAction::UpdateNow, CardAction::Later};
        break;
    case Phase::Downloading:
        model.badge = strings.progress_badge;
        model.heading = strings.downloading;
        model.message = self_update ? snapshot.check.release_title : strings.content_progress_title;
        if (show_changelog && self_update)
        {
            model.notes = snapshot.check.release_notes;
        }
        if (!self_update && !snapshot.content_summary.empty())
        {
            model.notes = snapshot.content_summary;
        }
        else if (content_update && !snapshot.content_summary.empty())
        {
            if (!model.notes.empty())
            {
                model.notes += '\n';
            }
            model.notes += "Registered content: " + snapshot.content_summary;
        }
        model.actions = {CardAction::Later};
        break;
    case Phase::Verifying:
        model.badge = strings.progress_badge;
        model.heading = strings.verifying;
        model.message = self_update ? snapshot.check.release_title : strings.content_progress_title;
        if (!self_update && !snapshot.content_summary.empty())
        {
            model.notes = snapshot.content_summary;
        }
        model.actions = {CardAction::Later};
        break;
    case Phase::Extracting:
        model.badge = strings.progress_badge;
        model.heading = strings.extracting;
        model.message = self_update ? snapshot.check.release_title : strings.content_progress_title;
        if (!self_update && !snapshot.content_summary.empty())
        {
            model.notes = snapshot.content_summary;
        }
        model.actions = {CardAction::Later};
        break;
    case Phase::Preparing:
        model.badge = strings.progress_badge;
        model.heading = strings.preparing;
        model.message = self_update ? snapshot.check.release_title : strings.content_progress_title;
        if (!self_update && !snapshot.content_summary.empty())
        {
            model.notes = snapshot.content_summary;
        }
        model.actions = {CardAction::Later};
        break;
    case Phase::Applying:
        model.badge = strings.progress_badge;
        model.heading = strings.applying;
        model.message = self_update ? snapshot.check.release_title : strings.content_progress_title;
        if (!self_update && !snapshot.content_summary.empty())
        {
            model.notes = snapshot.content_summary;
        }
        model.actions = {CardAction::Later};
        break;
    case Phase::Failed:
        model.badge = strings.failed_badge;
        model.heading = strings.failed_title;
        model.message = snapshot.error.empty() ? strings.failed_title : snapshot.error;
        if (!snapshot.technical_detail.empty())
        {
            model.notes = std::format("Details: {}", snapshot.technical_detail);
        }
        model.actions = {CardAction::TryAgain, CardAction::Later};
        break;
    case Phase::UpToDate:
    case Phase::Launching:
        break;
    }
    if (countdown_seconds > 0 &&
        (snapshot.phase == Phase::UpdateAvailable || snapshot.phase == Phase::Failed))
    {
        if (!model.message.empty())
        {
            model.message += ' ';
        }
        model.message += std::format("{}{}s.", strings.auto_continue_prefix, countdown_seconds);
    }
    return model;
}

} // namespace launcher
