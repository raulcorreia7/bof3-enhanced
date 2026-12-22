#include "base/geometry.h"
#include "base/math.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "engine/settings/video_settings.h"
#include "platform/input/touch_pad.h"
#include "runtime/dev_room.h"
#include "runtime/gameplay.h"
#include "ui/screens/views.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
using ui::Rect;

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kToastFadeSec = 0.35F;
constexpr float kMetricGapEm = 1.25F;
constexpr float kMetricLineEm = 1.32F;
constexpr float kLineBoxEm = 1.35F;
constexpr float kToastBgAlpha = 0.92F;
constexpr float kSmallRadiusEm = 0.4F;
constexpr float kToastAccentBarPx = 3.0F;
constexpr float kRewindBgAlpha = 0.96F;
constexpr float kCardRadiusEm = 0.6F;
constexpr float kRewindTrackYEm = 1.8F;
constexpr float kRewindTrackHEm = 0.7F;
constexpr float kRewindThumbScale = 0.9F;
constexpr float kRewindBtnPadXTotalEm = 1.6F;
constexpr float kRewindBtnPadXEm = 0.8F;
constexpr float kRewindBtnGapEm = 0.6F;
constexpr float kHintFontEm = 0.85F;
constexpr float kHudMarginPx = 12.0F;
constexpr float kPlacerGapPx = 6.0F;
constexpr float kBaseFontPx = 15.0F;
constexpr float kBasePadEm = 0.7F;
constexpr float kBannerBgAlpha = 0.94F;
constexpr float kRewindWidthFrac = 0.62F;
constexpr float kRewindMinWidthPx = 420.0F;
constexpr float kRewindMaxWidthPx = 860.0F;
constexpr float kRewindHeightEm = 5.5F;
constexpr float kMetricsFontPx = 12.5F;
constexpr float kHudMinFontPx = 11.0F;
constexpr float kHudPadEm = 0.55F;
constexpr float kOpacityScale = 100.0F;
constexpr float kGameAvoidTopFrac = 0.62F;
constexpr float kDetailedMaxWidthFrac = 0.6F;
constexpr float kInputBgAlpha = 0.9F;
constexpr float kGameBoxInsetPx = 5.0F;
constexpr ui::Color4 kWarn{0.96F, 0.66F, 0.26F, 1.0F};
constexpr ui::Color4 kHudLabel{0.84F, 0.87F, 0.92F, 1.0F};
constexpr ui::Color4 kHudBg{0.04F, 0.045F, 0.055F, 1.0F};

constexpr std::array<ui::Anchor, 4> kHudCorners = {
    ui::Anchor::TopLeft,
    ui::Anchor::TopRight,
    ui::Anchor::BottomLeft,
    ui::Anchor::BottomRight,
};

const theme::UITheme& ResolveTheme(const HudScene& s) noexcept
{
    static const theme::UITheme s_neutral = theme::MakeNeutralTheme();
    return s.ui_theme != nullptr ? *s.ui_theme : s_neutral;
}

void DrawHudChrome(const ui::Canvas& c, const Rect& r, const theme::UITheme& ui_theme,
                   ui::Color4 fallback_bg, float alpha, float min_skin_alpha, float radius)
{
    if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, std::max(alpha, min_skin_alpha), radius);
    }
    else
    {
        c.Fill(r, ui::Color(fallback_bg, alpha), radius);
    }
}

struct MetricRow
{
    std::string_view label;
    std::string value;
    bool warn = false;
    float label_width = 0.0F;
    float value_width = 0.0F;
};

struct Hud
{
    float fh;
    float pad;
    float alpha;
    const theme::UITheme* theme;
};

std::string SpeedText(unsigned speed)
{
    return speed == kUncappedFastForwardSpeed ? "Max" : std::format("{}x", speed);
}

float BoxInset(const ui::Canvas& c, const theme::UITheme& ui_theme)
{
    return ui_theme.HasGameStyle() ? static_cast<float>(ui::GamePixelScale(c)) * kGameBoxInsetPx
                                   : 0.0F;
}

void DrawHudBox(const ui::Canvas& c, const Rect& r, const theme::UITheme& ui_theme, float alpha,
                float radius)
{
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, r, ui_theme, alpha, false, true);
    }
    else if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, alpha, radius);
    }
    else
    {
        c.Fill(r, ui::Color(kHudBg, alpha), radius);
    }
}

void DrawMetricsBackground(const ui::Canvas& c, const Hud& h, const Rect& r)
{
    DrawHudBox(c, r, *h.theme, h.alpha, h.fh * kSmallRadiusEm);
    c.Note(ui::ProbeKind::Region, "hud", r);
}

void AppendAudioAndStatusRows(std::vector<MetricRow>& rows, const HudScene& s)
{
    const RuntimeMetrics& m = *s.metrics;
    const auto& audio = m.audio;
    if (audio.total_latency_ms > 0.0F)
    {
        rows.push_back({"Audio delay", std::format("{:.0f} ms", audio.total_latency_ms)});
    }
    if (const auto glitches = audio.underruns + audio.overflows; glitches > 0U)
    {
        rows.push_back({"Audio glitches", std::to_string(glitches), true});
    }
    if (m.rewind_budget_mb > 0.0F)
    {
        rows.push_back({"Rewind",
                        std::format("{:.1f}/{:.0f} MB ({:.0f}s)", m.rewind_used_mb,
                                    m.rewind_budget_mb, m.rewind_seconds),
                        m.warn_rewind});
    }
    if (s.fast_forward)
    {
        rows.push_back({"Speed", SpeedText(s.ff_speed)});
    }
}

std::vector<MetricRow> BuildMetricRows(const HudScene& s)
{
    const RuntimeMetrics& m = *s.metrics;
    const MetricsSummary& summary = m.summary;
    std::vector<MetricRow> rows;
    rows.push_back({"Frame rate", std::format("{:.1f} fps", summary.display_fps)});
    rows.push_back({"Frame time", std::format("{:.1f} ms", summary.avg_ms), m.warn_frames});
    if (summary.one_pct_low_fps > 0.0F)
    {
        rows.push_back({"1% low", std::format("{:.1f} fps", summary.one_pct_low_fps)});
    }
    if (m.cpu_valid)
    {
        rows.push_back({"CPU", std::format("{:.0f}%", m.process_cpu_pct)});
    }
    if (m.gpu_busy)
    {
        rows.push_back({m.gpu_busy->whole_device ? "GPU (system)" : "GPU",
                        std::format("{:.0f}%", m.gpu_busy->percent)});
    }
    if (summary.sim_avg_ms > 0.0F)
    {
        rows.push_back({"Game logic", std::format("{:.1f} ms", summary.sim_avg_ms)});
    }
    if (summary.gpu_avg_ms > 0.0F)
    {
        rows.push_back({"GPU submit", std::format("{:.1f} ms", summary.gpu_avg_ms)});
    }
    if (m.ram_used_mb > 0.0F)
    {
        rows.push_back({"Memory", std::format("{:.0f} MB", m.ram_used_mb)});
    }
    if (m.vram_used_mb > 0.0F)
    {
        rows.push_back({"Video memory", std::format("~{:.0f} MB", m.vram_used_mb)});
    }
    AppendAudioAndStatusRows(rows, s);
    return rows;
}

float MeasureHudValueWidth(const ui::Canvas& c, std::string_view value, float fh, bool bold)
{
    const float digit_w = c.Measure("0", fh, bold).x;
    float width = 0.0F;
    for (std::size_t i = 0U; i < value.size(); ++i)
    {
        const char ch = value[i];
        if (ch >= '0' && ch <= '9')
        {
            width += digit_w;
        }
        else
        {
            width += c.Measure(value.substr(i, 1U), fh, bold).x;
        }
    }
    return width;
}

void DrawHudText(const ui::Canvas& c, ui::Vec2 pos, float fh, ui::Color4 color,
                 std::string_view text, bool bold)
{
    c.Text(pos, fh, ui::Color(color), text, bold, true);
}

void DrawHudTabularValue(const ui::Canvas& c, ui::Vec2 pos, float fh, ui::Color4 color,
                         std::string_view value, bool bold)
{
    const float digit_w = c.Measure("0", fh, bold).x;
    const ui::Color32 col = ui::Color(color);
    float x = pos.x;
    for (std::size_t i = 0U; i < value.size(); ++i)
    {
        const std::string_view ch = value.substr(i, 1U);
        const float w = c.Measure(ch, fh, bold).x;
        if (value[i] >= '0' && value[i] <= '9')
        {
            const float offset = std::max(0.0F, (digit_w - w) * kHalf);
            c.Text({x + offset, pos.y}, fh, col, ch, bold, true);
            x += digit_w;
        }
        else
        {
            c.Text({x, pos.y}, fh, col, ch, bold, true);
            x += w;
        }
    }
}

