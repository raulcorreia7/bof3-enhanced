#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/layout/hud_layout.h"
#include "engine/platform/input/touch_pad.h"
#include "engine/settings/gameplay_settings.h"
#include "engine/settings/ui_settings.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "scaling/formulas.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/encounter_tier_overrides.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/ui_skin.h"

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

namespace ui
{
using namespace runtime;

namespace
{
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
constexpr float kHUDMarginPx = 12.0F;
constexpr float kPlacerGapPx = 6.0F;
constexpr float kBaseFontPx = 15.0F;
constexpr float kBasePadEm = 0.7F;
constexpr float kBannerBgAlpha = 0.94F;
constexpr float kRewindWidthFrac = 0.68F;
constexpr float kRewindMinWidthPx = 420.0F;
constexpr float kRewindMaxWidthPx = 860.0F;
constexpr float kRewindHeightEm = 5.5F;
constexpr float kMetricsFontPx = 12.5F;
constexpr float kHUDMinFontPx = 11.0F;
constexpr float kHUDPadEm = 0.55F;
constexpr float kOpacityScale = 100.0F;
constexpr float kGameAvoidTopFrac = 0.62F;
constexpr float kDetailedMaxWidthFrac = 0.6F;
constexpr float kInputBgAlpha = 0.9F;
constexpr float kGameBoxInsetPx = 5.0F;
constexpr ui::Color4 kWarn{0.96F, 0.66F, 0.26F, 1.0F};
constexpr ui::Color4 kHUDLabel{0.84F, 0.87F, 0.92F, 1.0F};
constexpr ui::Color4 kHUDBg{0.04F, 0.045F, 0.055F, 1.0F};

constexpr std::array<ui::Anchor, 4> kHUDCorners = {
    ui::Anchor::TopLeft,
    ui::Anchor::TopRight,
    ui::Anchor::BottomLeft,
    ui::Anchor::BottomRight,
};

const ui::UITheme& ResolveTheme(const HUDScene& s) noexcept
{
    static const ui::UITheme s_neutral = ui::MakeNeutralTheme();
    return s.ui_theme != nullptr ? *s.ui_theme : s_neutral;
}

void DrawHUDChrome(const ui::Canvas& c, const Rect& r, const ui::UITheme& ui_theme,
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
    static constexpr std::size_t kValueCap = 40U;
    std::string_view label;
    std::array<char, kValueCap> value_buf{};
    std::uint8_t value_len = 0U;
    bool warn = false;
    float label_width = 0.0F;
    float value_width = 0.0F;

    [[nodiscard]] std::string_view Value() const noexcept { return {value_buf.data(), value_len}; }
};

struct HUD
{
    float fh;
    float pad;
    float alpha;
    const ui::UITheme* theme;
};

template <std::size_t N, typename... Args>
std::string_view FormatInto(std::array<char, N>& buf, std::format_string<Args...> fmt,
                            Args&&... args) noexcept
{
    const auto res = std::format_to_n(buf.data(), N, fmt, std::forward<Args>(args)...);
    return {buf.data(), static_cast<std::size_t>(res.out - buf.data())};
}

template <std::size_t N>
std::string_view FormatSpeedText(std::array<char, N>& buf, unsigned speed) noexcept
{
    return speed == kUncappedFastForwardSpeed ? std::string_view("Max")
                                              : FormatInto(buf, "{}x", speed);
}

float BoxInset(const ui::Canvas& c, const ui::UITheme& ui_theme)
{
    return ui_theme.HasGameStyle() ? static_cast<float>(ui::GamePixelScale(c)) * kGameBoxInsetPx
                                   : 0.0F;
}

void DrawHUDBox(const ui::Canvas& c, const Rect& r, const ui::UITheme& ui_theme, float alpha,
                float radius)
{
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, r, ui_theme, alpha, false, true);
        return;
    }
    DrawHUDChrome(c, r, ui_theme, kHUDBg, alpha, 0.0F, radius);
}

void DrawMetricsBackground(const ui::Canvas& c, const HUD& h, const Rect& r)
{
    DrawHUDBox(c, r, *h.theme, h.alpha, h.fh * kSmallRadiusEm);
    c.Note(ui::ProbeKind::Region, "hud", r);
}

struct MetricRowList
{
    static constexpr std::size_t kMaxRows = 16U;
    std::array<MetricRow, kMaxRows> items{};
    std::size_t count = 0U;

    template <typename... Args>
    void PushFmt(std::string_view label, bool warn, std::format_string<Args...> fmt,
                 Args&&... args) noexcept
    {
        if (count >= kMaxRows)
        {
            return;
        }
        MetricRow& row = items[count++];
        row.label = label;
        row.warn = warn;
        row.value_len = static_cast<std::uint8_t>(
            FormatInto(row.value_buf, fmt, std::forward<Args>(args)...).size());
    }

    [[nodiscard]] std::span<MetricRow> View() noexcept { return {items.data(), count}; }

    [[nodiscard]] bool empty() const noexcept { return count == 0U; }

    [[nodiscard]] std::size_t size() const noexcept { return count; }
};

void AppendAudioAndStatusRows(MetricRowList& rows, const HUDScene& s) noexcept
{
    const RuntimeMetrics& m = *s.metrics;
    const auto& audio = m.audio;
    if (audio.total_latency_ms > 0.0F)
    {
        rows.PushFmt("Audio delay", false, "{:.0f} ms", audio.total_latency_ms);
    }
    if (const auto glitches = audio.underruns + audio.overflows; glitches > 0U)
    {
        rows.PushFmt("Audio glitches", true, "{}", glitches);
    }
    if (m.rewind_budget_mb > 0.0F)
    {
        rows.PushFmt("Rewind", m.warn_rewind, "{:.1f}/{:.0f} MB ({:.0f}s)", m.rewind_used_mb,
                     m.rewind_budget_mb, m.rewind_seconds);
    }
    if (s.fast_forward)
    {
        std::array<char, 16> speed_buf{};
        rows.PushFmt("Speed", false, "{}", FormatSpeedText(speed_buf, s.ff_speed));
    }
}

MetricRowList BuildMetricRows(const HUDScene& s) noexcept
{
    const RuntimeMetrics& m = *s.metrics;
    const MetricsSummary& summary = m.summary;
    MetricRowList rows;
    rows.PushFmt("Frame rate", false, "{:.1f} fps", summary.display_fps);
    rows.PushFmt("Frame time", m.warn_frames, "{:.1f} ms", summary.avg_ms);
    const auto push_pos =
        [&](std::string_view label, float val, std::format_string<float> fmt) noexcept
    {
        if (val > 0.0F)
        {
            rows.PushFmt(label, false, fmt, +val);
        }
    };
    push_pos("1% low", summary.one_pct_low_fps, "{:.1f} fps");
    if (m.cpu_valid)
    {
        rows.PushFmt("CPU", false, "{:.0f}%", m.process_cpu_pct);
    }
    if (m.gpu_busy)
    {
        rows.PushFmt(m.gpu_busy->whole_device ? "GPU (system)" : "GPU", false, "{:.0f}%",
                     m.gpu_busy->percent);
    }
    push_pos("Game logic", summary.sim_avg_ms, "{:.1f} ms");
    push_pos("GPU submit", summary.gpu_avg_ms, "{:.1f} ms");
    push_pos("Memory", m.ram_used_mb, "{:.0f} MB");
    push_pos("Video memory", m.vram_used_mb, "~{:.0f} MB");
    AppendAudioAndStatusRows(rows, s);
    return rows;
}

struct HUDDrawCache
{
    float digit_fh = 0.0F, digit_w = 0.0F;
    bool digit_bold = false;
    std::tuple<float, float, float, float, float, float, float, unsigned, std::uint32_t, bool, bool,
               bool>
        metrics_key{};
    MetricRowList metrics_rows{};

    struct ToastFit
    {
        std::string src, fit;
        float f = 0.0F, max_w = 0.0F, w = 0.0F;
    };

    std::array<ToastFit, 8U> toasts{};
};

float TabularDigitWidth(const ui::Canvas& c, float fh, bool bold, HUDDrawCache* cache)
{
    if (cache != nullptr && cache->digit_fh == fh && cache->digit_bold == bold)
    {
        return cache->digit_w;
    }
    const float w = c.Measure("0", fh, bold).x;
    if (cache != nullptr)
    {
        cache->digit_fh = fh;
        cache->digit_bold = bold;
        cache->digit_w = w;
    }
    return w;
}

template <typename Fn>
float WalkTabularRuns(const ui::Canvas& c, std::string_view value, float fh, bool bold,
                      HUDDrawCache* cache, Fn&& on_run)
{
    const float digit_w = TabularDigitWidth(c, fh, bold, cache);
    float x = 0.0F;
    for (std::size_t i = 0U; i < value.size();)
    {
        if (value[i] >= '0' && value[i] <= '9')
        {
            on_run(value.substr(i++, 1U), x, digit_w, true);
            x += digit_w;
            continue;
        }
        const std::size_t start = i;
        while (i < value.size() && !(value[i] >= '0' && value[i] <= '9'))
        {
            ++i;
        }
        const std::string_view run = value.substr(start, i - start);
        const float w = c.Measure(run, fh, bold).x;
        on_run(run, x, w, false);
        x += w;
    }
    return x;
}

float MeasureHUDValueWidth(const ui::Canvas& c, std::string_view value, float fh, bool bold,
                           HUDDrawCache* cache = nullptr)
{
    return WalkTabularRuns(c, value, fh, bold, cache,
                           [](std::string_view, float, float, bool) noexcept {});
}

