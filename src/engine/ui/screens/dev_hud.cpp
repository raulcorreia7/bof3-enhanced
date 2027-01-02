#include "engine/ui/screens/dev_hud.h"

#include "engine/core/math/math.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kMarginPx = 10.0F;
constexpr float kFontBasePx = 11.5F;
constexpr float kFontMinPx = 10.0F;
constexpr float kPadEm = 0.58F;
constexpr float kLineEm = 1.32F;
constexpr float kRadiusEm = 0.35F;
constexpr float kPanelAlpha = 0.88F;
constexpr float kBorderFlatAlpha = 0.85F;
constexpr float kSparkBgAlpha = 0.92F;
constexpr float kSparkBarAlpha = 0.90F;
constexpr float kSparkBarRadiusPx = 2.0F;
constexpr float kSparkMinWidthPx = 2.0F;
constexpr float kSparkBarStepPx = 3.0F;
constexpr float kSparkMinFrac = 0.04F;
constexpr float kDotSpacingFactor = 2.2F;
constexpr float kFieldKeyFrac = 0.46F;
constexpr float kFieldKeyMaxFrac = 0.48F;
constexpr float kFieldKeyPadPx = 6.0F;
constexpr float kFieldMinValPx = 10.0F;
constexpr float kSectionGapEm = 0.25F;
constexpr float kColGapEm = 1.2F;
constexpr float kProfilerMaxWidthPx = 368.0F;
constexpr float kProfilerMaxWidthFrac = 0.46F;
constexpr float kSparkHeightPx = 34.0F;
constexpr float kSparkBarGapPx = 1.0F;
constexpr float kSparkMaxMs = 40.0F;
constexpr float kTargetFrameMs = 16.67F;
constexpr float kWarnFrameMs = 33.33F;
constexpr float kInspectorMaxHeightPx = 248.0F;
constexpr float kInspectorHeightFrac = 0.40F;
constexpr float kInspectorTwoColMinPx = 520.0F;
constexpr float kTabPadXEm = 0.85F;
constexpr float kTabGapPx = 4.0F;
constexpr float kStatusDotRadiusPx = 4.0F;
constexpr std::size_t kMaxProfilerRows = 5U;
constexpr std::size_t kCompactProfilerRows = 4U;
constexpr float kCompactHeightThresholdPx = 520.0F;

constexpr Color4 kPanelBg{0.045F, 0.052F, 0.068F, 1.0F};
constexpr Color4 kSubBg{0.082F, 0.094F, 0.120F, 1.0F};
constexpr Color4 kOkColor{0.42F, 0.84F, 0.50F, 1.0F};
constexpr Color4 kWarnColor{0.96F, 0.72F, 0.28F, 1.0F};
constexpr Color4 kErrColor{0.92F, 0.38F, 0.36F, 1.0F};
constexpr Color4 kMutedColor{0.62F, 0.67F, 0.75F, 1.0F};
constexpr Color4 kRefLineColor{0.95F, 0.95F, 0.98F, 0.28F};

constexpr std::array<std::string_view, static_cast<std::size_t>(DevInspectorTab::Count)>
    kTabLabels = {
        "Frame",
        "Profiler",
        "Entities",
        "Reloads",
};

void DrawDarkBox(const Canvas& c, const Rect& r, const ui::UITheme& ui_theme, float radius)
{
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, r, ui_theme, kPanelAlpha, false, true);
        return;
    }
    if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, kPanelAlpha, radius);
        return;
    }
    c.Fill(r, Color(kPanelBg, kPanelAlpha), radius);
    c.Border(r, Color(ui_theme.border, kBorderFlatAlpha), 1.0F, radius);
}

void DrawHUDLine(const Canvas& c, Vec2 pos, float fh, Color4 col, std::string_view text,
                 bool bold = false)
{
    c.Text(pos, fh, Color(col), text, bold, true);
}

