#include "engine/ui/screens/update_prompt.h"

#include "engine/core/build_info.h"
#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/core/text/utf8.h"
#include "engine/platform/api/events.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#ifdef BOF3_HAS_UPDATER
  #include "engine/updater/update.h"
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
namespace
{

constexpr float kDouble = 2.0F;
constexpr float kPromptHalf = 0.5F;
constexpr float kBannerAlpha = 0.97F;
constexpr float kScrimAlpha = 0.42F;
constexpr float kSecondaryBtnAlpha = 0.92F;
constexpr float kTertiaryBtnAlpha = 0.80F;
constexpr float kLineHeightFactor = 1.40F;
constexpr float kCompactLineHeightFactor = 1.28F;
constexpr float kBadgePadYFactor = 1.25F;
constexpr float kBadgeGapPx = 8.0F;
constexpr float kBulletIndentEm = 1.05F;
constexpr float kBulletRadiusFactor = 0.17F;
constexpr float kNotesBoxPadPx = 12.0F;
constexpr float kNotesMaxHeightFrac = 0.24F;
constexpr float kProgressBarHeightPx = 12.0F;
constexpr float kProgressBarMinHeightPx = 8.0F;
constexpr float kHandheldWidthMin = 1100.0F;
constexpr float kHandheldWidthMax = 1360.0F;
constexpr float kHandheldHeightMin = 700.0F;
constexpr float kHandheldHeightMax = 860.0F;
constexpr float kHandheldMaxAspect = 1.65F;
constexpr float kHandheldSafeInsetFrac = 0.05F; // SMPTE ST 2046-1 90% Title Safe.
constexpr float kDesktopSafeInsetFrac = 0.035F; // SMPTE ST 2046-1 93% Action Safe.
#ifdef BOF3_HAS_UPDATER
constexpr std::size_t kMaxHighlights = 3U;
constexpr std::size_t kMaxHighlightChars = 96U;
#else
constexpr std::size_t kMaxFallbackHighlights = 3U;
#endif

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
    // Strictly derived from client/platform frame dimensions (never frame.game / internal_res).
    const ui::Rect base_safe = frame.Safe();
    const float inset_frac = handheld ? kHandheldSafeInsetFrac : kDesktopSafeInsetFrac;
    const float inset_x = base_safe.W() * inset_frac;
    const float inset_y = base_safe.H() * inset_frac;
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
    return {base_safe.x0 + std::min(inset_x, base_safe.W() * 0.1F),
            base_safe.y0 + std::min(inset_y, base_safe.H() * 0.1F),
            base_safe.x1 - std::min(inset_x, base_safe.W() * 0.1F),
            base_safe.y1 - std::min(inset_y, base_safe.H() * 0.1F)};
}

[[nodiscard]] UpdatePromptMetrics
ComputePromptMetrics(const ui::Canvas& c, const ui::UITheme& theme, const ui::Rect& safe) noexcept
{
    const auto& frame = c.Frame();
    const bool handheld = IsHandheldViewport(frame, theme);
    const bool tiny = safe.H() < 520.0F;
    UpdatePromptMetrics m{};
    m.handheld = handheld;

    // Uniform scale from client_res only (frame.scale = min(scale_x, scale_y)); never stretches on
    // 21:9/32:9 and never depends on frame.game.
    const float s = frame.scale;
    if (handheld && !tiny)
    {
        m.badge_font_px = std::clamp(13.0F * s, 14.0F, 18.0F);
        m.title_font_px = std::clamp(24.0F * s, 26.0F, 36.0F);
        m.body_font_px = std::clamp(16.5F * s, 18.0F, 24.0F);
        m.meta_font_px = std::clamp(14.5F * s, 16.0F, 21.0F);
        m.button_font_px = std::clamp(15.0F * s, 16.0F, 21.0F);
        m.button_height_px = std::clamp(46.0F * s, 48.0F, 60.0F);
        m.pad_px = std::clamp(theme.space_lg * s, 22.0F, 32.0F);
        m.gap_px = std::clamp(theme.space_md * s, 12.0F, 20.0F);
        m.card_width_px = std::min(safe.W(), std::clamp(660.0F * s, 600.0F, 880.0F));
    }
    else if (!tiny)
    {
        m.badge_font_px = std::clamp(12.0F * s, 12.0F, 16.0F);
        m.title_font_px = std::clamp(21.0F * s, 22.0F, 32.0F);
        m.body_font_px = std::clamp(15.0F * s, 15.0F, 22.0F);
        m.meta_font_px = std::clamp(13.5F * s, 13.5F, 19.0F);
        m.button_font_px = std::clamp(14.0F * s, 14.0F, 19.0F);
        m.button_height_px = std::clamp(38.0F * s, 40.0F, 52.0F);
        m.pad_px = std::clamp(theme.space_lg * s, 18.0F, 28.0F);
        m.gap_px = std::clamp(theme.space_md * s, 10.0F, 18.0F);
        m.card_width_px = std::min(safe.W(), std::clamp(560.0F * s, 520.0F, 820.0F));
    }
    else
    {
        m.badge_font_px = std::max(10.0F, 11.0F * s);
        m.title_font_px = std::max(15.0F, 18.0F * s);
        m.body_font_px = std::max(11.0F, 13.0F * s);
        m.meta_font_px = std::max(10.5F, 12.0F * s);
        m.button_font_px = std::max(11.0F, 13.0F * s);
        m.button_height_px = std::max(30.0F, 34.0F * s);
        m.pad_px = std::max(12.0F, 16.0F * s);
        m.gap_px = std::max(6.0F, 9.0F * s);
        m.card_width_px = std::min(safe.W(), std::max(360.0F, 560.0F * s));
    }
    m.radius_px =
        theme.layout_style == ui::UILayoutStyle::Classic ? theme.radius_sm : (theme.radius_lg * s);
    return m;
}