bool DrawDetailedHud(const ui::Canvas& c, const HudScene& s, const Hud& h, ui::Placer& placer,
                     ui::Anchor anchor, float margin, std::span<const Rect> avoid)
{
    auto rows = BuildMetricRows(s);
    const float line = h.fh * kMetricLineEm;
    float label_width = 0.0F;
    float value_width = 0.0F;
    for (MetricRow& row : rows)
    {
        row.label_width = c.Measure(row.label, h.fh, false).x;
        row.value_width = MeasureHudValueWidth(c, row.value, h.fh, false);
        label_width = std::max(label_width, row.label_width);
        value_width = std::max(value_width, row.value_width);
    }
    const float width = label_width + (h.fh * kMetricGapEm) + value_width + (h.pad * kDouble);
    const float height = (static_cast<float>(rows.size()) * line) + (h.pad * kDouble);
    if (width > c.Frame().Safe().W() * kDetailedMaxWidthFrac)
    {
        return false;
    }
    const Rect r = placer.Place(anchor, {width, height}, margin, avoid);
    if (r.Empty())
    {
        return false;
    }
    DrawMetricsBackground(c, h, r);
    const float left = r.x0 + h.pad;
    const float right = r.x1 - h.pad;
    const float text_off_y = (line - h.fh) * kHalf;
    float y = r.y0 + h.pad;
    for (const MetricRow& row : rows)
    {
        const float value_x = right - row.value_width;
        DrawHudText(c, {left, y + text_off_y}, h.fh, kHudLabel, row.label, false);
        DrawHudTabularValue(c, {value_x, y + text_off_y}, h.fh,
                            row.warn ? kWarn : theme::kTextPrimary, row.value, false);
        c.Note(ui::ProbeKind::Label, row.label, {left, y, left + row.label_width, y + line});
        c.Note(ui::ProbeKind::Value, row.label, {value_x, y, right, y + line});
        y += line;
    }
    return true;
}

void DrawSimpleHud(const ui::Canvas& c, const HudScene& s, const Hud& h, ui::Placer& placer,
                   ui::Anchor anchor, float margin, std::span<const Rect> avoid)
{
    const RuntimeMetrics& m = *s.metrics;
    std::string fps = std::format("{:.0f} fps  {:.1f} ms", m.summary.display_fps, m.summary.avg_ms);
    if (s.fast_forward)
    {
        fps += "  " + SpeedText(s.ff_speed);
    }
    constexpr std::string_view kAudioWarning = "! Audio";
    const float fps_width = MeasureHudValueWidth(c, fps, h.fh, true);
    const float alert_gap = h.fh * kMetricGapEm;
    const float alert_width =
        m.warn_audio ? alert_gap + c.Measure(kAudioWarning, h.fh, true).x : 0.0F;
    const float box_h = (h.fh * kLineBoxEm) + (h.pad * kDouble);
    const Rect r =
        placer.Place(anchor, {fps_width + alert_width + (h.pad * kDouble), box_h}, margin, avoid);
    if (r.Empty())
    {
        return;
    }
    DrawMetricsBackground(c, h, r);
    const float x = r.x0 + h.pad;
    const float y = r.y0 + ((box_h - h.fh) * kHalf);
    DrawHudTabularValue(c, {x, y}, h.fh, theme::kTextPrimary, fps, true);
    c.Note(ui::ProbeKind::Value, fps, {x, y, x + fps_width, y + h.fh});
    if (m.warn_audio)
    {
        const float alert_x = x + fps_width + alert_gap;
        DrawHudText(c, {alert_x, y}, h.fh, kWarn, kAudioWarning, true);
        c.Note(ui::ProbeKind::Label, kAudioWarning, {alert_x, y, r.x1 - h.pad, y + h.fh});
    }
}

float Fade(const OsdToast& t) noexcept
{
    const float out = core::Clamp(t.remaining_sec / kToastFadeSec, 0.0F, 1.0F);
    const float in =
        core::Clamp((t.total_sec - t.remaining_sec) / (kToastFadeSec * kHalf), 0.0F, 1.0F);
    return std::min(in, out);
}

void DrawToastSection(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                      float pad, float margin)
{
    struct Line
    {
        std::string text;
        ui::Color4 accent;
        float alpha;
    };

    std::vector<Line> lines;
    float w = 0.0F;
    float total_h = 0.0F;
    const float row_h = (f * kLineBoxEm) + (pad * kDouble);
    for (const OsdToast& t : s.toasts)
    {
        if (const float a = Fade(t); a > 0.0F)
        {
            std::string fit = c.Fit(t.text, f, (c.Frame().Safe().W() * kHalf) - (pad * kDouble));
            w = std::max(w, c.Measure(fit, f).x + (pad * kDouble));
            total_h += row_h + (pad * kHalf);
            lines.push_back({std::move(fit), t.accent, a});
        }
    }
    if (lines.empty())
    {
        return;
    }
    const Rect r =
        placer.Place(ui::Anchor::BottomLeft, {w, std::max(0.0F, total_h - (pad * kHalf))}, margin);
    if (r.Empty())
    {
        return;
    }
    const theme::UITheme& ui_theme = ResolveTheme(s);
    c.Note(ui::ProbeKind::Region, "toasts", r);
    float y = r.y1;
    for (const Line& line : std::views::reverse(lines))
    {
        const Rect box{r.x0, y - row_h, r.x0 + c.Measure(line.text, f).x + (pad * kDouble), y};
        DrawHudChrome(c, box, ui_theme, ui_theme.rail, line.alpha * kToastBgAlpha, 0.0F,
                      f * kSmallRadiusEm);
        c.Fill({box.x0, box.y0, box.x0 + c.Px(kToastAccentBarPx), box.y1},
               ui::Color(line.accent, line.alpha), f * kSmallRadiusEm);
        c.Text({box.x0 + pad, box.y0 + pad}, f, ui::Color(ui_theme.text_primary, line.alpha),
               line.text);
        c.Note(ui::ProbeKind::Label, "toast",
               {box.x0 + pad, box.y0 + pad, box.x1 - pad, box.y1 - pad});
        y = box.y0 - (pad * kHalf);
    }
}

std::size_t StepRewindCursorByWheel(std::size_t cursor, std::size_t max_idx, float wheel) noexcept
{
    if (wheel < 0.0F)
    {
        return cursor > 0U ? cursor - 1U : 0U;
    }
    return std::min(cursor + 1U, max_idx);
}

void HandleRewindTrackInput(RewindBarViewData& d, const Rect& track, float f,
                            const ui::InputState& in, std::size_t clamped_cursor,
                            std::size_t max_idx) noexcept
{
    if (!d.accept_input || max_idx == 0U)
    {
        return;
    }
    const Rect hit{track.x0, track.y0 - f, track.x1, track.y1 + f};
    std::size_t next = clamped_cursor;
    if ((in.mouse_left_clicked || in.mouse_left_down) && hit.Contains(in.mouse_pos) &&
        track.W() > 0.0F)
    {
        const float u = core::Clamp((in.mouse_pos.x - track.x0) / track.W(), 0.0F, 1.0F);
        next = static_cast<std::size_t>(std::lround(u * static_cast<float>(max_idx)));
    }
    else if (in.mouse_wheel != 0.0F)
    {
        next = StepRewindCursorByWheel(clamped_cursor, max_idx, in.mouse_wheel);
    }
    if (next != clamped_cursor)
    {
        d.cursor = next;
        d.changed = true;
    }
}

void DrawRewindTrack(const ui::Canvas& c, RewindBarViewData& d, const Rect& track, float f,
                     const ui::InputState& in, const theme::UITheme& ui_theme)
{
    const std::size_t max_idx = d.frame_count > 0U ? d.frame_count - 1U : 0U;
    const std::size_t clamped_cursor = std::min(d.cursor, max_idx);
    const float t =
        max_idx > 0U ? static_cast<float>(clamped_cursor) / static_cast<float>(max_idx) : 1.0F;
    const float tx = track.x0 + (track.W() * t);
    c.Fill(track, ui::Color(ui_theme.border), track.H() * kHalf);
    c.Fill({track.x0, track.y0, tx, track.y1}, ui::Color(ui_theme.accent), track.H() * kHalf);
    c.CircleFilled({tx, (track.y0 + track.y1) * kHalf}, track.H() * kRewindThumbScale,
                   ui::Color(ui_theme.text_primary));
    HandleRewindTrackInput(d, track, f, in, clamped_cursor, max_idx);
}