void DrawTabular(const Canvas& c, Vec2 pos, float fh, Color4 col, std::string_view value,
                 bool bold = false)
{
    const float digit_w = c.Measure("0", fh, bold).x;
    const Color32 packed = Color(col);
    float x = pos.x;
    for (std::size_t i = 0U; i < value.size(); ++i)
    {
        const std::string_view ch = value.substr(i, 1U);
        const float w = c.Measure(ch, fh, bold).x;
        if (value[i] >= '0' && value[i] <= '9')
        {
            c.Text({x + std::max(0.0F, (digit_w - w) * kHalf), pos.y}, fh, packed, ch, bold, true);
            x += digit_w;
        }
        else
        {
            c.Text({x, pos.y}, fh, packed, ch, bold, true);
            x += w;
        }
    }
}

struct ReloadBadge
{
    Color4 color = kMutedColor;
    std::string_view label = "n/a";
};

[[nodiscard]] ReloadBadge ComputeReloadBadge(const InspectorSnapshot& snap) noexcept
{
    if (snap.watchers.empty() && snap.recent_reloads.empty())
    {
        return {};
    }
    bool any_err = false;
    bool any_ok = false;
    for (const ReloadTargetStatus& w : snap.watchers)
    {
        any_err = any_err || (!w.last_ok && w.reload_count > 0U);
        any_ok = any_ok || (w.enabled && w.watched);
    }
    for (const ReloadEvent& ev : snap.recent_reloads)
    {
        any_err = any_err || !ev.ok;
    }
    if (any_err)
    {
        return {kErrColor, "ERR"};
    }
    return any_ok ? ReloadBadge{kOkColor, "OK"} : ReloadBadge{kWarnColor, "IDLE"};
}

[[nodiscard]] std::vector<const SubsystemProfileRow*> TopSubsystems(const InspectorSnapshot& snap,
                                                                    std::size_t max_rows)
{
    std::vector<const SubsystemProfileRow*> rows;
    rows.reserve(snap.subsystems.size());
    for (const SubsystemProfileRow& row : snap.subsystems)
    {
        rows.push_back(&row);
    }
    std::ranges::sort(rows, [](const SubsystemProfileRow* a, const SubsystemProfileRow* b)
                      { return a->p95_ms > b->p95_ms; });
    if (rows.size() > max_rows)
    {
        rows.resize(max_rows);
    }
    return rows;
}

void DrawSparkline(const Canvas& c, const Rect& area, std::span<const float> samples)
{
    c.Fill(area, Color(kSubBg, kSparkBgAlpha), kSparkBarRadiusPx);
    const float target_frac = core::math::Clamp(kTargetFrameMs / kSparkMaxMs, 0.0F, 1.0F);
    const float ref_y = area.y1 - (area.H() * target_frac);
    c.Line({area.x0, ref_y}, {area.x1, ref_y}, Color(kRefLineColor), 1.0F);
    if (samples.empty() || area.W() <= kSparkMinWidthPx)
    {
        return;
    }
    const auto max_bars = static_cast<std::size_t>(std::max(1.0F, area.W() / kSparkBarStepPx));
    const std::size_t start = samples.size() > max_bars ? samples.size() - max_bars : 0U;
    float x = area.x1 - (static_cast<float>(samples.size() - start) * kSparkBarStepPx);
    for (std::size_t i = start; i < samples.size(); ++i)
    {
        const float ms = samples[i];
        const float frac = core::math::Clamp(ms / kSparkMaxMs, kSparkMinFrac, 1.0F);
        Color4 col = kErrColor;
        if (ms <= kTargetFrameMs)
        {
            col = kOkColor;
        }
        else if (ms <= kWarnFrameMs)
        {
            col = kWarnColor;
        }
        c.Fill({x, area.y1 - (area.H() * frac),
                x + std::max(1.0F, kSparkBarStepPx - kSparkBarGapPx), area.y1},
               Color(col, kSparkBarAlpha));
        x += kSparkBarStepPx;
    }
}