[[nodiscard]] std::string FallbackFormatSize(std::size_t bytes)
{
#ifdef BOF3_HAS_UPDATER
    return runtime::FormatUpdateSize(bytes);
#else
    (void)bytes;
    return {};
#endif
}

[[nodiscard]] std::string FormatProgressReadout(const ui::UpdateProgressInfo& progress)
{
#ifdef BOF3_HAS_UPDATER
    return runtime::FormatUpdateProgressText(progress.downloaded_bytes, progress.total_bytes,
                                             progress.fraction);
#else
    if (progress.fraction > 0.0F)
    {
        const int pct =
            static_cast<int>((std::clamp(progress.fraction, 0.0F, 1.0F) * 100.0F) + 0.5F);
        return std::format("{}%", pct);
    }
    return {};
#endif
}

#ifndef BOF3_HAS_UPDATER
void ExtractHighlightsFallback(std::string_view raw, std::vector<std::string>& highlights,
                               std::string& full_notes, bool& has_more)
{
    highlights.clear();
    full_notes.assign(raw);
    has_more = false;
    std::size_t pos = 0U;
    while (pos < raw.size())
    {
        std::size_t end = raw.find('\n', pos);
        if (end == std::string_view::npos)
        {
            end = raw.size();
        }
        std::string_view line = raw.substr(pos, end - pos);
        pos = end < raw.size() ? end + 1U : raw.size();
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t' ||
                                 line.front() == '-' || line.front() == '*'))
        {
            line.remove_prefix(1U);
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r'))
        {
            line.remove_suffix(1U);
        }
        if (line.empty() || line.starts_with('#'))
        {
            continue;
        }
        if (highlights.size() >= kMaxFallbackHighlights)
        {
            has_more = true;
            break;
        }
        highlights.emplace_back(line);
    }
}
#endif

void RefreshPromptHighlights(UpdatePromptState& state)
{
    const std::string_view source =
        !state.info.release_notes.empty()
            ? std::string_view(state.info.release_notes)
            : (!state.info.summary.empty() ? std::string_view(state.info.summary)
                                           : std::string_view(state.info.title));
#ifdef BOF3_HAS_UPDATER
    runtime::ReleaseHighlightSummary extracted =
        runtime::ExtractReleaseHighlights(source, kMaxHighlights, kMaxHighlightChars);
    state.highlights = std::move(extracted.highlights);
    state.full_notes = std::move(extracted.full_notes);
    state.has_expandable_notes = !state.full_notes.empty() && extracted.has_more;
#else
    ExtractHighlightsFallback(source, state.highlights, state.full_notes,
                              state.has_expandable_notes);
#endif
    if (state.highlights.empty())
    {
        state.highlights.emplace_back(state.info.pending_ready
                                          ? "Verified update is staged and ready to install."
                                          : "Includes stability, performance, and quality fixes.");
    }
}

[[nodiscard]] float LineStep(float font_px, bool tiny) noexcept
{
    return font_px * (tiny ? kCompactLineHeightFactor : kLineHeightFactor);
}

[[nodiscard]] float ButtonRadius(const UpdatePromptMetrics& m, const ui::UITheme& theme) noexcept
{
    if (theme.layout_style == ui::UILayoutStyle::Classic)
    {
        return theme.radius_sm;
    }
    return m.button_height_px * kPromptHalf; // Crisp focus-pilled actions.
}

[[nodiscard]] bool IsProgressPhase(const UpdatePromptState& state) noexcept
{
    return state.phase == UpdateBannerPhase::Progress;
}

[[nodiscard]] bool IsFailedPhase(const UpdatePromptState& state) noexcept
{
    return state.phase == UpdateBannerPhase::Failed;
}

[[nodiscard]] std::string BuildVersionHeading(const UpdatePromptState& state)
{
    const std::string cur = state.info.current_version.empty()
                                ? std::string("current")
                                : core::FormatDisplayVersion(state.info.current_version);
    const std::string next = !state.progress.version.empty()
                                 ? state.progress.version
                                 : (state.info.latest_version.empty()
                                        ? std::string("new")
                                        : core::FormatDisplayVersion(state.info.latest_version));
    if (IsProgressPhase(state))
    {
        return state.progress.phase.empty() ? std::string("Updating...")
                                            : std::format("{} {}", state.progress.phase, next);
    }
    if (IsFailedPhase(state))
    {
        return "Update Did Not Finish";
    }
    const std::string size_str = FallbackFormatSize(state.info.asset_size);
    return size_str.empty() ? std::format("{} -> {}", cur, next)
                            : std::format("{} -> {}  ·  {}", cur, next, size_str);
}

[[nodiscard]] std::vector<std::string>
WrapHighlightsForLayout(const ui::Canvas& c, const std::vector<std::string>& bullets, float font_px,
                        float inner_w, const ui::UITheme& theme,
                        std::vector<std::size_t>& bullet_line_counts)
{
    std::vector<std::string> out;
    bullet_line_counts.clear();
    const float text_w = std::max(1.0F, inner_w - (font_px * kBulletIndentEm));
    for (const std::string& bullet : bullets)
    {
        std::vector<std::string> wrapped = ui::WrapTextLines(
            c, bullet, font_px, text_w, theme,
            {.preserve_newlines = false, .collapse_overflow = true, .max_lines = 2U});
        if (wrapped.empty())
        {
            wrapped.push_back(ui::FitUIText(c, bullet, font_px, text_w, theme));
        }
        bullet_line_counts.push_back(wrapped.size());
        for (std::string& line : wrapped)
        {
            out.push_back(std::move(line));
        }
    }
    return out;
}