float DrawRewindButtons(const ui::Canvas& c, RewindBarViewData& d, float x0, float y0, float f,
                        const ui::InputState& in, const theme::UITheme& ui_theme)
{
    static constexpr std::array<const char*, 2> kLabels = {"Resume here", "Cancel"};
    float bx = x0;
    for (std::size_t i = 0U; i < kLabels.size(); ++i)
    {
        const float bw = c.Measure(kLabels[i], f, true).x + (f * kRewindBtnPadXTotalEm);
        const Rect b{bx, y0, bx + bw, y0 + (f * kDouble)};
        const bool hot = b.Contains(in.mouse_pos);
        c.Fill(b, ui::Color(hot ? ui_theme.card_active : ui_theme.card), f * kSmallRadiusEm);
        c.Border(b, ui::Color(i == 0U ? ui_theme.accent : ui_theme.border), 1.0F,
                 f * kSmallRadiusEm);
        const float px = f * kRewindBtnPadXEm;
        const float py = f * kHalf;
        c.Text({b.x0 + px, b.y0 + py}, f, ui::Color(ui_theme.text_primary), kLabels[i], true);
        c.Note(ui::ProbeKind::Label, kLabels[i], {b.x0 + px, b.y0 + py, b.x1 - px, b.y1 - py});
        if (d.accept_input && in.mouse_left_clicked && hot)
        {
            (i == 0U ? d.confirm : d.cancel) = true;
        }
        bx = b.x1 + (f * kRewindBtnGapEm);
    }
    return bx;
}

void DrawRewindBar(const ui::Canvas& c, const HudScene& s, const Rect& r, float f, float pad)
{
    RewindBarViewData& d = *s.rewind;
    const theme::UITheme& ui_theme = ResolveTheme(s);
    ui::DrawThemedPanel(c, r, ui_theme, kRewindBgAlpha, f * kCardRadiusEm);
    c.Note(ui::ProbeKind::Region, "rewind", r);
    c.Text({r.x0 + pad, r.y0 + pad}, f, ui::Color(ui_theme.accent), "Rewind", true);
    c.Note(ui::ProbeKind::Label, "rewind-title",
           {r.x0 + pad, r.y0 + pad, r.x0 + pad + c.Measure("Rewind", f, true).x, r.y0 + pad + f});
    const std::string meta =
        std::format("-{:.1f} s of {:.1f} s", d.offset_seconds, d.buffered_seconds);
    const float mw = c.Measure(meta, f).x;
    c.Text({r.x1 - pad - mw, r.y0 + pad}, f, ui::Color(ui_theme.text_primary), meta);
    c.Note(ui::ProbeKind::Value, "rewind-meta",
           {r.x1 - pad - mw, r.y0 + pad, r.x1 - pad, r.y0 + pad + f});
    const float ty = r.y0 + pad + (f * kRewindTrackYEm);
    const Rect track{r.x0 + pad, ty, r.x1 - pad, ty + (f * kRewindTrackHEm)};
    const ui::InputState in = c.Input();
    DrawRewindTrack(c, d, track, f, in, ui_theme);
    const float by = track.y1 + f;
    const float bx = DrawRewindButtons(c, d, r.x0 + pad, by, f, in, ui_theme);
    ui::DrawHints(c, {bx + f, by, r.x1 - pad, by + (f * kDouble)}, f * kHintFontEm,
                  ui::kRewindHints, *s.bindings, s.device, true, &ui_theme);
}

void DrawPauseBanner(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f, float pad,
                     float margin)
{
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const ui::Vec2 lsz = ui::MeasureUIText(c, "PAUSED", f, ui_theme, true);
    const Rect probe =
        ui::DrawHints(c,
                      {c.Frame().Safe().x0, c.Frame().Safe().y0, c.Frame().Safe().x1,
                       c.Frame().Safe().y0 + (f * kDouble)},
                      f * kHintFontEm, ui::kPauseHints, *s.bindings, s.device, false, &ui_theme);
    const float w = (pad * kDouble) + lsz.x + (probe.W() > 0.0F ? f + probe.W() : 0.0F);
    const Rect r = placer.Place(ui::Anchor::TopCenter,
                                {w, std::max(lsz.y, probe.H()) + (pad * kDouble)}, margin);
    if (r.Empty())
    {
        return;
    }
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, r, ui_theme, kBannerBgAlpha, false, true);
    }
    else if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, kBannerBgAlpha, f * kHalf);
    }
    else
    {
        c.Fill(r, ui::Color(ui_theme.rail, kBannerBgAlpha), f * kHalf);
        c.Border(r, ui::Color(ui_theme.accent), 1.0F, f * kHalf);
    }
    const float ly = r.y0 + ((r.H() - lsz.y) * kHalf);
    ui::DrawUIText(c, {r.x0 + pad, ly}, f, ui_theme.accent, 1.0F, "PAUSED", ui_theme, true);
    c.Note(ui::ProbeKind::Region, "banner", r);
    c.Note(ui::ProbeKind::Label, "paused", {r.x0 + pad, ly, r.x0 + pad + lsz.x, ly + lsz.y});
    ui::DrawHints(c, {r.x0 + pad + lsz.x + f, r.y0, r.x1 - pad, r.y1}, f * kHintFontEm,
                  ui::kPauseHints, *s.bindings, s.device, true, &ui_theme);
}

void DrawMetricsHud(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float margin)
{
    const ui::UIFrame& fr = c.Frame();
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const float fh = std::max(c.Px(kMetricsFontPx), kHudMinFontPx * fr.dpi);
    const Hud h{fh, BoxInset(c, ui_theme) + (fh * kHudPadEm),
                core::Clamp(static_cast<float>(s.opacity) / kOpacityScale, 0.0F, 1.0F), &ui_theme};
    const ui::Anchor anchor = kHudCorners[static_cast<std::size_t>(core::Clamp(s.corner, 0, 3))];
    const float zone_y = fr.game.y0 + (fr.game.H() * kGameAvoidTopFrac);
    const std::array<Rect, 1> zone = {Rect{fr.game.x0, zone_y, fr.game.x1, fr.game.y1}};
    const std::span<const Rect> avoid =
        s.corner >= 2 && !fr.game.Empty() ? std::span<const Rect>(zone) : std::span<const Rect>();
    if (s.level > kMetricsHudSimple && DrawDetailedHud(c, s, h, placer, anchor, margin, avoid))
    {
        return;
    }
    DrawSimpleHud(c, s, h, placer, anchor, margin, avoid);
}

constexpr float kPadWidth = 10.2F;
constexpr float kPadKeySize = 0.84F;
constexpr float kArrowEm = 0.70F;
constexpr float kShoulderEm = 1.10F;
constexpr float kMenuKeyEm = 0.57F;

struct PadTile
{
    ui::Vec2 center;
    float width;
    float icon_em;
};

constexpr auto kPadTiles = []
{
    constexpr float kDpadX = 1.55F;
    constexpr float kFaceX = kPadWidth - kDpadX;
    constexpr float kCenterY = 2.42F;
    constexpr float kStep = 0.96F;
    constexpr float kTriggerX = 0.80F;
    constexpr float kShoulderX = 2.30F;
    constexpr float kShoulderY = 0.44F;
    constexpr float kShoulderWidth = 1.38F;
    constexpr float kSelectX = 4.02F;
    constexpr float kMenuKeyWidth = 1.90F;
    std::array<PadTile, kPadTokenCount> tiles{};
    const auto set =
        [&](PadToken token, ui::Vec2 center, float width = kPadKeySize, float icon_em = kArrowEm)
    { tiles[static_cast<std::size_t>(token)] = {center, width, icon_em}; };
    set(PadToken::DpadUp, {kDpadX, kCenterY - kStep});
    set(PadToken::DpadLeft, {kDpadX - kStep, kCenterY});
    set(PadToken::DpadRight, {kDpadX + kStep, kCenterY});
    set(PadToken::DpadDown, {kDpadX, kCenterY + kStep});
    set(PadToken::North, {kFaceX, kCenterY - kStep});
    set(PadToken::West, {kFaceX - kStep, kCenterY});
    set(PadToken::East, {kFaceX + kStep, kCenterY});
    set(PadToken::South, {kFaceX, kCenterY + kStep});
    set(PadToken::LeftTrigger, {kTriggerX, kShoulderY}, kShoulderWidth, kShoulderEm);
    set(PadToken::LeftShoulder, {kShoulderX, kShoulderY}, kShoulderWidth, kShoulderEm);
    set(PadToken::RightShoulder, {kPadWidth - kShoulderX, kShoulderY}, kShoulderWidth, kShoulderEm);
    set(PadToken::RightTrigger, {kPadWidth - kTriggerX, kShoulderY}, kShoulderWidth, kShoulderEm);
    set(PadToken::Back, {kSelectX, kCenterY}, kMenuKeyWidth, kMenuKeyEm);
    set(PadToken::Start, {kPadWidth - kSelectX, kCenterY}, kMenuKeyWidth, kMenuKeyEm);
    return tiles;
}();