void DrawSubsystemHeader(const Canvas& c, float x0, float x1, float y, float fh)
{
    constexpr float kFracP50 = 0.44F;
    constexpr float kFracP95 = 0.58F;
    constexpr float kFracP99 = 0.72F;
    constexpr float kFracMax = 0.86F;
    const float w = x1 - x0;
    DrawHUDLine(c, {x0, y}, fh, kMutedColor, "Subsystem", true);
    DrawHUDLine(c, {x0 + (w * kFracP50), y}, fh, kMutedColor, "p50", true);
    DrawHUDLine(c, {x0 + (w * kFracP95), y}, fh, kMutedColor, "p95", true);
    DrawHUDLine(c, {x0 + (w * kFracP99), y}, fh, kMutedColor, "p99", true);
    DrawHUDLine(c, {x0 + (w * kFracMax), y}, fh, kMutedColor, "max", true);
}

template <std::size_t N, typename... Args>
std::string_view FormatStack(std::array<char, N>& buf, std::format_string<Args...> fmt,
                             Args&&... args) noexcept
{
    const auto res = std::format_to_n(buf.data(), N, fmt, std::forward<Args>(args)...);
    return {buf.data(), static_cast<std::size_t>(res.out - buf.data())};
}

void DrawSubsystemRow(const Canvas& c, float x0, float x1, float y, float fh,
                      const SubsystemProfileRow& row, Color4 name_col)
{
    constexpr float kFracP50 = 0.44F;
    constexpr float kFracP95 = 0.58F;
    constexpr float kFracP99 = 0.72F;
    constexpr float kFracMax = 0.86F;
    const float w = x1 - x0;
    const float name_w = (w * kFracP50) - 4.0F;
    std::array<char, 32> num_buf{};
    DrawHUDLine(c, {x0, y}, fh, name_col, c.Fit(row.name, fh, name_w));
    DrawTabular(c, {x0 + (w * kFracP50), y}, fh, name_col,
                FormatStack(num_buf, "{:.2f}", row.p50_ms));
    DrawTabular(c, {x0 + (w * kFracP95), y}, fh,
                row.p95_ms > kTargetFrameMs ? kWarnColor : name_col,
                FormatStack(num_buf, "{:.2f}", row.p95_ms));
    DrawTabular(c, {x0 + (w * kFracP99), y}, fh, name_col,
                FormatStack(num_buf, "{:.2f}", row.p99_ms));
    DrawTabular(c, {x0 + (w * kFracMax), y}, fh, name_col,
                FormatStack(num_buf, "{:.2f}", row.max_ms));
}

void DrawProfilerHeader(const Canvas& c, const Rect& panel, float pad, float fh,
                        const InspectorSnapshot& snapshot, const ui::UITheme& ui_theme)
{
    const ReloadBadge badge = ComputeReloadBadge(snapshot);
    const float y = panel.y0 + pad;
    DrawHUDLine(c, {panel.x0 + pad, y}, fh, ui_theme.accent, "PROFILER", true);
    std::array<char, 64> tag_buf{};
    const std::string_view tag = FormatStack(tag_buf, "Reload: {}", badge.label);
    const float tag_w = c.Measure(tag, fh, true).x;
    const float tag_x = panel.x1 - pad - tag_w;
    DrawHUDLine(c, {tag_x, y}, fh, badge.color, tag, true);
    c.CircleFilled({tag_x - (kStatusDotRadiusPx * kDotSpacingFactor), y + (fh * kHalf)},
                   kStatusDotRadiusPx, Color(badge.color));
}

void DrawSectionFields(const Canvas& c, const InspectorSection& sec, float x, float& y, float col_w,
                       float max_y, float fh, float line_h, const ui::UITheme& ui_theme)
{
    DrawHUDLine(c, {x, y}, fh, ui_theme.accent, c.Fit(sec.title, fh, col_w), true);
    y += line_h;
    for (const InspectorField& field : sec.fields)
    {
        if (y + line_h > max_y)
        {
            break;
        }
        const float kw =
            std::min(col_w * kFieldKeyMaxFrac, c.Measure(field.key, fh).x + kFieldKeyPadPx);
        DrawHUDLine(c, {x, y}, fh, kMutedColor, c.Fit(field.key, fh, col_w * kFieldKeyFrac));
        DrawHUDLine(c, {x + kw, y}, fh, ui_theme.text_primary,
                    c.Fit(field.value, fh, std::max(kFieldMinValPx, col_w - kw)));
        y += line_h;
    }
    y += line_h * kSectionGapEm;
}