struct ButtonRowLayout
{
    bool stack_vertical = false;
    std::vector<float> widths;
    float total_h = 0.0F;
};

[[nodiscard]] ButtonRowLayout PlanPromptButtons(const ui::Canvas& c, const UpdatePromptState& state,
                                                const UpdatePromptMetrics& m, float inner_w,
                                                const ui::UITheme& theme)
{
    ButtonRowLayout plan;
    const float btn_gap = std::max(8.0F, m.gap_px * 0.75F);
    const float min_btn_w = m.handheld ? 140.0F : 112.0F;
    float row_sum = 0.0F;
    for (std::size_t i = 0U; i < state.choices.size(); ++i)
    {
        const UpdatePromptChoice choice = state.choices[i];
        const std::string_view label =
            (choice == UpdatePromptChoice::UpdateNow && state.info.pending_ready)
                ? std::string_view("Restart Now")
                : UpdatePromptChoiceLabel(choice);
        const float text_w = ui::MeasureUIText(c, label, m.button_font_px, theme, true).x;
        const float want_w =
            std::max(min_btn_w, text_w + (m.button_font_px * (m.handheld ? 2.6F : 2.2F)));
        plan.widths.push_back(std::min(inner_w, want_w));
        row_sum += plan.widths.back() + (i > 0U ? btn_gap : 0.0F);
    }
    if (state.choices.empty())
    {
        return plan;
    }
    if (row_sum <= inner_w)
    {
        plan.stack_vertical = false;
        plan.total_h = m.button_height_px;
        // Expand single/dual/triple buttons gracefully only up to inner_w without cramping.
        const float spare = inner_w - row_sum;
        if (state.choices.size() == 1U)
        {
            plan.widths[0] = std::min(inner_w, plan.widths[0] + (spare * 0.35F));
        }
        return plan;
    }
    // Graceful wrap into 2 rows if narrow (e.g. 4:3 or tiny 640x360).
    plan.stack_vertical = true;
    const auto count = static_cast<float>(state.choices.size());
    plan.total_h = (count * m.button_height_px) + ((count - 1.0F) * btn_gap);
    return plan;
}

void PopulateButtonRects(UpdatePromptState& state, const UpdatePromptMetrics& m,
                         const ButtonRowLayout& plan, const ui::Rect& card, float start_y,
                         float inner_w)
{
    state.button_rects.clear();
    const float btn_gap = std::max(8.0F, m.gap_px * 0.75F);
    if (!plan.stack_vertical)
    {
        float x = card.x0 + m.pad_px;
        for (std::size_t i = 0U; i < state.choices.size(); ++i)
        {
            const float w = plan.widths[i];
            state.button_rects.push_back({x, start_y, x + w, start_y + m.button_height_px});
            x += w + btn_gap;
        }
        return;
    }
    float y = start_y;
    for (std::size_t i = 0U; i < state.choices.size(); ++i)
    {
        state.button_rects.push_back(
            {card.x0 + m.pad_px, y, card.x0 + m.pad_px + inner_w, y + m.button_height_px});
        y += m.button_height_px + btn_gap;
    }
}

void DrawBadgeRow(const ui::Canvas& c, float x, float y, float inner_w,
                  const UpdatePromptState& state, const UpdatePromptMetrics& m,
                  const ui::UITheme& theme)
{
    std::string_view status_text = "Update Available";
    ui::StatusTone tone = ui::StatusTone::Info;
    if (IsFailedPhase(state))
    {
        status_text = "Update Failed";
        tone = ui::StatusTone::Error;
    }
    else if (IsProgressPhase(state))
    {
        status_text = "Updating";
        tone = ui::StatusTone::Info;
    }
    else if (state.info.pending_ready)
    {
        status_text = "Ready to Restart";
        tone = ui::StatusTone::Success;
    }
    const float status_w = ui::DrawStatusBadge(
        c, {.pos = {x, y}, .text = std::string(status_text), .tone = tone, .font = m.badge_font_px},
        theme);
    constexpr std::string_view kVerifyText = "SHA-256 Verified";
    const float verify_w = ui::MeasureStatusBadge(c, kVerifyText, m.badge_font_px, theme);
    if (!IsFailedPhase(state) && status_w + kBadgeGapPx + verify_w <= inner_w)
    {
        (void)ui::DrawStatusBadge(c,
                                  {.pos = {x + inner_w - verify_w, y},
                                   .text = std::string(kVerifyText),
                                   .tone = ui::StatusTone::Success,
                                   .font = m.badge_font_px},
                                  theme);
    }
}

void DrawHighlightsList(const ui::Canvas& c, float x, float& y, float inner_w,
                        const std::vector<std::string>& lines,
                        const std::vector<std::size_t>& bullet_line_counts,
                        const UpdatePromptMetrics& m, float line_step, const ui::UITheme& theme)
{
    std::size_t line_idx = 0U;
    const float indent = m.body_font_px * kBulletIndentEm;
    const float dot_r = std::max(2.5F, m.body_font_px * kBulletRadiusFactor);
    const float text_w = std::max(1.0F, inner_w - indent);
    for (const std::size_t count : bullet_line_counts)
    {
        for (std::size_t sub = 0U; sub < count && line_idx < lines.size(); ++sub, ++line_idx)
        {
            if (sub == 0U)
            {
                const float cy = y + (m.body_font_px * 0.60F);
                c.CircleFilled({x + (dot_r * 1.4F), cy}, dot_r, ui::Color(theme.accent, 0.92F));
            }
            const std::string fitted =
                ui::FitUIText(c, lines[line_idx], m.body_font_px, text_w, theme);
            ui::DrawUIText(c, {x + indent, y}, m.body_font_px, theme.text_primary, 0.95F, fitted,
                           theme);
            y += line_step;
        }
        y += m.gap_px * 0.25F;
    }
}