const ui::Chip& PadIcon(PadToken token)
{
    static const auto s_icons = []
    {
        std::array<ui::Chip, kPadTokenCount> icons{};
        for (const PadChipSpec& spec : PadInputChips())
        {
            icons[static_cast<std::size_t>(spec.token)] =
                ui::PadChip(ui::Device::PlayStation, spec.token);
        }
        return icons;
    }();
    return s_icons[static_cast<std::size_t>(token)];
}

void DrawPadTile(const ui::Canvas& c, const PadChipSpec& spec, ui::Vec2 origin, float unit,
                 bool pressed)
{
    constexpr ui::Color4 kIdle{0.14F, 0.17F, 0.21F, 1.0F};
    constexpr float kKeyRadius = 0.18F;
    constexpr float kIconEm = 0.92F;
    const PadTile& tile = kPadTiles[static_cast<std::size_t>(spec.token)];
    const ui::Chip& icon = PadIcon(spec.token);
    const ui::Vec2 center(origin.x + (tile.center.x * unit), origin.y + (tile.center.y * unit));
    const float half_w = tile.width * unit * kHalf;
    const float half_h = kPadKeySize * unit * kHalf;
    const Rect r{center.x - half_w, center.y - half_h, center.x + half_w, center.y + half_h};
    const ui::Color32 fill = pressed ? icon.color : ui::Color(kIdle);
    const ui::Color32 ink = pressed ? ui::Color(kHudBg) : icon.color;
    const bool face = spec.token == PadToken::North || spec.token == PadToken::South ||
                      spec.token == PadToken::West || spec.token == PadToken::East;
    if (face)
    {
        c.CircleFilled(center, half_w, fill);
    }
    else
    {
        c.Fill(r, fill, unit * kKeyRadius);
    }
    const float font = unit * (face ? kIconEm : tile.icon_em);
    const ui::Vec2 size = c.Measure(icon.text, font, true);
    c.Text({center.x - (size.x * kHalf), center.y - (size.y * kHalf)}, font, ink, icon.text, true);
    c.Note(ui::ProbeKind::Label, spec.label, r);
}

void DrawInputDisplay(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float margin)
{
    constexpr float kInputUnitPx = 16.0F;
    constexpr float kInputMinUnitPx = 13.0F;
    constexpr float kInputPad = 0.42F;
    constexpr float kInputRadius = 0.3F;
    constexpr float kInputHeight = 3.8F;
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const float box_inset = BoxInset(c, ui_theme);
    const float base_unit = std::max(c.Px(kInputUnitPx), kInputMinUnitPx * c.Frame().dpi);
    const float fit_w = (c.Frame().Safe().W() - (margin * kDouble) - (box_inset * kDouble)) /
                        (kPadWidth + (kInputPad * kDouble));
    const float fit_h = (c.Frame().Safe().H() - (margin * kDouble) - (box_inset * kDouble)) /
                        (kInputHeight + (kInputPad * kDouble));
    const float unit = std::max(1.0F, std::min({base_unit, fit_w, fit_h}));
    const float pad = std::max(unit * kInputPad, box_inset);
    const Rect r = placer.Place(
        ui::Anchor::BottomRight,
        {(unit * kPadWidth) + (pad * kDouble), (unit * kInputHeight) + (pad * kDouble)}, margin);
    if (r.Empty())
    {
        return;
    }
    DrawHudBox(c, r, ui_theme, kInputBgAlpha, unit * kInputRadius);
    c.Note(ui::ProbeKind::Region, "input", r);
    const ui::Vec2 origin(r.x0 + pad, r.y0 + pad);
    for (const PadChipSpec& spec : PadInputChips())
    {
        DrawPadTile(c, spec, origin, unit, (s.pad_mask & spec.bit) != 0U);
    }
}

void DrawInfoPanel(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f, float pad,
                   float margin)
{
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const std::span<const char[machine::kInfoPanelLineBytes]> lines(s.info_panel->lines,
                                                                    s.info_panel->line_count);
    const float max_line_w =
        std::max(0.0F, c.Frame().Safe().W() - (margin * kDouble) - (pad * kDouble));
    std::vector<std::string> fitted;
    fitted.reserve(lines.size());
    float width = 0.0F;
    for (const char* line : lines)
    {
        fitted.push_back(ui::FitUIText(c, line, f, max_line_w, ui_theme, true));
        width = std::max(width, ui::MeasureUIText(c, fitted.back(), f, ui_theme, true).x);
    }
    const float line_h = f * kLineBoxEm;
    const Rect r = placer.Place(
        ui::Anchor::TopRight,
        {width + (pad * kDouble), (line_h * static_cast<float>(lines.size())) + (pad * kDouble)},
        margin);
    if (r.Empty())
    {
        return;
    }
    DrawHudBox(c, r, ui_theme, kInputBgAlpha, pad);
    float y = r.y0 + pad;
    for (const std::string& line : fitted)
    {
        ui::DrawUIText(c, {r.x0 + pad, y}, f, theme::kTextPrimary, 1.0F, line, ui_theme, true,
                       true);
        c.Note(ui::ProbeKind::Label, line, {r.x0 + pad, y, r.x1 - pad, y + f});
        y += line_h;
    }
}

constexpr float kTouchPressedAlpha = 0.92F;
constexpr float kTouchBorderAlpha = 0.72F;
constexpr float kTouchBorderPx = 1.75F;
constexpr float kTouchLinePx = 1.5F;
constexpr float kTouchRoundingFrac = 0.28F;
constexpr float kTouchWordFontFrac = 0.34F;
constexpr float kTouchFaceFontFrac = 0.54F;
constexpr float kTouchDPadArmFrac = 0.34F;
constexpr float kTouchDPadInsetFrac = 0.13F;
constexpr float kTouchShadowOffsetPx = 2.0F;
constexpr float kTouchShadowAlpha = 0.34F;
constexpr float kTouchHighlightAlpha = 0.20F;
constexpr float kTouchFaceHaloScale = 1.12F;
constexpr float kTouchFaceHaloAlpha = 0.24F;
constexpr float kTouchStickTravelFrac = 0.44F;
constexpr float kTouchStickPuckFrac = 0.38F;
constexpr float kTouchStickHaloScale = 1.18F;
constexpr float kTouchStickCapFrac = 0.28F;
constexpr float kTouchStickTickInnerFrac = 0.72F;
constexpr float kTouchStickTickOuterFrac = 0.86F;
constexpr float kTouchChevSpanFrac = 0.16F;
constexpr float kTouchChevDepthFrac = 0.11F;
constexpr float kTouchChevDistFrac = 0.56F;
constexpr float kTouchDPadCenterFrac = 0.16F;
constexpr float kTouchDPadCenterAlpha = 0.72F;
constexpr float kTouchIdleChevAlpha = 0.65F;
constexpr float kTouchLitBorderAlpha = 0.92F;
constexpr float kTouchActiveBoost = 1.25F;
constexpr float kTouchInkBoost = 1.35F;
constexpr float kTouchWordInkBoost = 1.30F;
constexpr float kTouchWordShadowOffsetPx = 1.5F;
constexpr float kTouchMinVisibleAlpha = 0.01F;
constexpr float kTouchUtilityFadeFloor = 0.32F;