void DrawFrameTab(const Canvas& c, const Rect& body, float fh, float line_h,
                  const InspectorSnapshot& snap, const ui::UITheme& ui_theme)
{
    if (snap.sections.empty())
    {
        DrawHUDLine(c, {body.x0, body.y0}, fh, kMutedColor, "No frame sections reported.");
        return;
    }
    const bool two_col = body.W() >= kInspectorTwoColMinPx;
    const float col_w = two_col ? (body.W() * kHalf) - (fh * 0.6F) : body.W();
    float x = body.x0;
    float y = body.y0;
    std::size_t col = 0U;
    for (const InspectorSection& sec : snap.sections)
    {
        if (y + line_h > body.y1)
        {
            if (!two_col || col == 1U)
            {
                break;
            }
            col = 1U;
            x = body.x0 + col_w + (fh * kColGapEm);
            y = body.y0;
        }
        DrawSectionFields(c, sec, x, y, col_w, body.y1, fh, line_h, ui_theme);
    }
}

void DrawProfilerTab(const Canvas& c, const Rect& body, float fh, float line_h,
                     const InspectorSnapshot& snap, const ui::UITheme& ui_theme)
{
    DrawSubsystemHeader(c, body.x0, body.x1, body.y0, fh);
    float y = body.y0 + line_h;
    const auto rows = TopSubsystems(snap, 16U);
    for (const SubsystemProfileRow* row : rows)
    {
        if (y + line_h > body.y1)
        {
            break;
        }
        DrawSubsystemRow(c, body.x0, body.x1, y, fh, *row, ui_theme.text_primary);
        y += line_h;
    }
    if (rows.empty())
    {
        DrawHUDLine(c, {body.x0, y}, fh, kMutedColor, "No subsystem samples yet.");
    }
}

void DrawEntitiesTab(const Canvas& c, const Rect& body, float fh, float line_h, int scroll,
                     const InspectorSnapshot& snap, const ui::UITheme& ui_theme)
{
    if (snap.entities.empty())
    {
        DrawHUDLine(c, {body.x0, body.y0}, fh, kMutedColor, "No active entities reported.");
        return;
    }
    const std::size_t entity_count = snap.entities.size();
    const int vis = std::max(1, static_cast<int>(body.H() / line_h));
    const int max_scroll = std::max(0, static_cast<int>(entity_count) - vis);
    const auto start = static_cast<std::size_t>(core::math::Clamp(scroll, 0, max_scroll));
    float y = body.y0;
    for (std::size_t i = start; i < entity_count && y + line_h <= body.y1; ++i)
    {
        const InspectorEntityRow& e = snap.entities[i];
        const std::string line =
            std::format("#{} {}  {}  {}  {}", e.id, e.name, e.coords, e.state, e.detail);
        DrawHUDLine(c, {body.x0, y}, fh, ui_theme.text_primary, c.Fit(line, fh, body.W()));
        y += line_h;
    }
}

struct ReloadRowStyle
{
    Color4 color = kMutedColor;
    std::string_view tag = "off";
};

[[nodiscard]] ReloadRowStyle StyleForWatcher(const ReloadTargetStatus& w) noexcept
{
    if (!w.enabled)
    {
        return {kMutedColor, "off"};
    }
    return w.last_ok ? ReloadRowStyle{kOkColor, "ok"} : ReloadRowStyle{kErrColor, "err"};
}

void DrawWatcherRow(const Canvas& c, const Rect& body, float& y, float fh, float line_h,
                    const ReloadTargetStatus& w)
{
    const ReloadRowStyle style = StyleForWatcher(w);
    const std::string text =
        std::format("[{}] {}  watches={} reloads={}  {}", style.tag, ReloadCategoryName(w.category),
                    w.watch_count, w.reload_count, w.last_message);
    DrawHUDLine(c, {body.x0, y}, fh, style.color, c.Fit(text, fh, body.W()));
    y += line_h;
}