void DrawHUDText(const ui::Canvas& c, ui::Vec2 pos, float fh, ui::Color4 color,
                 std::string_view text, bool bold)
{
    c.Text(pos, fh, ui::Color(color), text, bold, true);
}

void DrawHUDTabularValue(const ui::Canvas& c, ui::Vec2 pos, float fh, ui::Color4 color,
                         std::string_view value, bool bold, HUDDrawCache* cache = nullptr)
{
    const ui::Color32 col = ui::Color(color);
    (void)WalkTabularRuns(c, value, fh, bold, cache,
                          [&](std::string_view run, float dx, float w, bool digit)
                          {
                              const float ox =
                                  digit ? std::max(0.0F, (w - c.Measure(run, fh, bold).x) * kHalf)
                                        : 0.0F;
                              c.Text({pos.x + dx + ox, pos.y}, fh, col, run, bold, true);
                          });
}

bool DrawDetailedHUD(const ui::Canvas& c, const HUDScene& s, const HUD& h, ui::Placer& placer,
                     ui::Anchor anchor, float margin, std::span<const Rect> avoid)
{
    const RuntimeMetrics& m = *s.metrics;
    auto* cache = static_cast<HUDDrawCache*>(s.cache);
    const auto key =
        std::tuple{m.summary.display_fps, m.summary.avg_ms, m.summary.one_pct_low_fps,
                   m.process_cpu_pct,     m.ram_used_mb,    m.vram_used_mb,
                   m.rewind_seconds,      s.ff_speed,       m.audio.underruns + m.audio.overflows,
                   s.fast_forward,        m.warn_frames,    m.warn_rewind};
    MetricRowList local_rows{};
    MetricRowList& rows = cache != nullptr ? cache->metrics_rows : local_rows;
    if (cache == nullptr || rows.empty() || key != cache->metrics_key)
    {
        rows = BuildMetricRows(s);
        if (cache != nullptr)
        {
            cache->metrics_key = key;
        }
    }
    const float line = h.fh * kMetricLineEm;
    float label_width = 0.0F;
    float value_width = 0.0F;
    for (MetricRow& row : rows.View())
    {
        row.label_width = c.Measure(row.label, h.fh, false).x;
        row.value_width = MeasureHUDValueWidth(c, row.Value(), h.fh, false, cache);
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
    for (const MetricRow& row : rows.View())
    {
        const float value_x = right - row.value_width;
        DrawHUDText(c, {left, y + text_off_y}, h.fh, kHUDLabel, row.label, false);
        DrawHUDTabularValue(c, {value_x, y + text_off_y}, h.fh, row.warn ? kWarn : ui::kTextPrimary,
                            row.Value(), false, cache);
        c.Note(ui::ProbeKind::Label, row.label, {left, y, left + row.label_width, y + line});
        c.Note(ui::ProbeKind::Value, row.label, {value_x, y, right, y + line});
        y += line;
    }
    return true;
}

void DrawSimpleHUD(const ui::Canvas& c, const HUDScene& s, const HUD& h, ui::Placer& placer,
                   ui::Anchor anchor, float margin, std::span<const Rect> avoid)
{
    auto* cache = static_cast<HUDDrawCache*>(s.cache);
    const RuntimeMetrics& m = *s.metrics;
    std::array<char, 96> fps_buf{};
    const std::string_view fps =
        !s.fast_forward
            ? FormatInto(fps_buf, "{:.0f} fps  {:.1f} ms", m.summary.display_fps, m.summary.avg_ms)
        : (s.ff_speed == kUncappedFastForwardSpeed)
            ? FormatInto(fps_buf, "{:.0f} fps  {:.1f} ms  Max", m.summary.display_fps,
                         m.summary.avg_ms)
            : FormatInto(fps_buf, "{:.0f} fps  {:.1f} ms  {}x", m.summary.display_fps,
                         m.summary.avg_ms, s.ff_speed);
    constexpr std::string_view kAudioWarning = "! Audio";
    const float fps_width = MeasureHUDValueWidth(c, fps, h.fh, true, cache);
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
    DrawHUDTabularValue(c, {x, y}, h.fh, ui::kTextPrimary, fps, true, cache);
    c.Note(ui::ProbeKind::Value, fps, {x, y, x + fps_width, y + h.fh});
    if (m.warn_audio)
    {
        const float alert_x = x + fps_width + alert_gap;
        DrawHUDText(c, {alert_x, y}, h.fh, kWarn, kAudioWarning, true);
        c.Note(ui::ProbeKind::Label, kAudioWarning, {alert_x, y, r.x1 - h.pad, y + h.fh});
    }
}

float Fade(const OsdToast& t) noexcept
{
    const float out = core::math::Clamp(t.remaining_sec / kToastFadeSec, 0.0F, 1.0F);
    const float in =
        core::math::Clamp((t.total_sec - t.remaining_sec) / (kToastFadeSec * kHalf), 0.0F, 1.0F);
    return std::min(in, out);
}

void DrawToastSection(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f,
                      float pad, float margin)
{
    struct Line
    {
        std::string_view text;
        float text_w;
        ui::Color4 accent;
        float alpha;
    };

    constexpr std::size_t kMaxToastLines = 8U;
    auto* cache = static_cast<HUDDrawCache*>(s.cache);
    std::array<HUDDrawCache::ToastFit, kMaxToastLines> local_fits{};
    auto& fits = cache != nullptr ? cache->toasts : local_fits;
    std::array<Line, kMaxToastLines> lines{};
    std::size_t line_count = 0U;
    float w = 0.0F, total_h = 0.0F;
    const float max_w = (c.Frame().Safe().W() * kHalf) - (pad * kDouble);
    const float row_h = (f * kLineBoxEm) + (pad * kDouble);
    for (const OsdToast& t : s.toasts)
    {
        if (line_count >= kMaxToastLines)
        {
            break;
        }
        if (const float a = Fade(t); a > 0.0F)
        {
            HUDDrawCache::ToastFit& slot = fits[line_count];
            if (slot.src != t.text || slot.f != f || slot.max_w != max_w)
            {
                slot.src = t.text;
                slot.f = f;
                slot.max_w = max_w;
                slot.fit = c.Fit(t.text, f, max_w);
                slot.w = c.Measure(slot.fit, f).x;
            }
            w = std::max(w, slot.w + (pad * kDouble));
            total_h += row_h + (pad * kHalf);
            lines[line_count++] = {slot.fit, slot.w, t.accent, a};
        }
    }
    if (line_count == 0U)
    {
        return;
    }
    const Rect r =
        placer.Place(ui::Anchor::BottomLeft, {w, std::max(0.0F, total_h - (pad * kHalf))}, margin);
    if (r.Empty())
    {
        return;
    }
    const ui::UITheme& ui_theme = ResolveTheme(s);
    c.Note(ui::ProbeKind::Region, "toasts", r);
    float y = r.y1;
    for (const Line& line : std::views::reverse(std::span(lines.data(), line_count)))
    {
        const Rect box{r.x0, y - row_h, r.x0 + line.text_w + (pad * kDouble), y};
        DrawHUDChrome(c, box, ui_theme, ui_theme.rail, line.alpha * kToastBgAlpha, 0.0F,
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
        const float u = core::math::Clamp((in.mouse_pos.x - track.x0) / track.W(), 0.0F, 1.0F);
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
                     const ui::InputState& in, const ui::UITheme& ui_theme)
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
                        const ui::InputState& in, const ui::UITheme& ui_theme)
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

void DrawRewindBar(const ui::Canvas& c, const HUDScene& s, const Rect& r, float f, float pad)
{
    RewindBarViewData& d = *s.rewind;
    const ui::UITheme& ui_theme = ResolveTheme(s);
    ui::DrawThemedPanel(c, r, ui_theme, kRewindBgAlpha, f * kCardRadiusEm);
    c.Note(ui::ProbeKind::Region, "rewind", r);
    c.Text({r.x0 + pad, r.y0 + pad}, f, ui::Color(ui_theme.accent), "Rewind", true);
    c.Note(ui::ProbeKind::Label, "rewind-title",
           {r.x0 + pad, r.y0 + pad, r.x0 + pad + c.Measure("Rewind", f, true).x, r.y0 + pad + f});
    std::array<char, 64> meta_buf{};
    const auto meta =
        FormatInto(meta_buf, "{:.1f} / {:.1f} s", d.offset_seconds, d.buffered_seconds);
    const float mw = c.Measure(meta, f).x;
    c.Text({r.x1 - pad - mw, r.y0 + pad}, f, ui::Color(ui_theme.text_primary), meta);
    c.Note(ui::ProbeKind::Value, "rewind-meta",
           {r.x1 - pad - mw, r.y0 + pad, r.x1 - pad, r.y0 + pad + f});
    const float ty = r.y0 + pad + (f * kRewindTrackYEm);
    const float inset = pad + f * kRewindTrackHEm * kRewindThumbScale;
    const Rect track{r.x0 + inset, ty, r.x1 - inset, ty + (f * kRewindTrackHEm)};
    const ui::InputState in = c.Input();
    DrawRewindTrack(c, d, track, f, in, ui_theme);
    const float by = track.y1 + f;
    const float bx = DrawRewindButtons(c, d, r.x0 + pad, by, f, in, ui_theme);
    ui::DrawHints(c, {bx + f, by, r.x1 - pad, by + (f * kDouble)}, f * kHintFontEm,
                  ui::kRewindHints, *s.bindings, s.device, true, &ui_theme);
}

void DrawPauseBanner(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f, float pad,
                     float margin)
{
    const ui::UITheme& ui_theme = ResolveTheme(s);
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
    DrawHUDChrome(c, r, ui_theme, ui_theme.rail, kBannerBgAlpha, 1.0F, f * kHalf);
    const float ly = r.y0 + ((r.H() - lsz.y) * kHalf);
    ui::DrawUIText(c, {r.x0 + pad, ly}, f, ui_theme.accent, 1.0F, "PAUSED", ui_theme, true);
    c.Note(ui::ProbeKind::Region, "banner", r);
    c.Note(ui::ProbeKind::Label, "paused", {r.x0 + pad, ly, r.x0 + pad + lsz.x, ly + lsz.y});
    ui::DrawHints(c, {r.x0 + pad + lsz.x + f, r.y0, r.x1 - pad, r.y1}, f * kHintFontEm,
                  ui::kPauseHints, *s.bindings, s.device, true, &ui_theme);
}

void DrawMetricsHUD(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float margin)
{
    const ui::UIFrame& fr = c.Frame();
    const ui::UITheme& ui_theme = ResolveTheme(s);
    const float aspect =
        fr.game.H() > 0.0F ? (fr.game.W() / fr.game.H()) : runtime::kReferenceAspect4x3;
    const runtime::ResolvedHUDLayout hud_layout = ui::ResolveActiveHUDLayout(aspect);
    const float effective_margin =
        std::max(margin, std::max(fr.game.W() * hud_layout.safe_inset_x,
                                  fr.game.H() * hud_layout.safe_inset_y));
    const float fh = std::max(c.Px(kMetricsFontPx), kHUDMinFontPx * fr.dpi);
    const HUD h{fh, BoxInset(c, ui_theme) + (fh * kHUDPadEm),
                core::math::Clamp(static_cast<float>(s.opacity) / kOpacityScale, 0.0F, 1.0F),
                &ui_theme};
    const ui::Anchor anchor =
        kHUDCorners[static_cast<std::size_t>(core::math::Clamp(s.corner, 0, 3))];
    const float zone_y = fr.game.y0 + (fr.game.H() * kGameAvoidTopFrac);
    const std::array<Rect, 1> zone = {Rect{fr.game.x0, zone_y, fr.game.x1, fr.game.y1}};
    const std::span<const Rect> avoid =
        s.corner >= 2 && !fr.game.Empty() ? std::span<const Rect>(zone) : std::span<const Rect>();
    if (s.level > kMetricsHUDSimple &&
        DrawDetailedHUD(c, s, h, placer, anchor, effective_margin, avoid))
    {
        return;
    }
    DrawSimpleHUD(c, s, h, placer, anchor, effective_margin, avoid);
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
    const ui::Color32 ink = pressed ? ui::Color(kHUDBg) : icon.color;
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

void DrawInputDisplay(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float margin)
{
    constexpr float kInputUnitPx = 16.0F;
    constexpr float kInputMinUnitPx = 13.0F;
    constexpr float kInputPad = 0.42F;
    constexpr float kInputRadius = 0.3F;
    constexpr float kInputHeight = 3.8F;
    const ui::UITheme& ui_theme = ResolveTheme(s);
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
    DrawHUDBox(c, r, ui_theme, kInputBgAlpha, unit * kInputRadius);
    c.Note(ui::ProbeKind::Region, "input", r);
    const ui::Vec2 origin(r.x0 + pad, r.y0 + pad);
    for (const PadChipSpec& spec : PadInputChips())
    {
        DrawPadTile(c, spec, origin, unit, (s.pad_mask & spec.bit) != 0U);
    }
}

void DrawInfoPanel(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f, float pad,
                   float margin)
{
    const ui::UITheme& ui_theme = ResolveTheme(s);
    const std::span<const char[runtime::kInfoPanelLineBytes]> lines(s.info_panel->lines,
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
    DrawHUDBox(c, r, ui_theme, kInputBgAlpha, pad);
    float y = r.y0 + pad;
    for (const std::string& line : fitted)
    {
        ui::DrawUIText(c, {r.x0 + pad, y}, f, ui::kTextPrimary, 1.0F, line, ui_theme, true, true);
        c.Note(ui::ProbeKind::Label, line, {r.x0 + pad, y, r.x1 - pad, y + f});
        y += line_h;
    }
}

constexpr float kTouchPressedAlpha = 0.94F;
constexpr float kTouchBorderAlpha = 0.44F;
constexpr float kTouchFaceRimAlpha = 0.64F;
constexpr float kTouchBorderPx = 1.25F;
constexpr float kTouchFaceRimPx = 1.4F;
constexpr float kTouchLinePx = 1.5F;
constexpr float kTouchChevStrokePx = 1.65F;
constexpr float kTouchIconStrokeMinPx = 1.5F;
constexpr float kTouchFaceStrokeMinPx = 1.85F;
constexpr float kTouchFaceStrokeFrac = 0.068F;
constexpr float kTouchFaceSymbolFrac = 0.46F;
constexpr float kTouchFaceSquareScale = 0.80F;
constexpr float kTouchFaceCrossScale = 0.76F;
constexpr float kTouchFaceCircleScale = 0.92F;
constexpr float kTouchFaceTriYShift = 0.12F;
constexpr float kTouchFaceSquareRound = 0.10F;
constexpr float kTouchTriHalfBaseScale = 0.8660254F;
constexpr float kTouchTriBaseYScale = 0.5F;
constexpr float kTouchShoulderFontFrac = 0.46F;
constexpr float kTouchSystemFontFrac = 0.44F;
constexpr float kTouchDPadArmFrac = 0.29F;
constexpr float kTouchDPadArmGapFrac = 0.015F;
constexpr float kTouchDPadInsetFrac = 0.10F;
constexpr float kTouchDPadArmRoundFrac = 0.30F;
constexpr float kTouchDPadPivotScale = 0.78F;
constexpr float kTouchDPadArmGlowPadPx = 2.5F;
constexpr float kTouchDPadArmGlowAlpha = 0.28F;
constexpr float kTouchDPadArmIdleAlpha = 0.54F;
constexpr float kTouchDPadPivotAlpha = 0.82F;
constexpr float kTouchDPadPivotRimAlpha = 0.32F;
constexpr float kTouchShadowOffsetPx = 1.5F;
constexpr float kTouchShadowAlpha = 0.28F;
constexpr float kTouchHighlightAlpha = 0.24F;
constexpr float kTouchFaceHaloScale = 1.18F;
constexpr float kTouchFaceHaloAlpha = 0.28F;
constexpr float kTouchFacePressFillAlpha = 0.36F;
constexpr float kTouchStickTravelFrac = 0.44F;
constexpr float kTouchStickPuckFrac = 0.38F;
constexpr float kTouchStickHaloScale = 1.18F;
constexpr float kTouchStickCapFrac = 0.28F;
constexpr float kTouchStickTickInnerFrac = 0.72F;
constexpr float kTouchStickTickOuterFrac = 0.86F;
constexpr float kTouchChevSpanFrac = 0.21F;
constexpr float kTouchChevDepthFrac = 0.12F;
constexpr float kTouchChevDistFrac = 0.62F;
constexpr float kTouchIdleChevAlpha = 0.78F;
constexpr float kTouchLitBorderAlpha = 0.92F;
constexpr float kTouchActiveBoost = 1.25F;
constexpr float kTouchInkBoost = 1.32F;
constexpr float kTouchWordShadowOffsetPx = 1.25F;
constexpr float kTouchMinVisibleAlpha = 0.01F;
constexpr float kTouchUtilityFadeFloor = 0.0F;
constexpr float kTouchDockPadXFrac = 0.18F;
constexpr float kTouchDockPadYFrac = 0.14F;
constexpr float kTouchDockGlassAlpha = 0.76F;
constexpr float kTouchDockRimAlpha = 0.36F;
constexpr float kTouchDockDividerFrac = 0.52F;
constexpr float kTouchDockDividerAlpha = 0.22F;
constexpr float kTouchDockDividerPx = 1.0F;
constexpr float kTouchDockPressFillAlpha = 0.26F;
constexpr float kTouchDockPressInsetPx = 1.5F;
constexpr float kTouchDockIconScale = 0.26F;
constexpr float kTouchHamburgerWScale = 1.15F;
constexpr float kTouchHamburgerStepScale = 0.68F;
constexpr float kTouchEyeWScale = 1.24F;
constexpr float kTouchEyeHScale = 0.58F;
constexpr float kTouchEyePupilScale = 0.24F;
constexpr float kTouchEyeSlashScale = 0.88F;
constexpr float kTouchWheelRingScale = 0.92F;
constexpr float kTouchWheelInnerScale = 0.48F;
constexpr float kTouchWheelDotScale = 0.18F;
constexpr float kTouchDockSmallStrokeMinPx = 1.25F;
constexpr float kTouchFfSpanFrac = 0.16F;
constexpr float kTouchFfDepthFrac = 0.15F;
constexpr float kTouchFfShiftFrac = 0.12F;
constexpr float kTouchPillGlassAlpha = 0.80F;
constexpr float kTouchFaceGlassAlpha = 0.82F;
constexpr float kTouchDPadGlassAlpha = 0.74F;

constexpr ui::Color4 kTouchGlassBg{0.055F, 0.068F, 0.095F, 1.0F};
constexpr ui::Color4 kTouchGlassPressed{0.125F, 0.158F, 0.220F, 1.0F};
constexpr ui::Color4 kTouchGlassRim{0.82F, 0.87F, 0.96F, 1.0F};
constexpr ui::Color4 kTouchGlassArm{0.14F, 0.175F, 0.235F, 1.0F};
constexpr ui::Color4 kTouchGlassPivot{0.035F, 0.045F, 0.065F, 1.0F};
constexpr ui::Color4 kTouchShadowCol{0.0F, 0.0F, 0.0F, 1.0F};
constexpr ui::Color4 kTouchSymInk{0.96F, 0.98F, 1.0F, 1.0F};
constexpr ui::Color4 kTouchPsTriangle{0.28F, 0.88F, 0.64F, 1.0F};
constexpr ui::Color4 kTouchPsCircle{0.96F, 0.38F, 0.40F, 1.0F};
constexpr ui::Color4 kTouchPsCross{0.40F, 0.71F, 0.98F, 1.0F};
constexpr ui::Color4 kTouchPsSquare{0.95F, 0.50F, 0.80F, 1.0F};

[[nodiscard]] std::string_view TouchControlName(platform::input::TouchControl control) noexcept
{
    static constexpr std::array<std::string_view, platform::input::kTouchControlCount> kNames = {
        "touch_l2",     "touch_l1",    "touch_r1",   "touch_r2",     "touch_menu",
        "touch_toggle", "touch_wheel", "touch_dpad", "touch_tri",    "touch_sq",
        "touch_cir",    "touch_x",     "touch_fast", "touch_select", "touch_start",
    };
    return kNames[static_cast<std::size_t>(control)];
}

[[nodiscard]] std::string_view TouchControlLabel(platform::input::TouchControl control,
                                                 bool shown) noexcept
{
    using platform::input::TouchControl;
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

[[nodiscard]] bool IsTouchFaceControl(platform::input::TouchControl control) noexcept
{
    using platform::input::TouchControl;
    return control == TouchControl::Triangle || control == TouchControl::Square ||
           control == TouchControl::Circle || control == TouchControl::Cross;
}

[[nodiscard]] bool IsTouchDockControl(platform::input::TouchControl control) noexcept
{
    using platform::input::TouchControl;
    return control == TouchControl::Menu || control == TouchControl::Toggle ||
           control == TouchControl::Wheel;
}

[[nodiscard]] bool IsTouchShoulderControl(platform::input::TouchControl control) noexcept
{
    using platform::input::TouchControl;
    return control == TouchControl::L2 || control == TouchControl::L1 ||
           control == TouchControl::R1 || control == TouchControl::R2;
}

[[nodiscard]] ui::Color4 FaceButtonColor(platform::input::TouchControl control) noexcept
{
    using platform::input::TouchControl;
    switch (control)
    {
    case TouchControl::Triangle:
        return kTouchPsTriangle;
    case TouchControl::Circle:
        return kTouchPsCircle;
    case TouchControl::Square:
        return kTouchPsSquare;
    default:
        return kTouchPsCross;
    }
}

void DrawDPadChevron(const ui::Canvas& c, ui::Vec2 tip, ui::Vec2 left, ui::Vec2 right,
                     ui::Color32 col)
{
    c.Line(left, tip, col, kTouchChevStrokePx);
    c.Line(right, tip, col, kTouchChevStrokePx);
}

void DrawAnalogStickWell(const ui::Canvas& c, const platform::input::TouchPadController& pad,
                         ui::Vec2 center, float radius, bool pressed, float opacity)
{
    const float tick_inner = radius * kTouchStickTickInnerFrac;
    const float tick_outer = radius * kTouchStickTickOuterFrac;
    const ui::Color32 tick_col = ui::Color(kTouchGlassRim, kTouchBorderAlpha * opacity);
    c.Line({center.x, center.y - tick_outer}, {center.x, center.y - tick_inner}, tick_col,
           kTouchLinePx);
    c.Line({center.x, center.y + tick_inner}, {center.x, center.y + tick_outer}, tick_col,
           kTouchLinePx);
    c.Line({center.x - tick_outer, center.y}, {center.x - tick_inner, center.y}, tick_col,
           kTouchLinePx);
    c.Line({center.x + tick_inner, center.y}, {center.x + tick_outer, center.y}, tick_col,
           kTouchLinePx);

    const core::math::Vec2 stick = pad.StickOffset();
    const float travel = radius * kTouchStickTravelFrac;
    const ui::Vec2 puck_c{center.x + (stick.x * travel), center.y + (stick.y * travel)};
    const float puck_r = radius * kTouchStickPuckFrac;
    const Rect puck_box{puck_c.x - puck_r, puck_c.y - puck_r, puck_c.x + puck_r, puck_c.y + puck_r};
    if (pressed)
    {
        c.CircleFilled(puck_c, puck_r * kTouchStickHaloScale,
                       ui::Color(ui::kAccent, kTouchHighlightAlpha * opacity));
    }
    c.CircleFilled({puck_c.x, puck_c.y + kTouchShadowOffsetPx}, puck_r,
                   ui::Color(kTouchShadowCol, kTouchShadowAlpha * opacity));
    c.CircleFilled(puck_c, puck_r,
                   ui::Color(pressed ? kTouchGlassPressed : kTouchGlassArm,
                             std::min(1.0F, opacity * kTouchActiveBoost)));
    c.Border(puck_box,
             ui::Color(pressed ? ui::kAccent : kTouchGlassRim,
                       (pressed ? kTouchLitBorderAlpha : kTouchBorderAlpha) * opacity),
             kTouchBorderPx, puck_r);
    c.CircleFilled(puck_c, puck_r * kTouchStickCapFrac,
                   ui::Color(pressed ? ui::kAccent : kTouchGlassRim, opacity));
}

void DrawDPadChevrons(const ui::Canvas& c, ui::Vec2 center, float arm, float radius, bool up,
                      bool down, bool left, bool right, float opacity)
{
    const ui::Color32 idle_chev = ui::Color(kTouchGlassRim, kTouchIdleChevAlpha * opacity);
    const ui::Color32 hi_chev = ui::Color(kTouchSymInk, std::min(1.0F, opacity * kTouchInkBoost));
    const float span = arm * kTouchChevSpanFrac;
    const float depth = arm * kTouchChevDepthFrac;
    const float dist = radius * kTouchChevDistFrac;
    DrawDPadChevron(c, {center.x, center.y - dist - depth},
                    {center.x - span, center.y - dist + depth},
                    {center.x + span, center.y - dist + depth}, up ? hi_chev : idle_chev);
    DrawDPadChevron(c, {center.x, center.y + dist + depth},
                    {center.x - span, center.y + dist - depth},
                    {center.x + span, center.y + dist - depth}, down ? hi_chev : idle_chev);
    DrawDPadChevron(c, {center.x - dist - depth, center.y},
                    {center.x - dist + depth, center.y - span},
                    {center.x - dist + depth, center.y + span}, left ? hi_chev : idle_chev);
    DrawDPadChevron(c, {center.x + dist + depth, center.y},
                    {center.x + dist - depth, center.y - span},
                    {center.x + dist - depth, center.y + span}, right ? hi_chev : idle_chev);
}

void DrawDPadArmSegment(const ui::Canvas& c, const Rect& seg, float round, bool active,
                        float opacity)
{
    if (active)
    {
        const Rect glow{seg.x0 - kTouchDPadArmGlowPadPx, seg.y0 - kTouchDPadArmGlowPadPx,
                        seg.x1 + kTouchDPadArmGlowPadPx, seg.y1 + kTouchDPadArmGlowPadPx};
        c.Fill(glow, ui::Color(ui::kAccent, kTouchDPadArmGlowAlpha * opacity),
               round + kTouchDPadArmGlowPadPx);
        c.Fill(seg, ui::Color(ui::kAccent, kTouchPressedAlpha * opacity), round);
        return;
    }
    c.Fill(seg, ui::Color(kTouchGlassArm, kTouchDPadArmIdleAlpha * opacity), round);
    c.Border(seg, ui::Color(kTouchGlassRim, kTouchDPadPivotRimAlpha * opacity), kTouchBorderPx,
             round);
}

void DrawDPadCrossArms(const ui::Canvas& c, const Rect& r,
                       const platform::input::TouchPadController& pad, ui::Vec2 center,
                       float radius, float opacity)
{
    const float arm = r.W() * kTouchDPadArmFrac;
    const float half_arm = arm * kHalf;
    const float inner = half_arm + (r.W() * kTouchDPadArmGapFrac);
    const float inset = r.W() * kTouchDPadInsetFrac;
    const float round = arm * kTouchDPadArmRoundFrac;
    const auto& btns = pad.State().buttons;
    const bool up = btns[static_cast<std::size_t>(PadToken::DpadUp)];
    const bool down = btns[static_cast<std::size_t>(PadToken::DpadDown)];
    const bool left = btns[static_cast<std::size_t>(PadToken::DpadLeft)];
    const bool right = btns[static_cast<std::size_t>(PadToken::DpadRight)];

    // Four separate cardinal arms guarantee zero double-blended overlap at the center.
    DrawDPadArmSegment(c,
                       {center.x - half_arm, r.y0 + inset, center.x + half_arm, center.y - inner},
                       round, up, opacity);
    DrawDPadArmSegment(c,
                       {center.x - half_arm, center.y + inner, center.x + half_arm, r.y1 - inset},
                       round, down, opacity);
    DrawDPadArmSegment(c,
                       {r.x0 + inset, center.y - half_arm, center.x - inner, center.y + half_arm},
                       round, left, opacity);
    DrawDPadArmSegment(c,
                       {center.x + inner, center.y - half_arm, r.x1 - inset, center.y + half_arm},
                       round, right, opacity);

    const float pivot_r = half_arm * kTouchDPadPivotScale;
    const Rect pivot_box{center.x - pivot_r, center.y - pivot_r, center.x + pivot_r,
                         center.y + pivot_r};
    c.CircleFilled(center, pivot_r, ui::Color(kTouchGlassPivot, kTouchDPadPivotAlpha * opacity));
    c.Border(pivot_box, ui::Color(kTouchGlassRim, kTouchDPadPivotRimAlpha * opacity),
             kTouchBorderPx, pivot_r);
    DrawDPadChevrons(c, center, arm, radius, up, down, left, right, opacity);
}

void DrawTouchDPad(const ui::Canvas& c, const Rect& r,
                   const platform::input::TouchPadController& pad, bool pressed, float opacity)
{
    const float radius = r.W() * kHalf;
    const ui::Vec2 center = r.Centre();
    const ui::Color4 shell = pressed ? kTouchGlassPressed : kTouchGlassBg;
    c.CircleFilled({center.x, center.y + kTouchShadowOffsetPx}, radius,
                   ui::Color(kTouchShadowCol, kTouchShadowAlpha * opacity));
    c.CircleFilled(
        center, radius,
        ui::Color(shell, (pressed ? kTouchPressedAlpha : kTouchDPadGlassAlpha) * opacity));
    c.Border(r,
             ui::Color(pressed ? ui::kAccent : kTouchGlassRim,
                       (pressed ? kTouchLitBorderAlpha : kTouchBorderAlpha) * opacity),
             kTouchBorderPx, radius);
    if (pad.StickMode() == platform::input::TouchStickMode::Analog)
    {
        DrawAnalogStickWell(c, pad, center, radius, pressed, opacity);
        return;
    }
    DrawDPadCrossArms(c, r, pad, center, radius, opacity);
}

void DrawPlayStationSymbol(const ui::Canvas& c, ui::Vec2 center, float sym_r, float stroke,
                           platform::input::TouchControl control, ui::Color32 col)
{
    using platform::input::TouchControl;
    if (control == TouchControl::Triangle)
    {
        const float y_off = sym_r * kTouchFaceTriYShift;
        const float half_base = sym_r * kTouchTriHalfBaseScale;
        const float base_y = center.y + (sym_r * kTouchTriBaseYScale) + y_off;
        const std::array<ui::Vec2, 3> pts = {
            ui::Vec2{center.x, center.y - sym_r + y_off},
            ui::Vec2{center.x + half_base, base_y},
            ui::Vec2{center.x - half_base, base_y},
        };
        c.Polyline(pts, col, stroke, true);
        return;
    }
    if (control == TouchControl::Circle)
    {
        const float r = sym_r * kTouchFaceCircleScale;
        c.Border({center.x - r, center.y - r, center.x + r, center.y + r}, col, stroke, r);
        return;
    }
    if (control == TouchControl::Square)
    {
        const float h = sym_r * kTouchFaceSquareScale;
        c.Border({center.x - h, center.y - h, center.x + h, center.y + h}, col, stroke,
                 sym_r * kTouchFaceSquareRound);
        return;
    }
    const float h = sym_r * kTouchFaceCrossScale;
    c.Line({center.x - h, center.y - h}, {center.x + h, center.y + h}, col, stroke);
    c.Line({center.x + h, center.y - h}, {center.x - h, center.y + h}, col, stroke);
}

[[nodiscard]] std::size_t TouchFaceSkinIndex(platform::input::TouchControl control) noexcept
{
    // Matches BakePsButtonsAndSymbols kPsPals = {UI_TEXT_HIGHLIGHT(Circle),
    // UI_TEXT_STATUS(Cross), UI_TEXT_TRIANGLE, UI_TEXT_SQUARE}.
    constexpr std::size_t kSkinSquareIdx = 3U;
    switch (control)
    {
    case platform::input::TouchControl::Circle:
        return 0U;
    case platform::input::TouchControl::Cross:
        return 1U;
    case platform::input::TouchControl::Triangle:
        return 2U;
    case platform::input::TouchControl::Square:
        return kSkinSquareIdx;
    default:
        return runtime::kSkinPsButtonCount;
    }
}

void DrawTouchFaceButton(const ui::Canvas& c, const Rect& r, platform::input::TouchControl control,
                         bool pressed, float opacity, const ui::UITheme& ui_theme)
{
    const ui::Color4 accent = FaceButtonColor(control);
    const ui::Vec2 center = r.Centre();
    const float diameter = std::min(r.W(), r.H());
    const float radius = diameter * kHalf;
    c.CircleFilled({center.x, center.y + kTouchShadowOffsetPx}, radius,
                   ui::Color(kTouchShadowCol, kTouchShadowAlpha * opacity));
    if (pressed)
    {
        c.CircleFilled(center, radius * kTouchFaceHaloScale,
                       ui::Color(accent, kTouchFaceHaloAlpha * opacity));
        c.CircleFilled(center, radius, ui::Color(accent, kTouchFacePressFillAlpha * opacity));
    }
    else
    {
        c.CircleFilled(center, radius, ui::Color(kTouchGlassBg, kTouchFaceGlassAlpha * opacity));
    }
    const ui::Color32 rim =
        ui::Color(accent, (pressed ? kTouchLitBorderAlpha : kTouchFaceRimAlpha) * opacity);
    c.Border(r, rim, kTouchFaceRimPx, radius);
    const std::size_t skin_idx = TouchFaceSkinIndex(control);
    if (ui_theme.HasSkin() && skin_idx < ui_theme.ps_buttons.size() &&
        ui_theme.ps_buttons[skin_idx].Valid())
    {
        const runtime::SkinUvRect& uv = ui_theme.ps_buttons[skin_idx];
        const float aspect =
            uv.height > 0 ? (static_cast<float>(uv.width) / static_cast<float>(uv.height)) : 1.0F;
        const float gh = diameter * kTouchFaceSymbolFrac * 1.15F;
        const float gw = gh * aspect;
        const ui::Color32 tint =
            ui::Color(ui::Color4{1.0F, 1.0F, 1.0F, 1.0F}, std::min(1.0F, opacity * kTouchInkBoost));
        c.Image(ui_theme.skin_tex,
                {center.x - (gw * kHalf), center.y - (gh * kHalf), center.x + (gw * kHalf),
                 center.y + (gh * kHalf)},
                {uv.u0, uv.v0}, {uv.u1, uv.v1}, tint);
        return;
    }
    const float sym_r = diameter * kTouchFaceSymbolFrac * kHalf;
    const float stroke = std::max(kTouchFaceStrokeMinPx, diameter * kTouchFaceStrokeFrac);
    const ui::Color32 ink =
        ui::Color(pressed ? kTouchSymInk : accent, std::min(1.0F, opacity * kTouchInkBoost));
    DrawPlayStationSymbol(c, center, sym_r, stroke, control, ink);
}

void DrawHamburgerIcon(const ui::Canvas& c, ui::Vec2 center, float span, float stroke,
                       ui::Color32 col)
{
    const float half_w = span * kTouchHamburgerWScale;
    const float step = span * kTouchHamburgerStepScale;
    c.Line({center.x - half_w, center.y - step}, {center.x + half_w, center.y - step}, col, stroke);
    c.Line({center.x - half_w, center.y}, {center.x + half_w, center.y}, col, stroke);
    c.Line({center.x - half_w, center.y + step}, {center.x + half_w, center.y + step}, col, stroke);
}

void DrawEyeIcon(const ui::Canvas& c, ui::Vec2 center, float span, float stroke, bool slashed,
                 ui::Color32 col)
{
    const float w = span * kTouchEyeWScale;
    const float h = span * kTouchEyeHScale;
    const std::array<ui::Vec2, 6> pts = {
        ui::Vec2{center.x - w, center.y},
        ui::Vec2{center.x - (w * kHalf), center.y - h},
        ui::Vec2{center.x + (w * kHalf), center.y - h},
        ui::Vec2{center.x + w, center.y},
        ui::Vec2{center.x + (w * kHalf), center.y + h},
        ui::Vec2{center.x - (w * kHalf), center.y + h},
    };
    c.Polyline(pts, col, stroke, true);
    c.CircleFilled(center, span * kTouchEyePupilScale, col);
    if (slashed)
    {
        const float s = span * kTouchEyeSlashScale;
        c.Line({center.x - s, center.y + s}, {center.x + s, center.y - s}, col, stroke);
    }
}

void DrawWheelIcon(const ui::Canvas& c, ui::Vec2 center, float span, float stroke, ui::Color32 col)
{
    const float ring = span * kTouchWheelRingScale;
    const float inner = span * kTouchWheelInnerScale;
    c.Border({center.x - ring, center.y - ring, center.x + ring, center.y + ring}, col, stroke,
             ring);
    c.CircleFilled(center, span * kTouchWheelDotScale, col);
    c.Line({center.x, center.y - ring}, {center.x, center.y - inner}, col, stroke);
    c.Line({center.x, center.y + inner}, {center.x, center.y + ring}, col, stroke);
    c.Line({center.x - ring, center.y}, {center.x - inner, center.y}, col, stroke);
    c.Line({center.x + inner, center.y}, {center.x + ring, center.y}, col, stroke);
}

void DrawFastForwardIcon(const ui::Canvas& c, const Rect& r, float stroke, ui::Color32 col)
{
    const ui::Vec2 center = r.Centre();
    const float h = r.H();
    const float span = h * kTouchFfSpanFrac;
    const float depth = h * kTouchFfDepthFrac;
    const float shift = h * kTouchFfShiftFrac;
    for (const float dir : {-1.0F, 1.0F})
    {
        const float tip_x = center.x + (dir * shift) + (span * kHalf);
        const float back_x = tip_x - span;
        c.Line({back_x, center.y - depth}, {tip_x, center.y}, col, stroke);
        c.Line({back_x, center.y + depth}, {tip_x, center.y}, col, stroke);
    }
}

void DrawTouchDockButton(const ui::Canvas& c, const Rect& r, platform::input::TouchControl control,
                         bool shown, bool pressed, float opacity)
{
    const float h = r.H();
    const float rounding = h * kHalf;
    if (pressed)
    {
        const Rect fill_r{r.x0 + kTouchDockPressInsetPx, r.y0 + kTouchDockPressInsetPx,
                          r.x1 - kTouchDockPressInsetPx, r.y1 - kTouchDockPressInsetPx};
        c.Fill(fill_r, ui::Color(ui::kAccent, kTouchDockPressFillAlpha * opacity), rounding);
    }
    const ui::Vec2 center = r.Centre();
    const float span = h * kTouchDockIconScale;
    const float stroke = std::max(kTouchDockSmallStrokeMinPx, h * kTouchFaceStrokeFrac);
    const ui::Color32 ink =
        ui::Color(pressed ? ui::kAccent : kTouchSymInk, std::min(1.0F, opacity * kTouchInkBoost));
    if (control == platform::input::TouchControl::Menu)
    {
        DrawHamburgerIcon(c, center, span, stroke, ink);
    }
    else if (control == platform::input::TouchControl::Toggle)
    {
        DrawEyeIcon(c, center, span, stroke, shown, ink);
    }
    else
    {
        DrawWheelIcon(c, center, span, stroke, ink);
    }
}

void DrawTouchCapsuleButton(const ui::Canvas& c, const Rect& r,
                            platform::input::TouchControl control, bool pressed, bool active_toggle,
                            float opacity)
{
    const float rounding = std::min(r.W(), r.H()) * kHalf;
    const Rect shadow_r{r.x0, r.y0 + kTouchWordShadowOffsetPx, r.x1,
                        r.y1 + kTouchWordShadowOffsetPx};
    c.Fill(shadow_r, ui::Color(kTouchShadowCol, kTouchShadowAlpha * opacity), rounding);
    const bool lit = pressed || active_toggle;
    const ui::Color4 bg = lit ? kTouchGlassPressed : kTouchGlassBg;
    const ui::Color4 edge = lit ? ui::kAccent : kTouchGlassRim;
    const float bg_alpha = (pressed ? kTouchPressedAlpha : kTouchPillGlassAlpha) * opacity;
    c.Fill(r, ui::Color(bg, bg_alpha), rounding);
    c.Border(r, ui::Color(edge, (lit ? kTouchLitBorderAlpha : kTouchBorderAlpha) * opacity),
             kTouchBorderPx, rounding);
    const ui::Color32 ink =
        ui::Color(lit ? ui::kAccent : kTouchSymInk, std::min(1.0F, opacity * kTouchInkBoost));
    if (control == platform::input::TouchControl::FastHold)
    {
        const float stroke = std::max(kTouchIconStrokeMinPx, r.H() * kTouchFaceStrokeFrac);
        DrawFastForwardIcon(c, r, stroke, ink);
        return;
    }
    const float font_frac =
        IsTouchShoulderControl(control) ? kTouchShoulderFontFrac : kTouchSystemFontFrac;
    const float font = r.H() * font_frac;
    const std::string_view label = TouchControlLabel(control, true);
    const ui::Vec2 sz = c.Measure(label, font, true);
    const ui::Vec2 center = r.Centre();
    c.Text({center.x - (sz.x * kHalf), center.y - (sz.y * kHalf)}, font, ink, label, true);
}

void DrawUtilityDockPlate(const ui::Canvas& c, const platform::input::TouchPadController& pad,
                          float opacity)
{
    if (opacity <= kTouchMinVisibleAlpha)
    {
        return;
    }
    constexpr std::size_t kTouchDockItemCount = 3U;
    constexpr std::array<platform::input::TouchControl, kTouchDockItemCount> kDock = {
        platform::input::TouchControl::Menu,
        platform::input::TouchControl::Toggle,
        platform::input::TouchControl::Wheel,
    };
    std::array<Rect, kTouchDockItemCount> visible{};
    std::size_t count = 0U;
    for (const auto ctrl : kDock)
    {
        if (pad.Visible(ctrl))
        {
            visible[count++] = pad.Layout().Rect(ctrl);
        }
    }
    if (count == 0U)
    {
        return;
    }
    Rect hull = visible[0];
    for (std::size_t i = 1U; i < count; ++i)
    {
        hull.x0 = std::min(hull.x0, visible[i].x0);
        hull.y0 = std::min(hull.y0, visible[i].y0);
        hull.x1 = std::max(hull.x1, visible[i].x1);
        hull.y1 = std::max(hull.y1, visible[i].y1);
    }
    const float pad_x = hull.H() * kTouchDockPadXFrac;
    const float pad_y = hull.H() * kTouchDockPadYFrac;
    const Rect plate{hull.x0 - pad_x, hull.y0 - pad_y, hull.x1 + pad_x, hull.y1 + pad_y};
    const float rounding = plate.H() * kHalf;
    c.Fill({plate.x0, plate.y0 + kTouchWordShadowOffsetPx, plate.x1,
            plate.y1 + kTouchWordShadowOffsetPx},
           ui::Color(kTouchShadowCol, kTouchShadowAlpha * opacity), rounding);
    c.Fill(plate, ui::Color(kTouchGlassBg, kTouchDockGlassAlpha * opacity), rounding);
    c.Border(plate, ui::Color(kTouchGlassRim, kTouchDockRimAlpha * opacity), kTouchBorderPx,
             rounding);
    const ui::Color32 sep_col = ui::Color(kTouchGlassRim, kTouchDockDividerAlpha * opacity);
    const float div_h = hull.H() * kTouchDockDividerFrac * kHalf;
    const float mid_y = hull.Centre().y;
    for (std::size_t i = 1U; i < count; ++i)
    {
        const float div_x = (visible[i - 1U].x1 + visible[i].x0) * kHalf;
        c.Line({div_x, mid_y - div_h}, {div_x, mid_y + div_h}, sep_col, kTouchDockDividerPx);
    }
}

void DrawSingleTouchControl(const ui::Canvas& c, const platform::input::TouchPadController& pad,
                            platform::input::TouchControl control, bool fast_forward_active,
                            float main_opacity, float utility_opacity, const ui::UITheme& ui_theme)
{
    using platform::input::TouchControl;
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
    else if (IsTouchFaceControl(control))
    {
        DrawTouchFaceButton(c, r, control, pressed, opacity, ui_theme);
    }
    else if (IsTouchDockControl(control))
    {
        DrawTouchDockButton(c, r, control, pad.Shown(), pressed, opacity);
    }
    else
    {
        DrawTouchCapsuleButton(c, r, control, pressed,
                               control == TouchControl::FastHold && fast_forward_active, opacity);
    }
}

void DrawTouchControls(const ui::Canvas& c, const platform::input::TouchPadController& pad,
                       bool fast_forward_active, const ui::UITheme& ui_theme)
{
    const float main_opacity = pad.EffectiveOpacity();
    const float idle_base = pad.BaseOpacity() * pad.IdleDimFactor();
    const float utility_opacity =
        pad.ExternalInputHidden() ? std::max(kTouchUtilityFadeFloor, main_opacity) : idle_base;
    DrawUtilityDockPlate(c, pad, utility_opacity);
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        const auto control = static_cast<platform::input::TouchControl>(i);
        if (pad.Visible(control))
        {
            DrawSingleTouchControl(c, pad, control, fast_forward_active, main_opacity,
                                   utility_opacity, ui_theme);
        }
    }
}

}

void DrawCardSaveBanner(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f,
                        float pad, float margin)
{
    const ui::UITheme& ui_theme = ResolveTheme(s);
    const float max_text_w =
        std::max(0.0F, c.Frame().Safe().W() - (margin * kDouble) - (pad * kDouble));
    std::string scratch;
    const std::string_view fitted =
        ui::FitUITextInto(scratch, c, s.card_save_status, f, max_text_w, ui_theme, true);
    const ui::Vec2 sz = ui::MeasureUIText(c, fitted, f, ui_theme, true);
    const Rect r = placer.Place(ui::Anchor::TopCenter,
                                {sz.x + (pad * kDouble), sz.y + (pad * kDouble)}, margin);
    if (r.Empty())
    {
        return;
    }
    DrawHUDBox(c, r, ui_theme, kInputBgAlpha, pad);
    ui::DrawUIText(c, {r.x0 + pad, r.y0 + pad}, f, ui_theme.accent, 1.0F, fitted, ui_theme, true,
                   true);
    c.Note(ui::ProbeKind::Label, "card-save-status",
           {r.x0 + pad, r.y0 + pad, r.x0 + pad + sz.x, r.y0 + pad + sz.y});
}

constexpr unsigned kByteMask = 0xFFU, kRedShift = 24U, kGreenShift = 16U, kBlueShift = 8U;
constexpr float kDevMapWidthPx = 168.0F, kDevMapHeightPx = 134.0F, kDevMapGridW = 100.0F,
                kDevMapGridH = 80.0F, kDevMapTitleEm = 1.15F, kDevMapPadBottomMul = 2.4F;
constexpr float kDevHUDBgAlpha = 0.88F, kDevHUDQuickAlpha = 0.84F, kDevHUDTitleScale = 0.85F,
                kDevHUDSubPadMul = 0.75F, kDevMapWellAlpha = 0.85F, kDevMapWellRadiusEm = 0.25F;
constexpr float kDevMapWingAlpha = 0.55F, kDevMapCorridorAlpha = 0.45F, kDevMapReturnRadius = 3.5F,
                kDevMapReturnRound = 1.5F, kDevMapModDotRadius = 2.6F,
                kDevMapStationDotRadius = 3.2F, kDevMapPlayerHalo = 5.0F, kDevMapPlayerDot = 3.0F,
                kDevMapPlayerHaloAlpha = 0.35F;
constexpr float kDevNameplatePadWMul = 2.5F, kDevNameplatePadHMul = 1.4F,
                kDevNameplateTwoLineEm = 2.25F, kDevNameplateOneLineEm = 1.15F,
                kDevNameplateBarInset = 3.0F, kDevNameplateBarRound = 1.5F,
                kDevNameplateTextPadMul = 0.7F, kDevQuickBarPadWMul = 2.4F,
                kDevQuickBarPadHMul = 1.2F, kDevQuickBarTextXMul = 1.2F,
                kDevQuickBarTextYMul = 0.6F;
constexpr std::uint32_t kDevDefaultWingRgba = 0x5FA8E0FFU;
constexpr ui::Color4 kDevMapWellColor{0.05F, 0.06F, 0.09F, kDevMapWellAlpha},
    kDevReturnBeaconColor{0.88F, 0.92F, 0.98F, 0.95F};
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

const char* DevRoomPhaseBadge(runtime::DevRoomPhase phase) noexcept
{
    switch (phase)
    {
    case runtime::DevRoomPhase::GrandHall:
        return "Grand Hall";
    case runtime::DevRoomPhase::SubRoom:
        return "SubRoom";
    case runtime::DevRoomPhase::BattlePreview:
        return "Battle Preview";
    case runtime::DevRoomPhase::Transitioning:
        return "Transitioning";
    case runtime::DevRoomPhase::Inactive:
        return "Dev Room";
    }
    return "Dev Room";
}

ui::Color4 DoorwayMarkerColor(const runtime::DevRoomHUDDoorway& dw) noexcept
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

void DrawDevRoomDoorwayMarkers(const ui::Canvas& c, const runtime::DevRoomHUDSnapshot& snap,
                               float ox, float oy, float sx, float sy)
{
    for (int i = 0; i < snap.doorway_count && i < runtime::kDevRoomMaxHUDDoorways; ++i)
    {
        const runtime::DevRoomHUDDoorway& dw = snap.doorways[i];
        const float dx = ox + (static_cast<float>(dw.x) * sx);
        const float dy = oy + (static_cast<float>(dw.y) * sy);
        c.Fill({dx - kDevMapDoorDiamond, dy - kDevMapDoorDiamond, dx + kDevMapDoorDiamond,
                dy + kDevMapDoorDiamond},
               ui::Color(DoorwayMarkerColor(dw)), 1.0F);
    }
}

void DrawDevRoomMinimapMarkers(const ui::Canvas& c, const runtime::DevRoomHUDSnapshot& snap,
                               float ox, float oy, float sx, float sy)
{
    const float rpx = ox + (static_cast<float>(snap.return_pad_x) * sx);
    const float rpy = oy + (static_cast<float>(snap.return_pad_y) * sy);
    c.Fill({rpx - kDevMapReturnRadius, rpy - kDevMapReturnRadius, rpx + kDevMapReturnRadius,
            rpy + kDevMapReturnRadius},
           ui::Color(kDevReturnBeaconColor), kDevMapReturnRound);
    DrawDevRoomDoorwayMarkers(c, snap, ox, oy, sx, sy);
    for (int i = 0; i < snap.station_count && i < runtime::kDevRoomMaxHUDStations; ++i)
    {
        const runtime::DevRoomHUDStation& st = snap.stations[i];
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

void DrawDevRoomMinimap(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f,
                        float pad, float margin)
{
    const runtime::DevRoomHUDSnapshot& snap = *s.dev_room_hud;
    const ui::UITheme& ui_theme = ResolveTheme(s);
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
    const bool in_sub_room = snap.phase == runtime::DevRoomPhase::SubRoom;
    const std::string_view map_title = in_sub_room ? "Room Map" : "Grand Hall Map";
    DrawHUDBox(c, box, ui_theme, kDevHUDBgAlpha, f * kCardRadiusEm);
    DrawHUDText(c, {box.x0 + pad, box.y0 + (pad * kDevHUDSubPadMul)}, f * kDevHUDTitleScale,
                ui::kTextPrimary, map_title, true);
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

template <std::size_t N>
std::string_view FormatNearbyPrompt(std::array<char, N>& buf,
                                    const runtime::DevRoomHUDSnapshot& snap,
                                    std::string_view key) noexcept
{
    if (snap.has_nearby_npc && snap.nearby_npc_name[0] != '\0')
    {
        return snap.nearby_npc_role[0] != '\0'
                   ? FormatInto(buf, "[{}] Talk to {}: {}", key, snap.nearby_npc_name,
                                snap.nearby_npc_role)
                   : FormatInto(buf, "[{}] Talk to {}", key, snap.nearby_npc_name);
    }
    return snap.nearby_label[0] == '\0'
               ? std::string_view{}
               : (snap.nearby_detail[0] != '\0'
                      ? FormatInto(buf, "{}  -  {}", snap.nearby_label, snap.nearby_detail)
                      : std::string_view(snap.nearby_label));
}

void DrawDevRoomNameplate(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f,
                          float pad, float margin)
{
    const runtime::DevRoomHUDSnapshot& snap = *s.dev_room_hud;
    const ui::UITheme& ui_theme = ResolveTheme(s);
    const std::string_view label =
        (snap.phase == runtime::DevRoomPhase::SubRoom && snap.room_name[0] != '\0')
            ? std::string_view(snap.room_name)
            : std::string_view(snap.wing_name);
    std::array<char, 192> title_buf{};
    std::array<char, 192> prompt_buf{};
    const std::string_view title =
        FormatInto(title_buf, "[{}] {}   ({}, {})", DevRoomPhaseBadge(snap.phase), label,
                   snap.player_x, snap.player_y);
    const std::string_view prompt = FormatNearbyPrompt(
        prompt_buf, snap,
        s.dev_room_interact_label.empty() ? "Interact" : s.dev_room_interact_label);
    const bool has_prompt = !prompt.empty();
    const float title_w = ui::MeasureUIText(c, title, f, ui_theme, true).x;
    const float prompt_w =
        has_prompt ? ui::MeasureUIText(c, prompt, f * kDevHUDTitleScale, ui_theme, false).x : 0.0F;
    const float box_w =
        std::max(title_w, prompt_w) + (pad * kDevNameplatePadWMul) + kToastAccentBarPx;
    const float box_h = (pad * kDevNameplatePadHMul) +
                        (f * (has_prompt ? kDevNameplateTwoLineEm : kDevNameplateOneLineEm));
    const Rect box = placer.Place(ui::Anchor::TopCenter, {box_w, box_h}, margin);
    if (box.Empty())
    {
        return;
    }
    DrawHUDBox(c, box, ui_theme, kDevHUDBgAlpha, f * kCardRadiusEm);
    const std::uint32_t wing_col = snap.wing_color != 0U ? snap.wing_color : kDevDefaultWingRgba;
    c.Fill({box.x0, box.y0 + kDevNameplateBarInset, box.x0 + kToastAccentBarPx,
            box.y1 - kDevNameplateBarInset},
           ui::Color(ColorFromRgba(wing_col, 1.0F)), kDevNameplateBarRound);
    const float tx = box.x0 + pad + kToastAccentBarPx;
    const float ty = box.y0 + (pad * kDevNameplateTextPadMul);
    ui::DrawUIText(c, {tx, ty}, f, ui_theme.text_primary, 1.0F, title, ui_theme, true);
    if (has_prompt)
    {
        ui::DrawUIText(c, {tx, ty + (f * kDevNameplateOneLineEm)}, f * kDevHUDTitleScale,
                       ui_theme.accent, 1.0F, prompt, ui_theme, false);
    }
    c.Note(ui::ProbeKind::Region, "dev-room-nameplate", box);
}

void DrawDevRoomQuickBar(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f,
                         float pad, float margin)
{
    const ui::UITheme& ui_theme = ResolveTheme(s);
    const std::string_view hint = s.dev_room_hud->phase == runtime::DevRoomPhase::GrandHall
                                      ? "1-9 Rooms    R Return    F9 Workbench"
                                      : "R Return    F9 Workbench";
    const float qf = f * kDevHUDTitleScale;
    const ui::Vec2 sz = ui::MeasureUIText(c, hint, qf, ui_theme, false);
    const Rect box = placer.Place(
        ui::Anchor::BottomCenter,
        {sz.x + (pad * kDevQuickBarPadWMul), sz.y + (pad * kDevQuickBarPadHMul)}, margin);
    if (box.Empty())
    {
        return;
    }
    DrawHUDBox(c, box, ui_theme, kDevHUDQuickAlpha, f * kSmallRadiusEm);
    ui::DrawUIText(
        c, {box.x0 + (pad * kDevQuickBarTextXMul), box.y0 + (pad * kDevQuickBarTextYMul)}, qf,
        ui_theme.HasGameStyle() ? ui_theme.text_secondary : kHUDLabel, 1.0F, hint, ui_theme, false);
    c.Note(ui::ProbeKind::Region, "dev-room-quickbar", box);
}

void DrawDevRoomHUD(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f, float pad,
                    float margin)
{
    if (s.dev_room_hud == nullptr || !s.dev_room_hud->in_dev_room)
    {
        return;
    }
    DrawDevRoomMinimap(c, s, placer, f, pad, margin);
    DrawDevRoomNameplate(c, s, placer, f, pad, margin);
    if (s.device == Device::Keyboard && (!s.touch_pad || !s.touch_pad->Shown()))
    {
        DrawDevRoomQuickBar(c, s, placer, f, pad, margin);
    }
}

namespace
{
void ExpandTouchTopBottomBounds(const platform::input::TouchPadController& pad,
                                const ui::Rect& safe, float& top_y, float& bottom_y) noexcept
{
    using Control = platform::input::TouchControl;
    constexpr std::array<Control, 7> kTopControls = {
        Control::L2,    Control::L1, Control::Menu, Control::Toggle,
        Control::Wheel, Control::R1, Control::R2,
    };
    constexpr std::array kBottomSystem{Control::FastHold, Control::Select, Control::Start};
    for (const auto ctrl : kTopControls)
    {
        const Rect& r = pad.Layout().Rect(ctrl);
        if (pad.Visible(ctrl) && r.Overlaps(safe))
        {
            top_y = std::max(top_y, r.y1);
        }
    }
    for (const auto ctrl : kBottomSystem)
    {
        const Rect& r = pad.Layout().Rect(ctrl);
        if (pad.Visible(ctrl) && r.Overlaps(safe))
        {
            bottom_y = std::min(bottom_y, r.y0);
        }
    }
}

void ExpandTouchSideBounds(const platform::input::TouchPadController& pad, const ui::Rect& safe,
                           float& left_x, float& right_x) noexcept
{
    using Control = platform::input::TouchControl;
    constexpr std::array kRightCluster{Control::Triangle, Control::Square, Control::Circle,
                                       Control::Cross};
    const Rect& dpad = pad.Layout().Rect(Control::DPad);
    if (pad.Visible(Control::DPad) && dpad.Overlaps(safe))
    {
        left_x = std::max(left_x, dpad.x1);
    }
    for (const auto ctrl : kRightCluster)
    {
        const Rect& r = pad.Layout().Rect(ctrl);
        if (pad.Visible(ctrl) && r.Overlaps(safe))
        {
            right_x = std::min(right_x, r.x0);
        }
    }
}
} // namespace

ui::Rect ComputeTouchSafePlayRect(const ui::Rect& safe,
                                  const platform::input::TouchPadController& pad) noexcept
{
    if (safe.Empty() || pad.EffectiveOpacity() <= kTouchMinVisibleAlpha)
    {
        return safe;
    }
    float top_y = safe.y0;
    float bottom_y = safe.y1;
    float left_x = safe.x0;
    float right_x = safe.x1;
    ExpandTouchTopBottomBounds(pad, safe, top_y, bottom_y);
    ExpandTouchSideBounds(pad, safe, left_x, right_x);
    if (left_x >= right_x)
    {
        left_x = safe.x0;
        right_x = safe.x1;
    }
    if (top_y >= bottom_y)
    {
        return safe;
    }
    return {left_x, top_y, right_x, bottom_y};
}

runtime::ResolvedHUDLayout ResolveActiveHUDLayout(float aspect) noexcept
{
    if (const auto active = runtime::ActiveWidescreenHUDLayout())
    {
        return active->ResolveForAspect(aspect);
    }
    static const runtime::WidescreenHUDLayout s_default =
        runtime::WidescreenHUDLayout::MakeDefault();
    return s_default.ResolveForAspect(aspect);
}

namespace
{
void DrawDragonTierBadge(const ui::Canvas& c, const HUDScene& s, ui::Placer& placer, float f,
                         float margin)
{
    if (s.dragon_tier <= 0)
    {
        return;
    }
    const int tier = core::math::Clamp(s.dragon_tier, 1, scaling::kWorldTierMax);
    const ui::Color4 tint = (tier >= 20)   ? ui::Color4{0.62F, 0.94F, 1.00F, 1.0F}
                            : (tier >= 15) ? ui::Color4{0.78F, 0.56F, 1.00F, 1.0F}
                            : (tier >= 10) ? ui::Color4{0.96F, 0.42F, 0.34F, 1.0F}
                            : (tier >= 5)  ? ui::Color4{0.95F, 0.78F, 0.36F, 1.0F}
                                           : ui::Color4{0.80F, 0.62F, 0.42F, 1.0F};
    const scaling::WorldTierProfile wt = scaling::EvalWorldTierProfile(
        tier, 1, scaling::kMaxLevelRetail, &runtime::HostScalingConfig());
    const int drop_pct = wt.rate_bonus_pct;
    const int exp_pct = static_cast<int>(std::llround((wt.exp_mult - 1.0) * 100.0));
    const std::string_view roman = scaling::FormatDragonTierRoman(tier);
    std::array<char, 96> label_buf{};
    const std::string_view label =
        (s.dragon_tier_base >= 0 && tier != s.dragon_tier_base)
            ? FormatInto(label_buf, "DT {} ({:+d})  +{}% EXP  +{}% DROP", roman,
                         tier - s.dragon_tier_base, exp_pct, drop_pct)
            : FormatInto(label_buf, "DT {}  +{}% EXP  +{}% DROP", roman, exp_pct, drop_pct);
    constexpr float kDragonBadgeScale = 1.10F;
    const float bf = f * kHintFontEm, pad_x = bf * 0.85F, pad_y = bf * 0.48F;
    const ui::Vec2 tsz = c.Measure(label, bf, true);
    const float text_h = tsz.y > 0.0F ? tsz.y : bf, accent_w = c.Px(kToastAccentBarPx);
    const float box_w = std::ceil((accent_w + tsz.x + (pad_x * kDouble)) * kDragonBadgeScale),
                box_h = std::ceil((text_h + (pad_y * kDouble)) * kDragonBadgeScale);
    const Rect r = placer.Place(ui::Anchor::TopRight, {box_w, box_h}, margin);
    if (r.Empty())
    {
        return;
    }
    const float radius = bf * kSmallRadiusEm;
    const float pulse = core::math::Clamp(s.dragon_tier_pulse, 0.0F, 1.0F);
    DrawHUDChrome(c, r, ResolveTheme(s), kHUDBg, 0.88F, 0.90F, radius);
    if (pulse > 0.0F)
    {
        const Rect glow = {r.x0 - c.Px(2.0F), r.y0 - c.Px(2.0F), r.x1 + c.Px(2.0F),
                           r.y1 + c.Px(2.0F)};
        c.Fill(glow, ui::Color(tint, 0.16F * pulse), radius + c.Px(2.0F));
        c.Border(r, ui::Color(tint, 0.85F * pulse), c.Px(1.5F), radius);
    }
    const ui::Color4 bar_tint = pulse > 0.0F
                                    ? ui::Color4{tint.r + ((1.0F - tint.r) * (0.45F * pulse)),
                                                 tint.g + ((1.0F - tint.g) * (0.45F * pulse)),
                                                 tint.b + ((1.0F - tint.b) * (0.45F * pulse)), 1.0F}
                                    : tint;
    c.Fill({r.x0, r.y0, r.x0 + accent_w, r.y1}, ui::Color(bar_tint, 1.0F), 0.0F);
    const float content_x0 = r.x0 + accent_w,
                text_x = std::round(content_x0 + (((r.x1 - content_x0) - tsz.x) * kHalf)),
                text_y = std::round(r.y0 + ((r.H() - text_h) * kHalf));
    DrawHUDText(c, {text_x, text_y}, bf, tint, label, true);
    c.Note(ui::ProbeKind::Region, "dragon-tier-badge", r);
    c.Note(ui::ProbeKind::Label, "dragon-tier-badge",
           {text_x, text_y, text_x + tsz.x, text_y + text_h});
}

} // namespace

std::shared_ptr<void> MakeHUDDrawCache()
{
    return std::make_shared<HUDDrawCache>();
}

void DrawHUDScene(const ui::Canvas& c, const HUDScene& s)
{
    const ui::UIFrame& fr = c.Frame();
    const float margin = c.Px(kHUDMarginPx);
    const Rect client_safe = ui::ComputeClientSafeArea(fr, ui::IsHandheldViewport(fr));
    const Rect play_safe =
        s.touch_pad != nullptr ? ComputeTouchSafePlayRect(client_safe, *s.touch_pad) : client_safe;
    ui::Placer placer(play_safe, c.Px(kPlacerGapPx));
    const float f = c.Px(kBaseFontPx);
    const float pad = ResolveTheme(s).HasGameStyle() ? f * 1.4F : f * kBasePadEm;
    if (s.banner)
    {
        DrawPauseBanner(c, s, placer, f, pad, margin);
    }
    if (!s.card_save_status.empty())
    {
        DrawCardSaveBanner(c, s, placer, f, pad, margin);
    }
    DrawDragonTierBadge(c, s, placer, f, margin);
    if (s.rewind != nullptr && s.rewind->frame_count > 0U)
    {
        const float w =
            std::min(fr.Safe().W() - (margin * kDouble),
                     core::math::Clamp(fr.Safe().W() * kRewindWidthFrac, c.Px(kRewindMinWidthPx),
                                       c.Px(kRewindMaxWidthPx)));
        if (const Rect r = placer.Place(ui::Anchor::BottomCenter,
                                        {w, (pad * kDouble) + (f * kRewindHeightEm)}, margin);
            !r.Empty())
        {
            DrawRewindBar(c, s, r, f, pad);
        }
    }
    if (s.level > 0 && s.metrics != nullptr)
    {
        DrawMetricsHUD(c, s, placer, margin);
    }
    if (s.input_display && (!s.touch_pad || !s.touch_pad->Shown()))
    {
        DrawInputDisplay(c, s, placer, margin);
    }
    if (s.info_panel != nullptr && s.info_panel->line_count != 0U)
    {
        DrawInfoPanel(c, s, placer, f, pad, margin);
    }
    if (s.touch_pad != nullptr)
    {
        DrawTouchControls(c, *s.touch_pad, s.fast_forward, ResolveTheme(s));
    }
    DrawDevRoomHUD(c, s, placer, f, pad, margin);
    if (!s.toasts.empty())
    {
        DrawToastSection(c, s, placer, f, pad, margin);
    }
}

} // namespace ui