[[nodiscard]] std::string_view TouchControlName(frontend::TouchControl control) noexcept
{
    static constexpr std::array<std::string_view, frontend::kTouchControlCount> kNames = {
        "touch_l2",     "touch_l1",    "touch_r1",   "touch_r2",     "touch_menu",
        "touch_toggle", "touch_wheel", "touch_dpad", "touch_tri",    "touch_sq",
        "touch_cir",    "touch_x",     "touch_fast", "touch_select", "touch_start",
    };
    return kNames[static_cast<std::size_t>(control)];
}

[[nodiscard]] std::string_view TouchControlLabel(frontend::TouchControl control,
                                                 bool shown) noexcept
{
    using frontend::TouchControl;
    switch (control)
    {
    case TouchControl::L2:
        return "L2";
    case TouchControl::L1:
        return "L1";
    case TouchControl::R1:
        return "R1";
    case TouchControl::R2:
        return "R2";
    case TouchControl::Menu:
        return "Menu";
    case TouchControl::Toggle:
        return shown ? "Hide" : "Pad";
    case TouchControl::Wheel:
        return "Wheel";
    case TouchControl::FastHold:
        return "FF";
    case TouchControl::Select:
        return "Sel";
    case TouchControl::Start:
        return "Start";
    default:
        return {};
    }
}

void DrawDPadChevron(const ui::Canvas& c, ui::Vec2 tip, ui::Vec2 left, ui::Vec2 right,
                     ui::Color32 col)
{
    c.Line(left, tip, col, kTouchLinePx);
    c.Line(right, tip, col, kTouchLinePx);
}

void DrawAnalogStickWell(const ui::Canvas& c, const frontend::TouchPadController& pad,
                         ui::Vec2 center, float radius, bool pressed, float opacity)
{
    const float tick_inner = radius * kTouchStickTickInnerFrac;
    const float tick_outer = radius * kTouchStickTickOuterFrac;
    const ui::Color32 tick_col = ui::Color(theme::kTextMuted, kTouchBorderAlpha * opacity);
    c.Line({center.x, center.y - tick_outer}, {center.x, center.y - tick_inner}, tick_col,
           kTouchLinePx);
    c.Line({center.x, center.y + tick_inner}, {center.x, center.y + tick_outer}, tick_col,
           kTouchLinePx);
    c.Line({center.x - tick_outer, center.y}, {center.x - tick_inner, center.y}, tick_col,
           kTouchLinePx);
    c.Line({center.x + tick_inner, center.y}, {center.x + tick_outer, center.y}, tick_col,
           kTouchLinePx);

    const core::Vec2 stick = pad.StickOffset();
    const float travel = radius * kTouchStickTravelFrac;
    const ui::Vec2 puck_c{center.x + (stick.x * travel), center.y + (stick.y * travel)};
    const float puck_r = radius * kTouchStickPuckFrac;
    const Rect puck_box{puck_c.x - puck_r, puck_c.y - puck_r, puck_c.x + puck_r, puck_c.y + puck_r};
    if (pressed)
    {
        c.CircleFilled(puck_c, puck_r * kTouchStickHaloScale,
                       ui::Color(theme::kAccent, kTouchHighlightAlpha * opacity));
    }
    c.CircleFilled({puck_c.x, puck_c.y + kTouchShadowOffsetPx}, puck_r,
                   ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, 1.0F), kTouchShadowAlpha * opacity));
    c.CircleFilled(puck_c, puck_r,
                   ui::Color(pressed ? theme::kCardActive : theme::kCardHover,
                             std::min(1.0F, opacity * kTouchActiveBoost)));
    c.Border(puck_box,
             ui::Color(pressed ? theme::kAccent : theme::kTextPrimary,
                       (pressed ? kTouchPressedAlpha : kTouchBorderAlpha) * opacity),
             kTouchBorderPx, puck_r);
    c.CircleFilled(puck_c, puck_r * kTouchStickCapFrac,
                   ui::Color(pressed ? theme::kAccent : theme::kBorder, opacity));
}

void DrawDPadChevrons(const ui::Canvas& c, ui::Vec2 center, float arm, float radius, bool up,
                      bool down, bool left, bool right, float opacity)
{
    const ui::Color32 idle_chev = ui::Color(theme::kTextMuted, kTouchIdleChevAlpha * opacity);
    const ui::Color32 hi_chev = ui::Color(kHudBg, std::min(1.0F, opacity * kTouchActiveBoost));
    const float chev_span = arm * kTouchChevSpanFrac;
    const float chev_depth = arm * kTouchChevDepthFrac;
    const float chev_dist = radius * kTouchChevDistFrac;
    DrawDPadChevron(c, {center.x, center.y - chev_dist - chev_depth},
                    {center.x - chev_span, center.y - chev_dist + chev_depth},
                    {center.x + chev_span, center.y - chev_dist + chev_depth},
                    up ? hi_chev : idle_chev);
    DrawDPadChevron(c, {center.x, center.y + chev_dist + chev_depth},
                    {center.x - chev_span, center.y + chev_dist - chev_depth},
                    {center.x + chev_span, center.y + chev_dist - chev_depth},
                    down ? hi_chev : idle_chev);
    DrawDPadChevron(c, {center.x - chev_dist - chev_depth, center.y},
                    {center.x - chev_dist + chev_depth, center.y - chev_span},
                    {center.x - chev_dist + chev_depth, center.y + chev_span},
                    left ? hi_chev : idle_chev);
    DrawDPadChevron(c, {center.x + chev_dist + chev_depth, center.y},
                    {center.x + chev_dist - chev_depth, center.y - chev_span},
                    {center.x + chev_dist - chev_depth, center.y + chev_span},
                    right ? hi_chev : idle_chev);
}

void DrawDPadCrossArms(const ui::Canvas& c, const Rect& r, const frontend::TouchPadController& pad,
                       ui::Vec2 center, float radius, float opacity)
{
    const float arm = r.W() * kTouchDPadArmFrac;
    const float half_arm = arm * kHalf;
    const float pad_inset = r.W() * kTouchDPadInsetFrac;
    const Rect vert{center.x - half_arm, r.y0 + pad_inset, center.x + half_arm, r.y1 - pad_inset};
    const Rect horiz{r.x0 + pad_inset, center.y - half_arm, r.x1 - pad_inset, center.y + half_arm};
    const ui::Color32 arm_col = ui::Color(theme::kBorder, kTouchBorderAlpha * opacity);
    const float round = arm * kTouchRoundingFrac;
    c.Fill(vert, arm_col, round);
    c.Fill(horiz, arm_col, round);

    const auto& btns = pad.State().buttons;
    const ui::Color32 hi = ui::Color(theme::kAccent, kTouchPressedAlpha * opacity);
    const bool up = btns[static_cast<std::size_t>(PadToken::DpadUp)];
    const bool down = btns[static_cast<std::size_t>(PadToken::DpadDown)];
    const bool left = btns[static_cast<std::size_t>(PadToken::DpadLeft)];
    const bool right = btns[static_cast<std::size_t>(PadToken::DpadRight)];
    if (up)
    {
        c.Fill({vert.x0, vert.y0, vert.x1, center.y - half_arm}, hi, round);
    }
    if (down)
    {
        c.Fill({vert.x0, center.y + half_arm, vert.x1, vert.y1}, hi, round);
    }
    if (left)
    {
        c.Fill({horiz.x0, horiz.y0, center.x - half_arm, horiz.y1}, hi, round);
    }
    if (right)
    {
        c.Fill({center.x + half_arm, horiz.y0, horiz.x1, horiz.y1}, hi, round);
    }

    DrawDPadChevrons(c, center, arm, radius, up, down, left, right, opacity);
    c.CircleFilled(center, arm * kTouchDPadCenterFrac,
                   ui::Color(theme::kCard, kTouchDPadCenterAlpha * opacity));
}

void DrawTouchDPad(const ui::Canvas& c, const Rect& r, const frontend::TouchPadController& pad,
                   bool pressed, float opacity)
{
    const float radius = r.W() * kHalf;
    const ui::Vec2 center = r.Centre();
    const ui::Color4 shell = pressed ? theme::kCardActive : theme::kCard;
    c.CircleFilled({center.x, center.y + kTouchShadowOffsetPx}, radius,
                   ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, 1.0F), kTouchShadowAlpha * opacity));
    c.CircleFilled(center, radius,
                   ui::Color(shell, (pressed ? kTouchPressedAlpha : 1.0F) * opacity));
    c.Border(r, ui::Color(pressed ? theme::kAccent : theme::kBorder, kTouchBorderAlpha * opacity),
             kTouchBorderPx, radius);
    if (pad.StickMode() == frontend::TouchStickMode::Analog)
    {
        DrawAnalogStickWell(c, pad, center, radius, pressed, opacity);
        return;
    }
    DrawDPadCrossArms(c, r, pad, center, radius, opacity);
}