void DrawReloadEventRow(const Canvas& c, const Rect& body, float& y, float fh, float line_h,
                        const ReloadEvent& ev)
{
    const Color4 col = ev.ok ? kOkColor : kErrColor;
    const std::string_view tag = ev.ok ? "ok" : "err";
    const std::string text = std::format("{} [{}] {}ms: {}", ReloadCategoryName(ev.category), tag,
                                         ev.duration_ms, ev.message);
    DrawHUDLine(c, {body.x0, y}, fh, col, c.Fit(text, fh, body.W()));
    y += line_h;
}

void DrawReloadsTab(const Canvas& c, const Rect& body, float fh, float line_h,
                    const InspectorSnapshot& snap, const ui::UITheme& ui_theme)
{
    float y = body.y0;
    for (const ReloadTargetStatus& w : snap.watchers)
    {
        if (y + line_h > body.y1)
        {
            return;
        }
        DrawWatcherRow(c, body, y, fh, line_h, w);
    }
    for (auto it = snap.recent_reloads.rbegin();
         it != snap.recent_reloads.rend() && y + line_h <= body.y1; ++it)
    {
        DrawReloadEventRow(c, body, y, fh, line_h, *it);
    }
    if (snap.watchers.empty() && snap.recent_reloads.empty())
    {
        DrawHUDLine(c, {body.x0, y}, fh, ui_theme.text_secondary, "No reload targets configured.");
    }
}

struct FrameBudget
{
    Color4 color = kOkColor;
    std::string_view label = "OK";
};

[[nodiscard]] FrameBudget ComputeFrameBudget(float frame_ms) noexcept
{
    if (frame_ms <= kTargetFrameMs)
    {
        return {kOkColor, "OK"};
    }
    if (frame_ms <= kWarnFrameMs)
    {
        return {kWarnColor, "WARN"};
    }
    return {kErrColor, "DROP"};
}

void DrawBudgetPill(const Canvas& c, float right_x, float y, float fh, float frame_ms)
{
    constexpr float kPillBgAlpha = 0.22F;
    constexpr float kPillBorderAlpha = 0.72F;
    constexpr float kPillPadXEm = 0.45F;
    constexpr float kPillPadYEm = 0.08F;
    constexpr float kPillRadiusPx = 3.0F;
    const FrameBudget budget = ComputeFrameBudget(frame_ms);
    const float pill_font = std::max(kFontMinPx - 1.0F, fh * 0.85F);
    const float tw = c.Measure(budget.label, pill_font, true).x;
    const float pad_x = fh * kPillPadXEm;
    const float pad_y = fh * kPillPadYEm;
    const Rect pill{right_x - tw - (pad_x * kDouble), y - pad_y, right_x, y + fh + pad_y};
    c.Fill(pill, Color(budget.color, kPillBgAlpha), kPillRadiusPx);
    c.Border(pill, Color(budget.color, kPillBorderAlpha), 1.0F, kPillRadiusPx);
    c.Note(ProbeKind::Region, "dev-profiler-budget", pill);
    DrawHUDLine(c, {pill.x0 + pad_x, y + ((fh - pill_font) * kHalf)}, pill_font, budget.color,
                budget.label, true);
}