void DrawNotesDisclosure(const ui::Canvas& c, UpdatePromptState& state, float x, float& y,
                         float inner_w, const UpdatePromptMetrics& m, bool tiny,
                         const ui::UITheme& theme)
{
    if (!state.has_expandable_notes || IsProgressPhase(state) || IsFailedPhase(state))
    {
        state.notes_toggle_rect = {};
        return;
    }
    const std::string_view label =
        state.notes_expanded ? "v  Hide Full Release Notes" : ">  View Full Release Notes";
    const float toggle_h = std::max(m.meta_font_px * 1.75F, tiny ? 24.0F : 32.0F);
    const float text_w = ui::MeasureUIText(c, label, m.meta_font_px, theme, true).x;
    const float pill_w = std::min(inner_w, text_w + (m.meta_font_px * 1.6F));
    state.notes_toggle_rect = {x, y, x + pill_w, y + toggle_h};
    const bool active = state.notes_toggle_focused || state.notes_toggle_hovered;
    if (active)
    {
        c.Fill(state.notes_toggle_rect, ui::Color(theme.accent_tint, 0.9F), toggle_h * kPromptHalf);
        c.Border(state.notes_toggle_rect, ui::Color(theme.accent, 0.75F), 1.0F,
                 toggle_h * kPromptHalf);
    }
    const float text_h = ui::MeasureUIText(c, label, m.meta_font_px, theme, true).y;
    ui::DrawUIText(
        c, {x + (active ? m.meta_font_px * 0.75F : 0.0F), y + ((toggle_h - text_h) * kPromptHalf)},
        m.meta_font_px, active ? theme.accent : theme.text_secondary, 1.0F,
        ui::FitUIText(c, label, m.meta_font_px, inner_w, theme, true), theme, true);
    c.Note(ui::ProbeKind::Region, "update-prompt-notes-toggle", state.notes_toggle_rect);
    y += toggle_h + (m.gap_px * 0.6F);
}

void DrawExpandedNotesPanel(const ui::Canvas& c, const UpdatePromptState& state, float x, float& y,
                            float inner_w, float notes_h, const UpdatePromptMetrics& m, bool tiny,
                            const ui::UITheme& theme)
{
    if (!state.notes_expanded || state.full_notes.empty() || notes_h <= 1.0F)
    {
        return;
    }
    const ui::Rect box{x, y, x + inner_w, y + notes_h};
    c.Fill(box, ui::Color(theme.code_bg, 0.94F), std::min(m.radius_px, theme.radius_md));
    c.Border(box, ui::Color(theme.border, 0.55F), 1.0F, std::min(m.radius_px, theme.radius_md));
    const float pad = tiny ? 8.0F : kNotesBoxPadPx;
    const float line_step = LineStep(m.meta_font_px, tiny);
    const std::vector<std::string> lines = ui::WrapTextLines(
        c, state.full_notes, m.meta_font_px, std::max(1.0F, inner_w - (pad * kDouble)), theme,
        {.preserve_newlines = true, .collapse_overflow = false});
    float ly = y + pad;
    const float max_y = box.y1 - pad;
    for (std::size_t i = 0U; i < lines.size(); ++i)
    {
        if (ly + m.meta_font_px > max_y + 1.0F)
        {
            break;
        }
        const bool last_fit =
            (ly + line_step + m.meta_font_px > max_y + 1.0F) && (i + 1U < lines.size());
        const std::string line =
            ui::FitUIText(c, last_fit ? (lines[i] + "...") : lines[i], m.meta_font_px,
                          std::max(1.0F, inner_w - (pad * kDouble)), theme);
        ui::DrawUIText(c, {x + pad, ly}, m.meta_font_px, theme.text_secondary, 0.96F, line, theme);
        ly += line_step;
    }
    y += notes_h + m.gap_px;
}

void DrawProgressSection(const ui::Canvas& c, UpdatePromptState& state, float x, float& y,
                         float inner_w, const UpdatePromptMetrics& m, bool tiny,
                         const ui::UITheme& theme)
{
    const float bar_h = std::max(kProgressBarMinHeightPx, kProgressBarHeightPx * c.Frame().scale);
    state.progress_bar_rect = {x, y, x + inner_w, y + bar_h};
    ui::DrawProgressBar(c,
                        {.bar = state.progress_bar_rect,
                         .label = {},
                         .fraction = std::clamp(state.progress.fraction, 0.0F, 1.0F),
                         .font = m.meta_font_px,
                         .radius = bar_h * kPromptHalf,
                         .alpha = 1.0F,
                         .indeterminate = state.progress.indeterminate,
                         .probe_name = "update-prompt-progress"},
                        theme);
    y += bar_h + (m.gap_px * 0.6F);
    const std::string readout = FormatProgressReadout(state.progress);
    const std::string detail =
        readout.empty() ? "Preparing safe update in the background..." : readout;
    ui::DrawUIText(c, {x, y}, m.meta_font_px, theme.text_secondary, 1.0F,
                   ui::FitUIText(c, detail, m.meta_font_px, inner_w, theme), theme);
    y += LineStep(m.meta_font_px, tiny) + (m.gap_px * 0.4F);
}