ui::Color32 WithAlpha(ui::Color32 rgb, float alpha) noexcept
{
    constexpr float kByteScale = 255.0F;
    constexpr ui::Color32 kRgbMask = 0x00FFFFFFU;
    constexpr unsigned kAlphaShift = 24U;
    const auto a =
        static_cast<ui::Color32>(std::lround(std::clamp(alpha, 0.0F, 1.0F) * kByteScale));
    return (rgb & kRgbMask) | (a << kAlphaShift);
}

void DrawTouchFaceButton(const ui::Canvas& c, const Rect& r, frontend::TouchControl control,
                         bool pressed, float opacity)
{
    using frontend::TouchControl;
    PadToken token = PadToken::South;
    if (control == TouchControl::Triangle)
    {
        token = PadToken::North;
    }
    else if (control == TouchControl::Square)
    {
        token = PadToken::West;
    }
    else if (control == TouchControl::Circle)
    {
        token = PadToken::East;
    }
    const ui::Chip& icon = PadIcon(token);
    const ui::Vec2 center = r.Centre();
    const float radius = std::min(r.W(), r.H()) * kHalf;
    const ui::Color32 shadow =
        ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, 1.0F), kTouchShadowAlpha * opacity);
    c.CircleFilled({center.x, center.y + kTouchShadowOffsetPx}, radius, shadow);
    if (pressed)
    {
        c.CircleFilled(center, radius * kTouchFaceHaloScale,
                       ui::Color(theme::kAccent, kTouchFaceHaloAlpha * opacity));
    }
    const ui::Color32 fill = pressed ? WithAlpha(icon.color, opacity * kTouchActiveBoost)
                                     : ui::Color(theme::kCard, opacity);
    const ui::Color32 ink = pressed ? ui::Color(kHudBg, std::min(1.0F, opacity * kTouchInkBoost))
                                    : WithAlpha(icon.color, opacity * kTouchActiveBoost);
    const ui::Color32 edge = pressed ? ui::Color(theme::kAccent, opacity)
                                     : WithAlpha(icon.color, kTouchBorderAlpha * opacity);
    c.CircleFilled(center, radius, fill);
    c.Border(r, edge, kTouchBorderPx, radius);
    const float font = std::min(r.W(), r.H()) * kTouchFaceFontFrac;
    const ui::Vec2 sz = c.Measure(icon.text, font, true);
    c.Text({center.x - (sz.x * kHalf), center.y - (sz.y * kHalf)}, font, ink, icon.text, true);
}

void DrawTouchWordButton(const ui::Canvas& c, const Rect& r, std::string_view label, bool pressed,
                         bool active_toggle, float opacity)
{
    const float rounding = std::min(r.W(), r.H()) * kTouchRoundingFrac;
    const Rect shadow_r{r.x0, r.y0 + kTouchWordShadowOffsetPx, r.x1,
                        r.y1 + kTouchWordShadowOffsetPx};
    c.Fill(shadow_r, ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, 1.0F), kTouchShadowAlpha * opacity),
           rounding);
    const bool lit = pressed || active_toggle;
    const ui::Color4 bg = lit ? theme::kAccentTint : theme::kCard;
    const ui::Color4 edge = lit ? theme::kAccent : theme::kBorder;
    c.Fill(r, ui::Color(bg, (pressed ? kTouchPressedAlpha : 1.0F) * opacity), rounding);
    c.Border(r, ui::Color(edge, (lit ? kTouchLitBorderAlpha : kTouchBorderAlpha) * opacity),
             kTouchBorderPx, rounding);
    const float font = std::min(r.W(), r.H()) * kTouchWordFontFrac;
    const ui::Vec2 sz = c.Measure(label, font, true);
    const ui::Vec2 center = r.Centre();
    const ui::Color32 ink = ui::Color(lit ? theme::kAccent : theme::kTextPrimary,
                                      std::min(1.0F, opacity * kTouchWordInkBoost));
    c.Text({center.x - (sz.x * kHalf), center.y - (sz.y * kHalf)}, font, ink, label, true);
}

void DrawSingleTouchControl(const ui::Canvas& c, const frontend::TouchPadController& pad,
                            frontend::TouchControl control, bool fast_forward_active,
                            float main_opacity, float utility_opacity)
{
    using frontend::TouchControl;
    const Rect r = pad.Layout().Rect(control);
    const bool pressed = pad.Pressed(control);
    const bool is_utility = control == TouchControl::Toggle || control == TouchControl::Menu;
    const float opacity = is_utility ? utility_opacity : main_opacity;
    c.Note(ui::ProbeKind::Region, TouchControlName(control), r);
    if (opacity <= kTouchMinVisibleAlpha)
    {
        return;
    }
    if (control == TouchControl::DPad)
    {
        DrawTouchDPad(c, r, pad, pressed, opacity);
    }
    else if (control == TouchControl::Triangle || control == TouchControl::Square ||
             control == TouchControl::Circle || control == TouchControl::Cross)
    {
        DrawTouchFaceButton(c, r, control, pressed, opacity);
    }
    else
    {
        DrawTouchWordButton(c, r, TouchControlLabel(control, pad.Shown()), pressed,
                            control == TouchControl::FastHold && fast_forward_active, opacity);
    }
}

void DrawTouchControls(const ui::Canvas& c, const frontend::TouchPadController& pad,
                       bool fast_forward_active)
{
    const float main_opacity = pad.EffectiveOpacity();
    const float utility_opacity =
        pad.GamepadConnected() ? std::max(kTouchUtilityFadeFloor, main_opacity) : pad.BaseOpacity();
    for (std::size_t i = 0U; i < frontend::kTouchControlCount; ++i)
    {
        const auto control = static_cast<frontend::TouchControl>(i);
        if (pad.Visible(control))
        {
            DrawSingleTouchControl(c, pad, control, fast_forward_active, main_opacity,
                                   utility_opacity);
        }
    }
}

}

void DrawCardSaveBanner(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                        float pad, float margin)
{
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const float max_text_w =
        std::max(0.0F, c.Frame().Safe().W() - (margin * kDouble) - (pad * kDouble));
    const std::string fitted = ui::FitUIText(c, s.card_save_status, f, max_text_w, ui_theme, true);
    const ui::Vec2 sz = ui::MeasureUIText(c, fitted, f, ui_theme, true);
    const Rect r = placer.Place(ui::Anchor::TopCenter,
                                {sz.x + (pad * kDouble), sz.y + (pad * kDouble)}, margin);
    if (r.Empty())
    {
        return;
    }
    DrawHudBox(c, r, ui_theme, kInputBgAlpha, pad);
    ui::DrawUIText(c, {r.x0 + pad, r.y0 + pad}, f, ui_theme.accent, 1.0F, fitted, ui_theme, true,
                   true);
    c.Note(ui::ProbeKind::Label, "card-save-status",
           {r.x0 + pad, r.y0 + pad, r.x0 + pad + sz.x, r.y0 + pad + sz.y});
}