void DrawTabStrip(const Canvas& c, const Rect& strip, DevInspectorTab active, float fh,
                  Device device, bool scrollable, const ui::UITheme& ui_theme)
{
    constexpr float kTabBgAlpha = 0.95F;
    constexpr float kTabRadiusPx = 3.0F;
    constexpr float kTabUnderlinePx = 2.0F;
    constexpr float kTabHintGapPx = 8.0F;
    constexpr float kTabBorderActiveAlpha = 0.88F;
    constexpr float kTabBorderIdleAlpha = 0.42F;
    constexpr float kTabHintMinPx = 80.0F;
    float x = strip.x0;
    for (std::size_t i = 0U; i < kTabLabels.size(); ++i)
    {
        const bool sel = static_cast<std::size_t>(active) == i;
        const float tw = c.Measure(kTabLabels[i], fh, true).x + (fh * kTabPadXEm * kDouble);
        const Rect tab{x, strip.y0, x + tw, strip.y1};
        c.Fill(tab, Color(sel ? ui_theme.card_active : kSubBg, kTabBgAlpha), kTabRadiusPx);
        c.Border(tab,
                 Color(sel ? ui_theme.accent : ui_theme.border,
                       sel ? kTabBorderActiveAlpha : kTabBorderIdleAlpha),
                 1.0F, kTabRadiusPx);
        if (sel)
        {
            c.Fill({tab.x0, tab.y1 - kTabUnderlinePx, tab.x1, tab.y1}, Color(ui_theme.accent));
        }
        DrawHUDLine(c, {tab.x0 + (fh * kTabPadXEm), tab.y0 + ((tab.H() - fh) * kHalf)}, fh,
                    sel ? ui_theme.accent : kMutedColor, kTabLabels[i], true);
        x = tab.x1 + kTabGapPx;
    }
    const float avail_w = strip.x1 - x - kTabHintGapPx;
    if (avail_w >= kTabHintMinPx)
    {
        static constexpr std::array<HintSpec, 3> kInspectorHints = {{
            {"Tab", {NavKey::TabPrev, NavKey::TabNext}},
            {"Close", {NavKey::Count, NavKey::Count}, InputAction::Count, "Ctrl+F11"},
            {"Scroll", {NavKey::Up, NavKey::Down}},
        }};
        const Keybindings bindings = DefaultKeybindings();
        const Rect hint_area{x + kTabHintGapPx, strip.y0, strip.x1, strip.y1};
        (void)DrawHints(c, hint_area, fh, std::span(kInspectorHints).first(scrollable ? 3U : 2U),
                        bindings, device, true, &ui_theme);
    }
}

} // namespace

void UpdateDevInspector(DevHUDState& st, NavMask nav_fired) noexcept
{
    if (!st.inspector_visible || nav_fired == 0U)
    {
        return;
    }
    constexpr int kTabCount = static_cast<int>(DevInspectorTab::Count);
    if ((nav_fired & Bit(NavKey::TabPrev)) != 0U)
    {
        const int cur = static_cast<int>(st.inspector_tab);
        st.inspector_tab = static_cast<DevInspectorTab>((cur + kTabCount - 1) % kTabCount);
    }
    if ((nav_fired & Bit(NavKey::TabNext)) != 0U)
    {
        const int cur = static_cast<int>(st.inspector_tab);
        st.inspector_tab = static_cast<DevInspectorTab>((cur + 1) % kTabCount);
    }
    if (st.inspector_tab == DevInspectorTab::Entities)
    {
        if ((nav_fired & Bit(NavKey::Up)) != 0U)
        {
            st.entity_scroll = std::max(0, st.entity_scroll - 1);
        }
        if ((nav_fired & Bit(NavKey::Down)) != 0U)
        {
            st.entity_scroll += 1;
        }
    }
}

void DrawProfilerBody(const Canvas& c, const Rect& panel, float pad, float fh, float line_h,
                      float spark_h, const InspectorSnapshot& snapshot,
                      std::span<const SubsystemProfileRow* const> rows, const ui::UITheme& ui_theme)
{
    DrawProfilerHeader(c, panel, pad, fh, snapshot, ui_theme);
    const float x0 = panel.x0 + pad;
    const float x1 = panel.x1 - pad;
    float y = panel.y0 + pad + line_h;
    std::array<char, 96> summary_buf{};
    const std::string_view summary =
        FormatStack(summary_buf, "{:.1f} fps  {:.2f} ms  f#{}", snapshot.fps, snapshot.frame_ms,
                    snapshot.frame_index);
    DrawTabular(c, {x0, y}, fh, ui_theme.text_primary, summary, true);
    DrawBudgetPill(c, x1, y, fh, snapshot.frame_ms);
    y += line_h;
    DrawSparkline(c, {x0, y, x1, y + spark_h}, snapshot.frametime_samples_ms);
    y += spark_h + (pad * kHalf);
    std::array<char, 96> gpu_buf{};
    const std::string_view gpu = FormatStack(gpu_buf, "GPU  B:{}  T:{}  H:{}", snapshot.gpu_batches,
                                             snapshot.gpu_tris, snapshot.gpu_hazards);
    DrawTabular(c, {x0, y}, fh, kMutedColor, gpu);
    y += line_h;
    DrawSubsystemHeader(c, x0, x1, y, fh);
    y += line_h;
    for (const SubsystemProfileRow* row : rows)
    {
        DrawSubsystemRow(c, x0, x1, y, fh, *row, ui_theme.text_primary);
        y += line_h;
    }
}