void DrawFailedSection(const ui::Canvas& c, const UpdatePromptState& state, float x, float& y,
                       float inner_w, const UpdatePromptMetrics& m, float line_step,
                       const ui::UITheme& theme)
{
    const std::string_view err = state.progress.error.empty()
                                     ? std::string_view("The update could not be completed.")
                                     : std::string_view(state.progress.error);
    const std::vector<std::string> lines =
        ui::WrapTextLines(c, err, m.body_font_px, inner_w, theme,
                          {.preserve_newlines = false, .collapse_overflow = true, .max_lines = 3U});
    for (const std::string& line : lines)
    {
        ui::DrawUIText(c, {x, y}, m.body_font_px, theme.text_primary, 0.96F, line, theme);
        y += line_step;
    }
    y += m.gap_px * 0.35F;
    ui::DrawUIText(
        c, {x, y}, m.meta_font_px, theme.text_secondary, 1.0F,
        ui::FitUIText(c, "Your current version was not changed.", m.meta_font_px, inner_w, theme),
        theme);
    y += LineStep(m.meta_font_px, false) * 0.85F;
}

void DrawPromptButtons(const ui::Canvas& c, const UpdatePromptState& state,
                       const UpdatePromptMetrics& m, const ui::UITheme& theme)
{
    const float btn_radius = ButtonRadius(m, theme);
    for (std::size_t i = 0U; i < state.choices.size() && i < state.button_rects.size(); ++i)
    {
        const UpdatePromptChoice choice = state.choices[i];
        const bool primary =
            choice == UpdatePromptChoice::UpdateNow || choice == UpdatePromptChoice::TryAgain;
        const bool tertiary = choice == UpdatePromptChoice::SkipVersion;
        const bool focused = !state.notes_toggle_focused && std::cmp_equal(state.focused, i);
        const bool hovered = std::cmp_equal(state.hovered, i);
        const float alpha = (focused || hovered || primary)
                                ? 1.0F
                                : (tertiary ? kTertiaryBtnAlpha : kSecondaryBtnAlpha);
        const std::string label =
            (choice == UpdatePromptChoice::UpdateNow && state.info.pending_ready)
                ? std::string("Restart Now")
                : std::string(UpdatePromptChoiceLabel(choice));
        ui::DrawActionButton(c,
                             {.rect = state.button_rects[i],
                              .label = label,
                              .probe_name = std::format("update-prompt-btn-{}", i),
                              .font = m.button_font_px,
                              .radius = btn_radius,
                              .alpha = alpha,
                              .focused = focused,
                              .hovered = hovered,
                              .primary = primary,
                              .disabled = false},
                             theme);
    }
}

void MovePromptFocus(UpdatePromptState& state, int delta) noexcept
{
    const int count = static_cast<int>(state.choices.size());
    if (count <= 0)
    {
        return;
    }
    if (state.notes_toggle_focused)
    {
        state.notes_toggle_focused = false;
        state.focused = delta < 0 ? count - 1 : 0;
        return;
    }
    state.focused = (state.focused + delta + count) % count;
}