constexpr unsigned kByteMask = 0xFFU;
constexpr unsigned kRedShift = 24U;
constexpr unsigned kGreenShift = 16U;
constexpr unsigned kBlueShift = 8U;
constexpr float kDevMapWidthPx = 168.0F;
constexpr float kDevMapHeightPx = 134.0F;
constexpr float kDevMapGridW = 100.0F;
constexpr float kDevMapGridH = 80.0F;
constexpr float kDevMapTitleEm = 1.15F;
constexpr float kDevMapPadBottomMul = 2.4F;
constexpr float kDevHudBgAlpha = 0.88F;
constexpr float kDevHudQuickAlpha = 0.84F;
constexpr float kDevHudTitleScale = 0.85F;
constexpr float kDevHudSubPadMul = 0.75F;
constexpr float kDevMapWellAlpha = 0.85F;
constexpr float kDevMapWellRadiusEm = 0.25F;
constexpr float kDevMapWingAlpha = 0.55F;
constexpr float kDevMapCorridorAlpha = 0.45F;
constexpr float kDevMapReturnRadius = 3.5F;
constexpr float kDevMapReturnRound = 1.5F;
constexpr float kDevMapModDotRadius = 2.6F;
constexpr float kDevMapStationDotRadius = 3.2F;
constexpr float kDevMapPlayerHalo = 5.0F;
constexpr float kDevMapPlayerDot = 3.0F;
constexpr float kDevMapPlayerHaloAlpha = 0.35F;
constexpr float kDevNameplatePadWMul = 2.5F;
constexpr float kDevNameplatePadHMul = 1.4F;
constexpr float kDevNameplateTwoLineEm = 2.25F;
constexpr float kDevNameplateOneLineEm = 1.15F;
constexpr float kDevNameplateBarInset = 3.0F;
constexpr float kDevNameplateBarRound = 1.5F;
constexpr float kDevNameplateTextPadMul = 0.7F;
constexpr float kDevQuickBarPadWMul = 2.4F;
constexpr float kDevQuickBarPadHMul = 1.2F;
constexpr float kDevQuickBarTextXMul = 1.2F;
constexpr float kDevQuickBarTextYMul = 0.6F;
constexpr std::uint32_t kDevDefaultWingRgba = 0x5FA8E0FFU;
constexpr ui::Color4 kDevMapWellColor{0.05F, 0.06F, 0.09F, kDevMapWellAlpha};
constexpr ui::Color4 kDevReturnBeaconColor{0.88F, 0.92F, 0.98F, 0.95F};
constexpr ui::Color4 kDevModStationColor{0.32F, 0.82F, 0.96F, 1.0F};
constexpr ui::Color4 kDevBuiltinStationColor{0.96F, 0.72F, 0.24F, 1.0F};
constexpr ui::Color4 kDevPlayerColor{1.0F, 1.0F, 1.0F, 1.0F};
constexpr ui::Color4 kDevPlayerHaloColor{1.0F, 1.0F, 1.0F, kDevMapPlayerHaloAlpha};

ui::Color4 ColorFromRgba(std::uint32_t rgba, float alpha = 1.0F) noexcept
{
    constexpr float kInv255 = 1.0F / 255.0F;
    return {static_cast<float>((rgba >> kRedShift) & kByteMask) * kInv255,
            static_cast<float>((rgba >> kGreenShift) & kByteMask) * kInv255,
            static_cast<float>((rgba >> kBlueShift) & kByteMask) * kInv255,
            static_cast<float>(rgba & kByteMask) * kInv255 * alpha};
}

struct MinimapRect
{
    int x0;
    int y0;
    int x1;
    int y1;
    std::uint32_t rgba;
    bool is_wing;
};

// Mirrors the 3x3 grand hall footprint (100x80 cells) for live minimap drawing.
inline constexpr std::array<MinimapRect, 21> kDevRoomMinimapRects = {{
    {42, 34, 58, 46, 0x4E89B8FFU, true},  {42, 14, 58, 26, 0x47A37DFFU, true},
    {66, 32, 84, 48, 0xC45B4BFFU, true},  {16, 32, 34, 48, 0xC99A3EFFU, true},
    {42, 54, 58, 68, 0x67A857FFU, true},  {16, 14, 34, 26, 0x8C6CC4FFU, true},
    {66, 14, 84, 26, 0x3FA5A5FFU, true},  {66, 54, 84, 68, 0xC77C43FFU, true},
    {16, 54, 34, 68, 0x52B5D9FFU, true},  {47, 26, 53, 34, 0x535D6BFFU, false},
    {58, 37, 66, 43, 0x535D6BFFU, false}, {34, 37, 42, 43, 0x535D6BFFU, false},
    {47, 46, 53, 54, 0x535D6BFFU, false}, {34, 18, 42, 22, 0x535D6BFFU, false},
    {58, 18, 66, 22, 0x535D6BFFU, false}, {22, 26, 28, 32, 0x535D6BFFU, false},
    {72, 26, 78, 32, 0x535D6BFFU, false}, {22, 48, 28, 54, 0x535D6BFFU, false},
    {72, 48, 78, 54, 0x535D6BFFU, false}, {34, 59, 42, 63, 0x535D6BFFU, false},
    {58, 59, 66, 63, 0x535D6BFFU, false},
}};

constexpr float kDevMapDoorDiamond = 2.8F;
constexpr float kDevSubRoomX0 = 30.0F;
constexpr float kDevSubRoomY0 = 24.0F;
constexpr float kDevSubRoomX1 = 70.0F;
constexpr float kDevSubRoomY1 = 56.0F;
constexpr ui::Color4 kDevDoorwayColor{0.36F, 0.92F, 0.68F, 1.0F};
constexpr ui::Color4 kDevRetailDoorColor{0.96F, 0.84F, 0.34F, 1.0F};

const char* DevRoomPhaseBadge(machine::DevRoomPhase phase) noexcept
{
    switch (phase)
    {
    case machine::DevRoomPhase::GrandHall:
        return "Grand Hall";
    case machine::DevRoomPhase::SubRoom:
        return "SubRoom";
    case machine::DevRoomPhase::BattlePreview:
        return "Battle Preview";
    case machine::DevRoomPhase::Transitioning:
        return "Transitioning";
    case machine::DevRoomPhase::Inactive:
        return "Dev Room";
    }
    return "Dev Room";
}

ui::Color4 DoorwayMarkerColor(const machine::DevRoomHudDoorway& dw) noexcept
{
    if (dw.is_return)
    {
        return kDevReturnBeaconColor;
    }
    if (dw.is_retail_preview)
    {
        return kDevRetailDoorColor;
    }
    return kDevDoorwayColor;
}

void DrawDevRoomDoorwayMarkers(const ui::Canvas& c, const machine::DevRoomHudSnapshot& snap,
                               float ox, float oy, float sx, float sy)
{
    for (int i = 0; i < snap.doorway_count && i < machine::kDevRoomMaxHudDoorways; ++i)
    {
        const machine::DevRoomHudDoorway& dw = snap.doorways[i];
        const float dx = ox + (static_cast<float>(dw.x) * sx);
        const float dy = oy + (static_cast<float>(dw.y) * sy);
        c.Fill({dx - kDevMapDoorDiamond, dy - kDevMapDoorDiamond, dx + kDevMapDoorDiamond,
                dy + kDevMapDoorDiamond},
               ui::Color(DoorwayMarkerColor(dw)), 1.0F);
    }
}

void DrawDevRoomMinimapMarkers(const ui::Canvas& c, const machine::DevRoomHudSnapshot& snap,
                               float ox, float oy, float sx, float sy)
{
    const float rpx = ox + (static_cast<float>(snap.return_pad_x) * sx);
    const float rpy = oy + (static_cast<float>(snap.return_pad_y) * sy);
    c.Fill({rpx - kDevMapReturnRadius, rpy - kDevMapReturnRadius, rpx + kDevMapReturnRadius,
            rpy + kDevMapReturnRadius},
           ui::Color(kDevReturnBeaconColor), kDevMapReturnRound);
    DrawDevRoomDoorwayMarkers(c, snap, ox, oy, sx, sy);
    for (int i = 0; i < snap.station_count && i < machine::kDevRoomMaxHudStations; ++i)
    {
        const machine::DevRoomHudStation& st = snap.stations[i];
        const float px = ox + (static_cast<float>(st.x) * sx);
        const float py = oy + (static_cast<float>(st.y) * sy);
        const float r = st.is_modder ? kDevMapModDotRadius : kDevMapStationDotRadius;
        const ui::Color4 col = st.is_modder ? kDevModStationColor : kDevBuiltinStationColor;
        c.Fill({px - r, py - r, px + r, py + r}, ui::Color(col), r * kHalf);
    }
    const float plx = ox + (static_cast<float>(snap.player_x) * sx);
    const float ply = oy + (static_cast<float>(snap.player_y) * sy);
    c.Fill({plx - kDevMapPlayerHalo, ply - kDevMapPlayerHalo, plx + kDevMapPlayerHalo,
            ply + kDevMapPlayerHalo},
           ui::Color(kDevPlayerHaloColor), kDevMapPlayerHalo);
    c.Fill({plx - kDevMapPlayerDot, ply - kDevMapPlayerDot, plx + kDevMapPlayerDot,
            ply + kDevMapPlayerDot},
           ui::Color(kDevPlayerColor), kDevMapPlayerDot);
}