void DrawDevProfilerHUD(const Canvas& c, const DevHUDState& st, const InspectorSnapshot& snapshot,
                        const ui::UITheme& ui_theme)
{
    if (!st.profiler_visible)
    {
        return;
    }
    const Rect safe = c.Frame().Safe();
    const float fh = std::max(kFontMinPx, c.Px(kFontBasePx));
    const float pad = fh * kPadEm;
    const float line_h = fh * kLineEm;
    const float margin = c.Px(kMarginPx);
    const std::size_t max_rows =
        safe.H() < kCompactHeightThresholdPx ? kCompactProfilerRows : kMaxProfilerRows;
    const auto rows = TopSubsystems(snapshot, max_rows);
    const float spark_h = c.Px(kSparkHeightPx);
    const float panel_w = std::min(safe.W() * kProfilerMaxWidthFrac, c.Px(kProfilerMaxWidthPx));
    constexpr float kFixedProfilerLines = 4.0F;
    const float panel_h = (pad * kDouble) +
                          (line_h * (kFixedProfilerLines + static_cast<float>(rows.size()))) +
                          spark_h + (pad * kHalf);
    const Rect panel{safe.x1 - margin - panel_w, safe.y0 + margin, safe.x1 - margin,
                     std::min(safe.y1 - margin, safe.y0 + margin + panel_h)};
    DrawDarkBox(c, panel, ui_theme, fh * kRadiusEm);
    c.Note(ProbeKind::Region, "dev-profiler", panel);
    c.PushClipRect(panel, true);
    DrawProfilerBody(c, panel, pad, fh, line_h, spark_h, snapshot, rows, ui_theme);
    c.PopClipRect();
}

void DrawDevInspectorPanel(const Canvas& c, const DevHUDState& st,
                           const InspectorSnapshot& snapshot, const ui::UITheme& ui_theme,
                           Device device)
{
    if (!st.inspector_visible)
    {
        return;
    }
    const Rect safe = c.Frame().Safe();
    const float fh = std::max(kFontMinPx, c.Px(kFontBasePx));
    const float pad = fh * kPadEm;
    const float line_h = fh * kLineEm;
    const float margin = c.Px(kMarginPx);
    const float panel_h = std::min(safe.H() * kInspectorHeightFrac, c.Px(kInspectorMaxHeightPx));
    const Rect panel{safe.x0 + margin, safe.y1 - margin - panel_h, safe.x1 - margin,
                     safe.y1 - margin};
    DrawDarkBox(c, panel, ui_theme, fh * kRadiusEm);
    c.Note(ProbeKind::Region, "dev-inspector", panel);
    c.PushClipRect(panel, true);

    const float strip_h = line_h + (pad * kHalf);
    const Rect strip{panel.x0 + pad, panel.y0 + pad, panel.x1 - pad, panel.y0 + pad + strip_h};
    const Rect body{panel.x0 + pad, strip.y1 + pad, panel.x1 - pad, panel.y1 - pad};
    const bool scrollable = st.inspector_tab == DevInspectorTab::Entities &&
                            static_cast<float>(snapshot.entities.size()) * line_h > body.H();
    DrawTabStrip(c, strip, st.inspector_tab, fh, device, scrollable, ui_theme);
    switch (st.inspector_tab)
    {
    case DevInspectorTab::Frame:
        DrawFrameTab(c, body, fh, line_h, snapshot, ui_theme);
        break;
    case DevInspectorTab::Profiler:
        DrawProfilerTab(c, body, fh, line_h, snapshot, ui_theme);
        break;
    case DevInspectorTab::Entities:
        DrawEntitiesTab(c, body, fh, line_h, st.entity_scroll, snapshot, ui_theme);
        break;
    case DevInspectorTab::Reloads:
        DrawReloadsTab(c, body, fh, line_h, snapshot, ui_theme);
        break;
    default:
        break;
    }
    c.PopClipRect();
}

} // namespace ui