[[nodiscard]] bool HandlePromptKeyEvent(OverlayState& ov, platform::KeyCode key)
{
    UpdatePromptState& state = *ov.update_prompt;
    switch (key)
    {
    case platform::KeyCode::Left:
        MovePromptFocus(state, -1);
        return true;
    case platform::KeyCode::Right:
    case platform::KeyCode::Tab:
        MovePromptFocus(state, 1);
        return true;
    case platform::KeyCode::Up:
        if (state.has_expandable_notes && !state.notes_toggle_focused && !IsProgressPhase(state) &&
            !IsFailedPhase(state))
        {
            state.notes_toggle_focused = true;
            return true;
        }
        MovePromptFocus(state, -1);
        return true;
    case platform::KeyCode::Down:
        if (state.notes_toggle_focused)
        {
            state.notes_toggle_focused = false;
            return true;
        }
        MovePromptFocus(state, 1);
        return true;
    case platform::KeyCode::Return:
    case platform::KeyCode::KpEnter:
    case platform::KeyCode::Space:
    {
        if (state.notes_toggle_focused)
        {
            state.ToggleNotes();
            return true;
        }
        const auto idx = static_cast<std::size_t>(
            core::math::Clamp(state.focused, 0, static_cast<int>(state.choices.size()) - 1));
        (void)ApplyUpdatePromptChoice(ov, state.choices[idx]);
        return true;
    }
    case platform::KeyCode::Escape:
        (void)ApplyUpdatePromptChoice(ov, IsProgressPhase(state) ? UpdatePromptChoice::Cancel
                                                                 : UpdatePromptChoice::Later);
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool HandlePromptGamepadEvent(OverlayState& ov, platform::GamepadButton button)
{
    UpdatePromptState& state = *ov.update_prompt;
    switch (button)
    {
    case platform::GamepadButton::DpadLeft:
        MovePromptFocus(state, -1);
        return true;
    case platform::GamepadButton::DpadRight:
        MovePromptFocus(state, 1);
        return true;
    case platform::GamepadButton::DpadUp:
        if (state.has_expandable_notes && !state.notes_toggle_focused && !IsProgressPhase(state) &&
            !IsFailedPhase(state))
        {
            state.notes_toggle_focused = true;
            return true;
        }
        MovePromptFocus(state, -1);
        return true;
    case platform::GamepadButton::DpadDown:
        if (state.notes_toggle_focused)
        {
            state.notes_toggle_focused = false;
            return true;
        }
        MovePromptFocus(state, 1);
        return true;
    case platform::GamepadButton::South:
    {
        if (state.notes_toggle_focused)
        {
            state.ToggleNotes();
            return true;
        }
        const auto idx = static_cast<std::size_t>(
            core::math::Clamp(state.focused, 0, static_cast<int>(state.choices.size()) - 1));
        (void)ApplyUpdatePromptChoice(ov, state.choices[idx]);
        return true;
    }
    case platform::GamepadButton::East:
        (void)ApplyUpdatePromptChoice(ov, IsProgressPhase(state) ? UpdatePromptChoice::Cancel
                                                                 : UpdatePromptChoice::Later);
        return true;
    default:
        return false;
    }
}

void DispatchChoiceCallback(OverlayState& ov, UpdatePromptChoice choice)
{
    switch (choice)
    {
    case UpdatePromptChoice::UpdateNow:
    case UpdatePromptChoice::TryAgain:
        if (ov.cfg.updater.apply_now_async)
        {
            ov.cfg.updater.apply_now_async();
        }
        PushToast(ov, "Starting update...", ActiveTheme(ov).accent);
        break;
    case UpdatePromptChoice::ApplyOnNextLaunch:
        if (ov.cfg.updater.stage_next_launch_async)
        {
            ov.cfg.updater.stage_next_launch_async();
        }
        PushToast(ov, "Staging update for next launch...", ActiveTheme(ov).accent);
        break;
    case UpdatePromptChoice::Cancel:
        if (ov.cfg.updater.cancel)
        {
            ov.cfg.updater.cancel();
        }
        PushToast(ov, "Update canceled", ActiveTheme(ov).text_secondary);
        break;
    case UpdatePromptChoice::SkipVersion:
        if (ov.cfg.updater.skip_version)
        {
            ov.cfg.updater.skip_version(ov.update_prompt->info.latest_version);
        }
        else if (ov.cfg.host.settings != nullptr)
        {
            ov.cfg.host.settings->update_skip_version = ov.update_prompt->info.latest_version;
            SaveCurrentSettings(ov);
        }
        PushToast(ov, std::format("Skipped version {}", ov.update_prompt->info.latest_version),
                  ActiveTheme(ov).text_secondary);
        break;
    case UpdatePromptChoice::Later:
        PushToast(ov, "Update postponed", ActiveTheme(ov).text_secondary);
        break;
    case UpdatePromptChoice::None:
        break;
    }
}

} // namespace

std::string_view UpdatePromptChoiceLabel(UpdatePromptChoice choice) noexcept
{
    switch (choice)
    {
    case UpdatePromptChoice::UpdateNow:
        return "Update & Restart";
    case UpdatePromptChoice::ApplyOnNextLaunch:
        return "Install on Restart";
    case UpdatePromptChoice::SkipVersion:
        return "Skip This Version";
    case UpdatePromptChoice::Later:
        return "Remind Later";
    case UpdatePromptChoice::Cancel:
        return "Cancel";
    case UpdatePromptChoice::TryAgain:
        return "Try Again";
    case UpdatePromptChoice::None:
        break;
    }
    return {};
}

void FocusUpdatePrompt(OverlayState& ov) noexcept
{
    if (ov.update_prompt->IsVisible())
    {
        ov.focus_owner = OverlayFocusOwner::UpdateBanner;
    }
}

void ReleaseUpdatePromptFocus(OverlayState& ov) noexcept
{
    if (ov.focus_owner == OverlayFocusOwner::UpdateBanner)
    {
        ov.focus_owner =
            ov.mode == OverlayMode::Hidden ? OverlayFocusOwner::Game : OverlayFocusOwner::Menu;
    }
}

UpdatePromptChoice ApplyUpdatePromptChoice(OverlayState& ov, UpdatePromptChoice choice)
{
    if (choice == UpdatePromptChoice::None)
    {
        return UpdatePromptChoice::None;
    }
    DispatchChoiceCallback(ov, choice);
    if ((choice == UpdatePromptChoice::UpdateNow || choice == UpdatePromptChoice::TryAgain) &&
        ov.cfg.updater.progress)
    {
        ui::UpdateProgressInfo starting;
        starting.phase = "Checking";
        starting.version = core::FormatDisplayVersion(ov.update_prompt->info.latest_version);
        starting.active = true;
        starting.indeterminate = true;
        ov.update_prompt->SetProgress(std::move(starting));
        SyncOverlayInputLayer(ov);
        return choice;
    }
    ov.update_prompt->Dismiss();
    ReleaseUpdatePromptFocus(ov);
    SyncOverlayInputLayer(ov);
    return choice;
}

void PollUpdatePrompt(OverlayState& ov)
{
    if (ov.cfg.updater.progress && (ov.update_prompt->phase == UpdateBannerPhase::Progress ||
                                    ov.update_prompt->phase == UpdateBannerPhase::Failed))
    {
        ui::UpdateProgressInfo snap = ov.cfg.updater.progress();
        if (snap.active || snap.failed || snap.ready_to_restart)
        {
            const bool phase_changed =
                (snap.active && ov.update_prompt->phase != UpdateBannerPhase::Progress) ||
                (snap.failed && ov.update_prompt->phase != UpdateBannerPhase::Failed) ||
                (snap.ready_to_restart && !snap.active);
            if (phase_changed)
            {
                ov.update_prompt->SetProgress(std::move(snap));
            }
            else
            {
                ov.update_prompt->progress = std::move(snap);
            }
        }
    }
    if (!ov.cfg.updater.poll)
    {
        return;
    }
    if (auto polled = ov.cfg.updater.poll())
    {
        if (ov.update_prompt->ShouldPresent(*polled))
        {
            ov.update_prompt->Show(std::move(*polled), &ov.cfg.updater);
            if (ov.mode == OverlayMode::Hidden)
            {
                FocusUpdatePrompt(ov);
            }
            SyncOverlayInputLayer(ov);
        }
    }
}

void DrawUpdatePromptBanner(const ui::Canvas& c, UpdatePromptState& state, const ui::UITheme& theme)
{
    if (!state.IsVisible())
    {
        return;
    }
    const auto& frame = c.Frame();
    const bool handheld = IsHandheldViewport(frame, theme);
    const ui::Rect safe = ComputeClientSafeArea(frame, handheld);
    const bool tiny = safe.H() < 520.0F;
    const UpdatePromptMetrics m = ComputePromptMetrics(c, theme, safe);
    state.metrics = m;
    state.display_w = frame.size.x;
    state.display_h = frame.size.y;
    RefreshPromptHighlights(state);

    const float inner_w = std::max(1.0F, m.card_width_px - (m.pad_px * kDouble));
    const float line_step = LineStep(m.body_font_px, tiny);
    const float badge_h =
        std::max(m.badge_font_px * kBadgePadYFactor + 8.0F, m.handheld ? 28.0F : 24.0F);
    const std::string heading = BuildVersionHeading(state);
    const float heading_h = ui::MeasureUIText(c, heading, m.title_font_px, theme, true).y;

    std::vector<std::size_t> bullet_line_counts;
    const std::vector<std::string> highlight_lines = WrapHighlightsForLayout(
        c, state.highlights, m.body_font_px, inner_w, theme, bullet_line_counts);
    const ButtonRowLayout btn_plan = PlanPromptButtons(c, state, m, inner_w, theme);

    float content_h = (m.pad_px * kDouble) + badge_h + (m.gap_px * 0.9F) + heading_h + m.gap_px;
    float notes_box_h = 0.0F;
    if (IsProgressPhase(state))
    {
        const float bar_h = std::max(kProgressBarMinHeightPx, kProgressBarHeightPx * frame.scale);
        content_h += bar_h + (m.gap_px * 0.6F) + LineStep(m.meta_font_px, tiny) + m.gap_px;
    }
    else if (IsFailedPhase(state))
    {
        const std::string_view err = state.progress.error.empty()
                                         ? std::string_view("The update could not be completed.")
                                         : std::string_view(state.progress.error);
        const auto err_lines = ui::WrapTextLines(
            c, err, m.body_font_px, inner_w, theme,
            {.preserve_newlines = false, .collapse_overflow = true, .max_lines = 3U});
        content_h += (static_cast<float>(std::max<std::size_t>(1U, err_lines.size())) * line_step) +
                     (m.gap_px * 0.35F) + (LineStep(m.meta_font_px, false) * 0.85F) + m.gap_px;
    }
    else
    {
        content_h += (static_cast<float>(highlight_lines.size()) * line_step) +
                     (static_cast<float>(bullet_line_counts.size()) * m.gap_px * 0.25F) +
                     (m.gap_px * 0.45F);
        if (state.has_expandable_notes)
        {
            const float toggle_h = std::max(m.meta_font_px * 1.75F, tiny ? 24.0F : 32.0F);
            content_h += toggle_h + (m.gap_px * 0.6F);
            if (state.notes_expanded && !state.full_notes.empty())
            {
                const float pad = tiny ? 8.0F : kNotesBoxPadPx;
                const auto full_lines = ui::WrapTextLines(
                    c, state.full_notes, m.meta_font_px, std::max(1.0F, inner_w - (pad * kDouble)),
                    theme, {.preserve_newlines = true, .collapse_overflow = false});
                const float want_h =
                    (static_cast<float>(full_lines.size()) * LineStep(m.meta_font_px, tiny)) +
                    (pad * kDouble);
                notes_box_h = std::min(safe.H() * kNotesMaxHeightFrac, want_h);
                content_h += notes_box_h + m.gap_px;
            }
        }
    }
    content_h += btn_plan.total_h;
    const float card_h = std::min(safe.H(), content_h);
    const float card_x = safe.x0 + ((safe.W() - m.card_width_px) * kPromptHalf);
    const float card_y = safe.y0 + ((safe.H() - card_h) * kPromptHalf);
    const ui::Rect card{card_x, card_y, card_x + m.card_width_px, card_y + card_h};
    state.card_rect = card;

    c.Fill(frame.Window(), ui::Color(theme.backdrop, kScrimAlpha));
    if (theme.HasGameStyle())
    {
        ui::DrawGameWindow(c, card, theme, kBannerAlpha);
    }
    else
    {
        ui::DrawThemedPanel(c, card, theme, kBannerAlpha, m.radius_px);
    }
    c.Note(ui::ProbeKind::Region, "update-prompt-banner", card);

    const float x = card.x0 + m.pad_px;
    float y = card.y0 + m.pad_px;
    DrawBadgeRow(c, x, y, inner_w, state, m, theme);
    y += badge_h + (m.gap_px * 0.9F);

    ui::DrawUIText(c, {x, y}, m.title_font_px, theme.text_primary, 1.0F,
                   ui::FitUIText(c, heading, m.title_font_px, inner_w, theme, true), theme, true);
    c.Note(ui::ProbeKind::Label, "update-prompt-heading", {x, y, x + inner_w, y + heading_h});
    y += heading_h + m.gap_px;

    if (IsProgressPhase(state))
    {
        state.notes_toggle_rect = {};
        DrawProgressSection(c, state, x, y, inner_w, m, tiny, theme);
    }
    else if (IsFailedPhase(state))
    {
        state.notes_toggle_rect = {};
        DrawFailedSection(c, state, x, y, inner_w, m, line_step, theme);
    }
    else
    {
        DrawHighlightsList(c, x, y, inner_w, highlight_lines, bullet_line_counts, m, line_step,
                           theme);
        y += m.gap_px * 0.2F;
        DrawNotesDisclosure(c, state, x, y, inner_w, m, tiny, theme);
        DrawExpandedNotesPanel(c, state, x, y, inner_w, notes_box_h, m, tiny, theme);
    }

    const float btn_y = std::max(y, card.y1 - m.pad_px - btn_plan.total_h);
    PopulateButtonRects(state, m, btn_plan, card, btn_y, inner_w);
    DrawPromptButtons(c, state, m, theme);
}

void HandlePromptMouseMotion(UpdatePromptState& state, float x, float y) noexcept
{
    const ui::Vec2 pt{x, y};
    state.hovered = -1;
    state.notes_toggle_hovered =
        !state.notes_toggle_rect.Empty() && state.notes_toggle_rect.Contains(pt);
    if (state.notes_toggle_hovered)
    {
        state.notes_toggle_focused = true;
        return;
    }
    for (std::size_t i = 0U; i < state.button_rects.size(); ++i)
    {
        if (state.button_rects[i].Contains(pt))
        {
            state.hovered = static_cast<int>(i);
            state.focused = static_cast<int>(i);
            state.notes_toggle_focused = false;
            return;
        }
    }
}

[[nodiscard]] int HitTestPromptButton(const UpdatePromptState& state, float x, float y) noexcept
{
    const ui::Vec2 pt{x, y};
    const auto& rects = state.button_rects;
    for (std::size_t i = 0U; i < rects.size() && i < state.choices.size(); ++i)
    {
        if (rects[i].Contains(pt))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

[[nodiscard]] bool HandlePromptMouseDown(OverlayState& ov, float x, float y)
{
    UpdatePromptState& state = *ov.update_prompt;
    if (!state.notes_toggle_rect.Empty() && state.notes_toggle_rect.Contains({x, y}))
    {
        state.ToggleNotes();
        return true;
    }
    const int hit = HitTestPromptButton(state, x, y);
    if (hit < 0)
    {
        return false;
    }
    (void)ApplyUpdatePromptChoice(ov, state.choices[static_cast<std::size_t>(hit)]);
    return true;
}

[[nodiscard]] bool HandlePromptFingerDown(UpdatePromptState& state, std::uint64_t finger_id,
                                          float px, float py) noexcept
{
    if (state.display_w <= 0.0F || state.display_h <= 0.0F || !state.card_rect.Contains({px, py}))
    {
        return false;
    }
    state.active_finger = finger_id;
    state.finger_on_toggle =
        !state.notes_toggle_rect.Empty() && state.notes_toggle_rect.Contains({px, py});
    state.finger_button = state.finger_on_toggle ? -1 : HitTestPromptButton(state, px, py);
    if (state.finger_button >= 0)
    {
        state.focused = state.finger_button;
        state.notes_toggle_focused = false;
    }
    else if (state.finger_on_toggle)
    {
        state.notes_toggle_focused = true;
    }
    return true;
}

[[nodiscard]] bool HandlePromptFingerUp(OverlayState& ov, std::uint64_t finger_id, float px,
                                        float py)
{
    UpdatePromptState& state = *ov.update_prompt;
    if (state.active_finger != finger_id)
    {
        return false;
    }
    const int pressed_btn = state.finger_button;
    const bool pressed_toggle = state.finger_on_toggle;
    state.active_finger.reset();
    state.finger_button = -1;
    state.finger_on_toggle = false;
    if (pressed_toggle && !state.notes_toggle_rect.Empty() &&
        state.notes_toggle_rect.Contains({px, py}))
    {
        state.ToggleNotes();
        return true;
    }
    const int hit = HitTestPromptButton(state, px, py);
    if (pressed_btn >= 0 && hit == pressed_btn)
    {
        (void)ApplyUpdatePromptChoice(ov, state.choices[static_cast<std::size_t>(hit)]);
    }
    return true;
}

[[nodiscard]] bool HandlePromptFingerEvent(OverlayState& ov, const platform::HostEvent& event)
{
    UpdatePromptState& state = *ov.update_prompt;
    const auto& finger = event.touch;
    const auto finger_id = finger.finger_id;
    if (event.type == platform::HostEventType::FingerCanceled)
    {
        if (state.active_finger == finger_id)
        {
            state.active_finger.reset();
            state.finger_button = -1;
            state.finger_on_toggle = false;
        }
        return false;
    }
    const float px = finger.x * state.display_w;
    const float py = finger.y * state.display_h;
    if (event.type == platform::HostEventType::FingerDown)
    {
        return HandlePromptFingerDown(state, finger_id, px, py);
    }
    return event.type == platform::HostEventType::FingerUp &&
           HandlePromptFingerUp(ov, finger_id, px, py);
}

[[nodiscard]] bool HandlePromptMouseEvent(OverlayState& ov, const platform::HostEvent& event)
{
    if (event.type == platform::HostEventType::MouseMotion)
    {
        if (!event.pointer.from_touch)
        {
            HandlePromptMouseMotion(*ov.update_prompt, event.pointer.x, event.pointer.y);
        }
        return false;
    }
    if (event.type == platform::HostEventType::MouseButtonDown && !event.pointer.from_touch &&
        event.pointer.button == platform::kMouseButtonLeft)
    {
        return HandlePromptMouseDown(ov, event.pointer.x, event.pointer.y);
    }
    return false;
}

bool HandleUpdatePromptEvent(OverlayState& ov, const platform::HostEvent& event)
{
    if (ov.mode != OverlayMode::Hidden || !ov.update_prompt->IsVisible() ||
        ov.update_prompt->choices.empty())
    {
        return false;
    }
    if (event.type == platform::HostEventType::FingerDown ||
        event.type == platform::HostEventType::FingerUp ||
        event.type == platform::HostEventType::FingerCanceled)
    {
        return HandlePromptFingerEvent(ov, event);
    }
    if (event.type == platform::HostEventType::MouseMotion ||
        event.type == platform::HostEventType::MouseButtonDown)
    {
        return HandlePromptMouseEvent(ov, event);
    }
    if (ResolveOverlayFocusOwner(ov) != OverlayFocusOwner::UpdateBanner)
    {
        return false;
    }
    if (event.type == platform::HostEventType::KeyDown)
    {
        return HandlePromptKeyEvent(ov, event.key.key);
    }
    return event.type == platform::HostEventType::GamepadButtonDown &&
           HandlePromptGamepadEvent(ov, event.gamepad.button);
}

} // namespace ui::detail