void DrawDevRoomMinimap(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                        float pad, float margin)
{
    const machine::DevRoomHudSnapshot& snap = *s.dev_room_hud;
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const float map_w = c.Px(kDevMapWidthPx);
    const float map_h = c.Px(kDevMapHeightPx);
    const float title_h = f * kDevMapTitleEm;
    const float total_w = map_w + (pad * kDouble);
    const float total_h = map_h + title_h + (pad * kDevMapPadBottomMul);
    const Rect box = placer.Place(ui::Anchor::TopRight, {total_w, total_h}, margin);
    if (box.Empty())
    {
        return;
    }
    const bool in_sub_room = snap.phase == machine::DevRoomPhase::SubRoom;
    const std::string_view map_title = in_sub_room ? "Room Map" : "Grand Hall Map";
    DrawHudBox(c, box, ui_theme, kDevHudBgAlpha, f * kCardRadiusEm);
    DrawHudText(c, {box.x0 + pad, box.y0 + (pad * kDevHudSubPadMul)}, f * kDevHudTitleScale,
                theme::kTextPrimary, map_title, true);
    const float ox = box.x0 + pad;
    const float oy = box.y0 + pad + title_h;
    const float sx = map_w / kDevMapGridW;
    const float sy = map_h / kDevMapGridH;
    c.Fill({ox, oy, ox + map_w, oy + map_h}, ui::Color(kDevMapWellColor), f * kDevMapWellRadiusEm);
    if (in_sub_room)
    {
        const std::uint32_t room_col =
            snap.wing_color != 0U ? snap.wing_color : kDevDefaultWingRgba;
        c.Fill({ox + (kDevSubRoomX0 * sx), oy + (kDevSubRoomY0 * sy), ox + (kDevSubRoomX1 * sx),
                oy + (kDevSubRoomY1 * sy)},
               ui::Color(ColorFromRgba(room_col, kDevMapWingAlpha)), f * kSmallRadiusEm);
    }
    else
    {
        for (const MinimapRect& mr : kDevRoomMinimapRects)
        {
            const Rect cell{
                ox + (static_cast<float>(mr.x0) * sx), oy + (static_cast<float>(mr.y0) * sy),
                ox + (static_cast<float>(mr.x1) * sx), oy + (static_cast<float>(mr.y1) * sy)};
            const float alpha = mr.is_wing ? kDevMapWingAlpha : kDevMapCorridorAlpha;
            c.Fill(cell, ui::Color(ColorFromRgba(mr.rgba, alpha)), 0.0F);
        }
    }
    DrawDevRoomMinimapMarkers(c, snap, ox, oy, sx, sy);
    c.Note(ui::ProbeKind::Region, "dev-room-minimap", box);
}

std::string FormatNearbyPrompt(const machine::DevRoomHudSnapshot& snap)
{
    if (snap.nearby_label[0] == '\0')
    {
        return {};
    }
    if (snap.nearby_detail[0] != '\0')
    {
        return std::format("{}  -  {}", snap.nearby_label, snap.nearby_detail);
    }
    return {snap.nearby_label};
}

void DrawDevRoomNameplate(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                          float pad, float margin)
{
    const machine::DevRoomHudSnapshot& snap = *s.dev_room_hud;
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const std::string_view label =
        (snap.phase == machine::DevRoomPhase::SubRoom && snap.room_name[0] != '\0')
            ? std::string_view(snap.room_name)
            : std::string_view(snap.wing_name);
    const std::string title = std::format("[{}] {}   ({}, {})", DevRoomPhaseBadge(snap.phase),
                                          label, snap.player_x, snap.player_y);
    const std::string prompt = FormatNearbyPrompt(snap);
    const bool has_prompt = !prompt.empty();
    const float title_w = c.Measure(title, f).x;
    const float prompt_w = has_prompt ? c.Measure(prompt, f * kDevHudTitleScale).x : 0.0F;
    const float box_w =
        std::max(title_w, prompt_w) + (pad * kDevNameplatePadWMul) + kToastAccentBarPx;
    const float box_h = (pad * kDevNameplatePadHMul) +
                        (f * (has_prompt ? kDevNameplateTwoLineEm : kDevNameplateOneLineEm));
    const Rect box = placer.Place(ui::Anchor::TopCenter, {box_w, box_h}, margin);
    if (box.Empty())
    {
        return;
    }
    DrawHudBox(c, box, ui_theme, kDevHudBgAlpha, f * kCardRadiusEm);
    const std::uint32_t wing_col = snap.wing_color != 0U ? snap.wing_color : kDevDefaultWingRgba;
    c.Fill({box.x0, box.y0 + kDevNameplateBarInset, box.x0 + kToastAccentBarPx,
            box.y1 - kDevNameplateBarInset},
           ui::Color(ColorFromRgba(wing_col, 1.0F)), kDevNameplateBarRound);
    const float tx = box.x0 + pad + kToastAccentBarPx;
    const float ty = box.y0 + (pad * kDevNameplateTextPadMul);
    DrawHudText(c, {tx, ty}, f, theme::kTextPrimary, title, true);
    if (has_prompt)
    {
        DrawHudText(c, {tx, ty + (f * kDevNameplateOneLineEm)}, f * kDevHudTitleScale,
                    ui_theme.accent, prompt, false);
    }
    c.Note(ui::ProbeKind::Region, "dev-room-nameplate", box);
}

void DrawDevRoomQuickBar(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                         float pad, float margin)
{
    const theme::UITheme& ui_theme = ResolveTheme(s);
    const std::string_view hint = "1-9 Rooms    H Hall    R Return    F9 Workbench";
    const float qf = f * kDevHudTitleScale;
    const ui::Vec2 sz = c.Measure(hint, qf);
    const Rect box = placer.Place(
        ui::Anchor::BottomCenter,
        {sz.x + (pad * kDevQuickBarPadWMul), sz.y + (pad * kDevQuickBarPadHMul)}, margin);
    if (box.Empty())
    {
        return;
    }
    DrawHudBox(c, box, ui_theme, kDevHudQuickAlpha, f * kSmallRadiusEm);
    DrawHudText(c, {box.x0 + (pad * kDevQuickBarTextXMul), box.y0 + (pad * kDevQuickBarTextYMul)},
                qf, kHudLabel, hint, false);
    c.Note(ui::ProbeKind::Region, "dev-room-quickbar", box);
}

void DrawDevRoomHud(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f, float pad,
                    float margin)
{
    if (s.dev_room_hud == nullptr || !s.dev_room_hud->in_dev_room)
    {
        return;
    }
    DrawDevRoomMinimap(c, s, placer, f, pad, margin);
    DrawDevRoomNameplate(c, s, placer, f, pad, margin);
    DrawDevRoomQuickBar(c, s, placer, f, pad, margin);
}

void DrawHudScene(const ui::Canvas& c, const HudScene& s)
{
    const ui::UIFrame& fr = c.Frame();
    const float margin = c.Px(kHudMarginPx);
    ui::Placer placer(fr.Safe(), c.Px(kPlacerGapPx));
    const float f = c.Px(kBaseFontPx);
    const float pad = f * kBasePadEm;
    if (s.banner)
    {
        DrawPauseBanner(c, s, placer, f, pad, margin);
    }
    if (!s.card_save_status.empty())
    {
        DrawCardSaveBanner(c, s, placer, f, pad, margin);
    }
    if (s.rewind != nullptr)
    {
        const float w = std::min(fr.Safe().W() - (margin * kDouble),
                                 core::Clamp(fr.Safe().W() * kRewindWidthFrac,
                                             c.Px(kRewindMinWidthPx), c.Px(kRewindMaxWidthPx)));
        if (const Rect r = placer.Place(ui::Anchor::BottomCenter,
                                        {w, (pad * kDouble) + (f * kRewindHeightEm)}, margin);
            !r.Empty())
        {
            DrawRewindBar(c, s, r, f, pad);
        }
    }
    if (s.level > 0 && s.metrics != nullptr)
    {
        DrawMetricsHud(c, s, placer, margin);
    }
    if (s.input_display)
    {
        DrawInputDisplay(c, s, placer, margin);
    }
    if (s.info_panel != nullptr && s.info_panel->line_count != 0U)
    {
        DrawInfoPanel(c, s, placer, f, pad, margin);
    }
    if (s.touch_pad != nullptr)
    {
        DrawTouchControls(c, *s.touch_pad, s.fast_forward);
    }
    DrawDevRoomHud(c, s, placer, f, pad, margin);
    if (!s.toasts.empty())
    {
        DrawToastSection(c, s, placer, f, pad, margin);
    }
}

}
