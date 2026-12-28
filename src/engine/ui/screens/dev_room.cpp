#include "engine/ui/screens/dev_room.h"

#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/input/keybindings.h"
#include "engine/platform/api/events.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/dev_room_internal.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;
using namespace ui::detail;

namespace
{
// ---- Overlay drawing ----------------------------------------------------------

// NOLINTBEGIN(readability-magic-numbers, readability-math-missing-parentheses)
std::string_view NextWrappedWord(std::string_view text, std::size_t& pos)
{
    while (pos < text.size() && text[pos] == ' ')
    {
        ++pos;
    }
    if (pos >= text.size())
    {
        return {};
    }
    const std::size_t end = text.find(' ', pos);
    const std::size_t next = end == std::string_view::npos ? text.size() : end;
    const std::string_view word = text.substr(pos, next - pos);
    pos = next;
    return word;
}

void EmitWrappedLine(const Canvas& c, std::string_view value, float x, float& y, float max_w,
                     float font, float line_h, Color4 col, float alpha, const ui::UITheme& ui_theme,
                     int& lines)
{
    DrawUIText(c, {x, y}, font, col, alpha, FitUIText(c, value, font, max_w, ui_theme), ui_theme);
    y += line_h;
    ++lines;
}

void WrapNextWord(const Canvas& c, std::string_view word, std::string& line, float x, float& y,
                  float max_w, float font, float line_h, Color4 col, float alpha,
                  const ui::UITheme& ui_theme, int& lines, int max_lines)
{
    std::string candidate = line.empty() ? std::string(word) : line + " " + std::string(word);
    const bool overflows = MeasureUIText(c, candidate, font, ui_theme).x > max_w;
    if (!line.empty() && overflows)
    {
        EmitWrappedLine(c, line, x, y, max_w, font, line_h, col, alpha, ui_theme, lines);
        line.clear();
        candidate = std::string(word);
    }
    if (lines >= max_lines)
    {
        return;
    }
    if (line.empty() && MeasureUIText(c, candidate, font, ui_theme).x > max_w)
    {
        EmitWrappedLine(c, candidate, x, y, max_w, font, line_h, col, alpha, ui_theme, lines);
        return;
    }
    line = std::move(candidate);
}

float DrawWrappedText(const Canvas& c, std::string_view text, float x, float y, float max_w,
                      float font, float line_h, Color4 col, float alpha,
                      const ui::UITheme& ui_theme, int max_lines = kDrawAllLines)
{
    if (text.empty() || max_lines <= 0)
    {
        return y;
    }
    std::string line;
    int lines = 0;
    std::size_t pos = 0;
    while (lines < max_lines)
    {
        const std::string_view word = NextWrappedWord(text, pos);
        if (word.empty())
        {
            break;
        }
        WrapNextWord(c, word, line, x, y, max_w, font, line_h, col, alpha, ui_theme, lines,
                     max_lines);
    }
    if (!line.empty() && lines < max_lines)
    {
        EmitWrappedLine(c, line, x, y, max_w, font, line_h, col, alpha, ui_theme, lines);
    }
    return y;
}

[[nodiscard]] std::size_t RoomCatalogCount(const DevRoomState& st, int room) noexcept
{
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::Arena:
        return st.actors.size() + st.flags.size();
    case DevRoomRoom::World:
        return st.areas.size() + st.assets.size();
    case DevRoomRoom::Bestiary:
        return st.enemies.size() + st.encounters.size();
    case DevRoomRoom::Inventory:
        return st.items.size() + st.shops.size();
    case DevRoomRoom::Training:
        return st.abilities.size() + st.masters.size();
    case DevRoomRoom::Count:
        break;
    }
    return 0U;
}

[[nodiscard]] Color4 ClassifyActionTone(std::string_view label, const ui::UITheme& ui_theme)
{
    const std::string lower = Lower(label);
    const bool destructive = lower.contains("clear") || lower.contains("reset") ||
                             lower.contains("1 hp") || lower.contains("delete") ||
                             lower.contains("kill") || lower.contains("remove") ||
                             lower.contains("drain");
    if (destructive)
    {
        return ui_theme.danger;
    }
    const bool safe_boost = lower.contains("restore") || lower.contains("heal") ||
                            lower.contains("give") || lower.contains("learn") ||
                            lower.contains("max") || lower.contains("unlock") ||
                            lower.contains("grant");
    if (safe_boost)
    {
        return ui_theme.accent;
    }
    return ui_theme.text_primary;
}

[[nodiscard]] Color4 ClassifyResultTone(std::string_view result, const ui::UITheme& ui_theme)
{
    const std::string lower = Lower(result);
    if (lower.contains("fail") || lower.contains("error") || lower.contains("locked") ||
        lower.contains("cannot") || lower.contains("invalid") || lower.contains("unable"))
    {
        return ui_theme.danger;
    }
    if (lower.contains("cleared") || lower.contains("removed") || lower.contains("reset"))
    {
        return Color4{0.96F, 0.72F, 0.28F, 1.0F};
    }
    return Color4{0.42F, 0.84F, 0.50F, 1.0F};
}

void DrawFooterStatusPill(const Canvas& c, const Rect& footer, std::string_view status,
                          const ui::UITheme& ui_theme, float font)
{
    if (status.empty())
    {
        return;
    }
    const float pill_font = font * 0.84F;
    const float max_w = footer.W() * 0.45F;
    const float pad_x = font * 0.55F;
    const std::string fitted = FitUIText(c, status, pill_font, max_w - (pad_x * 2.0F), ui_theme);
    const Vec2 measured = MeasureUIText(c, fitted, pill_font, ui_theme);
    const float pill_w = measured.x + (pad_x * 2.0F);
    const Rect pill{footer.x1 - pill_w, footer.y0 + ((footer.H() - (font * 1.28F)) * 0.5F),
                    footer.x1, footer.y0 + ((footer.H() + (font * 1.28F)) * 0.5F)};
    const Color4 tone = ClassifyResultTone(status, ui_theme);
    c.Fill(pill, Color(tone, 0.16F), font * 0.35F);
    c.Border(pill, Color(tone, 0.72F), c.Px(1.2F), font * 0.35F);
    c.Note(ProbeKind::Region, "dev_room_status_pill", pill);
    DrawUIText(c, {pill.x0 + pad_x, pill.y0 + ((pill.H() - measured.y) * 0.5F)}, pill_font, tone,
               1.0F, fitted, ui_theme, true);
}

float DrawDevRoomHeader(const Canvas& c, const Rect& panel, const DevRoomState& st,
                        const ui::UITheme& ui_theme, float font, float pad)
{
    const float title_size = font * 1.15F;
    const float x = panel.x0 + pad;
    float y = panel.y0 + pad;
    DrawUIText(c, {x, y}, title_size, ui_theme.accent, 1.0F, "DEV ROOM", ui_theme, true);
    if (!st.InMapView() && !st.actions.empty())
    {
        const char* warning = "Live save edits: use a disposable save.";
        const float warn_w = MeasureUIText(c, warning, font * 0.9F, ui_theme).x;
        const float pill_pad = font * 0.45F;
        const float warn_x =
            std::max(x + MeasureUIText(c, "DEV ROOM", title_size, ui_theme).x + pad,
                     panel.x1 - pad - warn_w - pill_pad);
        const Rect warn_pill{warn_x - pill_pad, y - font * 0.08F, panel.x1 - pad, y + font * 1.38F};
        c.Fill(warn_pill, Color(ui_theme.danger, 0.14F), font * 0.35F);
        c.Border(warn_pill, Color(ui_theme.danger, 0.55F), c.Px(1.0F), font * 0.35F);
        DrawUIText(c, {warn_x, y + (title_size - font * 0.9F) * 0.55F}, font * 0.9F,
                   ui_theme.text_primary, 1.0F,
                   FitUIText(c, warning, font * 0.9F, warn_pill.W() - 2.0F * pill_pad, ui_theme),
                   ui_theme);
    }
    y += font * 1.75F;
    const int room_idx =
        core::math::Clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const int tab_idx = core::math::Clamp(st.tab, 0, static_cast<int>(DevRoomTab::Count) - 1);
    const std::string crumb =
        st.InMapView()
            ? "Choose a hall."
            : std::format("Map  /  {}  /  {}", kRoomInfo[static_cast<std::size_t>(room_idx)].title,
                          kTabNames[static_cast<std::size_t>(tab_idx)]);
    DrawUIText(c, {x, y}, font * 0.92F, ui_theme.text_secondary, 1.0F,
               FitUIText(c, crumb, font * 0.92F, panel.x1 - pad - x, ui_theme), ui_theme);
    return panel.y0 + pad + font * 2.85F;
}

void DrawTabButton(const Canvas& c, const Rect& tab, int tab_id, bool selected,
                   const ui::UITheme& ui_theme, float font, float tab_font, float radius)
{
    const Color4 fill = selected ? ui_theme.accent_tint : ui_theme.card;
    c.Fill(tab, Color(fill, selected ? 0.96F : 0.68F), radius);
    c.Border(tab, Color(selected ? ui_theme.accent : ui_theme.border, selected ? 1.0F : 0.55F),
             c.Px(selected ? 1.8F : 1.0F), radius);
    if (selected)
    {
        const float bar_w = std::max(c.Px(2.0F), font * 0.16F);
        c.Fill({tab.x0 + font * 0.35F, tab.y0 + font * 0.3F, tab.x0 + font * 0.35F + bar_w,
                tab.y1 - font * 0.3F},
               Color(ui_theme.accent, 1.0F), bar_w * 0.5F);
    }
    const std::string label = FitUIText(c, kTabNames[static_cast<std::size_t>(tab_id)], tab_font,
                                        tab.W() - font * 1.2F, ui_theme);
    const Vec2 measured = MeasureUIText(c, label, tab_font, ui_theme);
    DrawUIText(c, {tab.x0 + (tab.W() - measured.x) * 0.5F, tab.y0 + (tab.H() - measured.y) * 0.5F},
               tab_font, selected ? ui_theme.text_primary : ui_theme.text_secondary, 1.0F, label,
               ui_theme, selected);
}

void DrawTabStrip(const Canvas& c, const DevRoomState& st, const Rect& area,
                  const ui::UITheme& ui_theme, float font)
{
    const float tab_font = font * 0.95F;
    const float radius = font * 0.35F;
    const int room = core::math::Clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const auto tabs = TabsForRoom(room);
    const int count = CountRoomTabs(tabs);
    if (count <= 0)
    {
        return;
    }
    const float gap = font * 0.35F;
    const float tab_w =
        (area.W() - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
    for (int i = 0; i < count; ++i)
    {
        const int tab_id = tabs[static_cast<std::size_t>(i)];
        const Rect tab{area.x0 + (tab_w + gap) * static_cast<float>(i), area.y0,
                       area.x0 + (tab_w + gap) * static_cast<float>(i) + tab_w, area.y1};
        DrawTabButton(c, tab, tab_id, tab_id == st.tab, ui_theme, font, tab_font, radius);
    }
}

void DrawRoomGlyph(const Canvas& c, int room, const Rect& r, const ui::UITheme& ui_theme,
                   float font)
{
    const float s = std::min(r.W(), r.H());
    const Color32 ink = Color(ui_theme.accent, 0.95F);
    const Color32 paper = Color(ui_theme.card, 1.0F);
    const float cx = (r.x0 + r.x1) * 0.5F;
    const float cy = (r.y0 + r.y1) * 0.5F;
    const float th = std::max(c.Px(1.2F), font * 0.08F);
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::World:
        c.Border({cx - s * 0.34F, cy - s * 0.26F, cx + s * 0.34F, cy + s * 0.26F}, ink, th * 0.8F,
                 s * 0.04F);
        c.Line({cx - s * 0.12F, cy - s * 0.26F}, {cx - s * 0.12F, cy + s * 0.26F}, ink, th * 0.7F);
        c.Line({cx + s * 0.12F, cy - s * 0.26F}, {cx + s * 0.12F, cy + s * 0.26F}, ink, th * 0.7F);
        c.CircleFilled({cx, cy}, s * 0.07F, ink);
        break;
    case DevRoomRoom::Bestiary:
        c.CircleFilled({cx, cy}, s * 0.34F, ink);
        c.CircleFilled({cx, cy}, s * 0.24F, paper);
        c.CircleFilled({cx + s * 0.06F, cy - s * 0.02F}, s * 0.09F, ink);
        break;
    case DevRoomRoom::Inventory:
        c.Border({cx - s * 0.26F, cy - s * 0.14F, cx + s * 0.26F, cy + s * 0.32F}, ink, th,
                 s * 0.1F);
        c.Line({cx - s * 0.17F, cy - s * 0.15F}, {cx - s * 0.09F, cy - s * 0.34F}, ink, th);
        c.Line({cx + s * 0.17F, cy - s * 0.15F}, {cx + s * 0.09F, cy - s * 0.34F}, ink, th);
        c.Line({cx - s * 0.09F, cy - s * 0.34F}, {cx + s * 0.09F, cy - s * 0.34F}, ink, th);
        c.CircleFilled({cx, cy + s * 0.09F}, s * 0.07F, ink);
        break;
    case DevRoomRoom::Training:
        c.Border({cx - s * 0.3F, cy - s * 0.3F, cx + s * 0.3F, cy + s * 0.3F}, ink, th, s * 0.04F);
        c.Line({cx, cy - s * 0.3F}, {cx, cy + s * 0.3F}, ink, th * 0.8F);
        c.Line({cx - s * 0.18F, cy - s * 0.12F}, {cx - s * 0.06F, cy - s * 0.12F}, ink, th * 0.7F);
        c.Line({cx + s * 0.06F, cy - s * 0.12F}, {cx + s * 0.18F, cy - s * 0.12F}, ink, th * 0.7F);
        break;
    case DevRoomRoom::Arena:
    default:
        c.Border({cx - s * 0.34F, cy - s * 0.28F, cx + s * 0.34F, cy + s * 0.16F}, ink, th,
                 s * 0.06F);
        c.Fill({cx - s * 0.25F, cy - s * 0.19F, cx + s * 0.25F, cy + s * 0.06F},
               Color(ui_theme.accent_tint, 0.85F), s * 0.03F);
        c.Line({cx - s * 0.16F, cy + s * 0.18F}, {cx + s * 0.16F, cy + s * 0.18F}, ink, th);
        c.Line({cx, cy + s * 0.16F}, {cx, cy + s * 0.26F}, ink, th);
        c.Line({cx - s * 0.18F, cy + s * 0.28F}, {cx + s * 0.18F, cy + s * 0.28F}, ink, th);
        break;
    }
}

void DrawCozyDeskCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme, float font,
                        float th, float radius)
{
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    const Color4 muted = ui_theme.text_secondary;
    const Color4 card_active = ui_theme.card_active;
    c.Fill(cell, Color(tint, 0.18F), radius);
    c.Border(cell, Color(ui_theme.border, 0.45F), th * 0.7F, radius);
    const float dx0 = cell.x0 + cell.W() * 0.12F;
    const float dx1 = cell.x1 - cell.W() * 0.12F;
    c.Fill({dx0, cell.y0 + cell.H() * 0.58F, dx1, cell.y0 + cell.H() * 0.72F}, Color(muted, 0.55F),
           font * 0.25F);
    const Rect mon{cell.x0 + cell.W() * 0.22F, cell.y0 + cell.H() * 0.26F,
                   cell.x0 + cell.W() * 0.66F, cell.y0 + cell.H() * 0.53F};
    c.Fill(mon, Color(ui_theme.card, 0.98F), font * 0.2F);
    c.Border(mon, Color(accent, 0.95F), th, font * 0.2F);
    c.Fill({mon.x0 + mon.W() * 0.12F, mon.y0 + mon.H() * 0.24F, mon.x1 - mon.W() * 0.12F,
            mon.y0 + mon.H() * 0.68F},
           Color(tint, 0.9F), font * 0.12F);
    c.Line({(mon.x0 + mon.x1) * 0.5F, mon.y1},
           {(mon.x0 + mon.x1) * 0.5F, cell.y0 + cell.H() * 0.58F}, Color(accent, 0.9F), th);
    const Vec2 mug{cell.x0 + cell.W() * 0.78F, cell.y0 + cell.H() * 0.56F};
    c.Fill({mug.x - cell.W() * 0.07F, mug.y, mug.x + cell.W() * 0.07F, mug.y + cell.H() * 0.1F},
           Color(accent, 0.85F), font * 0.18F);
    c.CircleFilled({mug.x + cell.W() * 0.08F, mug.y + cell.H() * 0.05F}, cell.W() * 0.045F,
                   Color(accent, 0.85F));
    c.CircleFilled({mug.x + cell.W() * 0.08F, mug.y + cell.H() * 0.05F}, cell.W() * 0.03F,
                   Color(card_active, 1.0F));
    c.Line({cell.x0 + cell.W() * 0.14F, cell.y0 + cell.H() * 0.25F},
           {cell.x0 + cell.W() * 0.14F, cell.y0 + cell.H() * 0.63F}, Color(muted, 0.7F), th * 0.9F);
    c.TriangleFilled({cell.x0 + cell.W() * 0.05F, cell.y0 + cell.H() * 0.25F},
                     {cell.x0 + cell.W() * 0.14F, cell.y0 + cell.H() * 0.12F},
                     {cell.x0 + cell.W() * 0.23F, cell.y0 + cell.H() * 0.25F}, Color(accent, 0.7F));
}

void DrawCozyTeaCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme, float font,
                       float th, float radius)
{
    const Color4 card_active = ui_theme.card_active;
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    c.Fill(cell, Color(card_active, 0.35F), radius);
    c.Border(cell, Color(ui_theme.border, 0.35F), th * 0.7F, radius);
    const Vec2 cup{cell.x0 + cell.W() * 0.48F, cell.y0 + cell.H() * 0.58F};
    c.Fill({cup.x - cell.W() * 0.16F, cup.y - cell.H() * 0.11F, cup.x + cell.W() * 0.16F,
            cup.y + cell.H() * 0.14F},
           Color(tint, 0.9F), font * 0.35F);
    c.Border({cup.x - cell.W() * 0.16F, cup.y - cell.H() * 0.11F, cup.x + cell.W() * 0.16F,
              cup.y + cell.H() * 0.14F},
             Color(accent, 0.9F), th, font * 0.35F);
    c.Border({cup.x + cell.W() * 0.12F, cup.y - cell.H() * 0.03F, cup.x + cell.W() * 0.27F,
              cup.y + cell.H() * 0.07F},
             Color(accent, 0.9F), th * 0.9F, font * 0.25F);
    for (int i = 0; i < 3; ++i)
    {
        const float sx = cell.x0 + cell.W() * (0.24F + 0.17F * static_cast<float>(i));
        c.Line({sx, cell.y0 + cell.H() * 0.30F},
               {sx + cell.W() * 0.03F, cell.y0 + cell.H() * 0.21F}, Color(accent, 0.55F),
               th * 0.8F);
    }
    for (int i = 0; i < 3; ++i)
    {
        const Vec2 star{cell.x0 + cell.W() * (0.18F + 0.29F * static_cast<float>(i)),
                        cell.y0 + cell.H() * (0.22F + (i % 2 == 0 ? 0.0F : 0.16F))};
        c.CircleFilled(star, std::max(c.Px(1.3F), font * 0.11F), Color(accent, 0.75F));
    }
}

void DrawCozyArmchairCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme,
                            float font, float th, float radius)
{
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    const Color4 muted = ui_theme.text_secondary;
    c.Fill(cell, Color(tint, 0.16F), radius);
    c.Border(cell, Color(ui_theme.border, 0.4F), th * 0.7F, radius);
    const Rect chair{cell.x0 + cell.W() * 0.22F, cell.y0 + cell.H() * 0.3F,
                     cell.x0 + cell.W() * 0.78F, cell.y0 + cell.H() * 0.76F};
    c.Fill(chair, Color(ui_theme.card, 0.98F), font * 0.45F);
    c.Border(chair, Color(accent, 0.8F), th, font * 0.45F);
    c.Fill({chair.x0 + chair.W() * 0.16F, chair.y0 + chair.H() * 0.1F, chair.x1 - chair.W() * 0.16F,
            chair.y0 + chair.H() * 0.52F},
           Color(tint, 0.85F), font * 0.35F);
    c.Fill({chair.x0 - chair.W() * 0.07F, chair.y0 + chair.H() * 0.42F, chair.x0 + chair.W() * 0.1F,
            chair.y1},
           Color(accent, 0.65F), font * 0.3F);
    c.Fill({chair.x1 - chair.W() * 0.1F, chair.y0 + chair.H() * 0.42F, chair.x1 + chair.W() * 0.07F,
            chair.y1},
           Color(accent, 0.65F), font * 0.3F);
    c.CircleFilled({cell.x0 + cell.W() * 0.82F, cell.y0 + cell.H() * 0.78F}, cell.W() * 0.09F,
                   Color(muted, 0.45F));
}

void DrawCozyBookshelfCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme,
                             float font, float th, float radius)
{
    const Color4 card_active = ui_theme.card_active;
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    const Color4 muted = ui_theme.text_secondary;
    c.Fill(cell, Color(card_active, 0.3F), radius);
    c.Border(cell, Color(ui_theme.border, 0.35F), th * 0.7F, radius);
    const float bx0 = cell.x0 + cell.W() * 0.16F;
    const float bx1 = cell.x0 + cell.W() * 0.58F;
    for (int i = 0; i < 3; ++i)
    {
        const float by0 = cell.y0 + cell.H() * (0.3F + 0.17F * static_cast<float>(i));
        c.Fill({bx0, by0, bx1, by0 + cell.H() * 0.1F}, Color(i == 1 ? accent : tint, 0.8F),
               font * 0.12F);
    }
    c.Fill({cell.x0 + cell.W() * 0.66F, cell.y0 + cell.H() * 0.64F, cell.x0 + cell.W() * 0.88F,
            cell.y0 + cell.H() * 0.82F},
           Color(muted, 0.6F), font * 0.2F);
    c.Line({cell.x0 + cell.W() * 0.77F, cell.y0 + cell.H() * 0.64F},
           {cell.x0 + cell.W() * 0.77F, cell.y0 + cell.H() * 0.36F}, Color(accent, 0.8F), th);
    for (int i = 0; i < 4; ++i)
    {
        const float leaf_x = cell.x0 + cell.W() * (0.64F + 0.09F * static_cast<float>(i));
        const float leaf_y = cell.y0 + cell.H() * (0.42F - 0.06F * static_cast<float>(i % 2));
        c.CircleFilled({leaf_x, leaf_y}, cell.W() * 0.075F, Color(accent, 0.65F));
    }
}

// Small vector vignettes in the empty corners of the plus-shaped map keep the
// screen feeling like a den without competing with the room cards.
void DrawCozyCornerArt(const Canvas& c, const Rect& map_rect, float cell, float gap,
                       const ui::UITheme& ui_theme, float font)
{
    const float gx = map_rect.x0 + (map_rect.W() - cell * 3.0F) * 0.5F;
    const float gy = map_rect.y0 + (map_rect.H() - cell * 3.0F) * 0.5F;
    const float half = gap * 0.5F;
    const float radius = font * 0.5F;
    const auto cell_rect = [&](int col, int row)
    {
        return Rect{gx + static_cast<float>(col) * cell + half,
                    gy + static_cast<float>(row) * cell + half,
                    gx + static_cast<float>(col + 1) * cell - half,
                    gy + static_cast<float>(row + 1) * cell - half};
    };
    const float th = std::max(c.Px(1.0F), font * 0.08F);
    DrawCozyDeskCorner(c, cell_rect(0, 0), ui_theme, font, th, radius);
    DrawCozyTeaCorner(c, cell_rect(2, 0), ui_theme, font, th, radius);
    DrawCozyArmchairCorner(c, cell_rect(0, 2), ui_theme, font, th, radius);
    DrawCozyBookshelfCorner(c, cell_rect(2, 2), ui_theme, font, th, radius);
}

Rect RoomRect(const Rect& map_rect, float cell, int room)
{
    const float gap = cell * 0.08F;
    const float x0 = map_rect.x0 + (map_rect.W() - cell * 3.0F) * 0.5F +
                     static_cast<float>(kRoomCol[static_cast<std::size_t>(room)]) * cell +
                     gap * 0.5F;
    const float y0 = map_rect.y0 + (map_rect.H() - cell * 3.0F) * 0.5F +
                     static_cast<float>(kRoomRow[static_cast<std::size_t>(room)]) * cell +
                     gap * 0.5F;
    return {x0, y0, x0 + cell - gap, y0 + cell - gap};
}

void DrawMapRoomCard(const Canvas& c, const DevRoomState& st, const Rect& rect, int room,
                     const ui::UITheme& ui_theme, float font)
{
    const RoomInfo& info = kRoomInfo[static_cast<std::size_t>(room)];
    const bool selected = st.map_room == room;
    const float radius = font * 0.55F;
    if (selected)
    {
        const float glow = c.Px(3.0F);
        c.Fill({rect.x0 - glow, rect.y0 - glow, rect.x1 + glow, rect.y1 + glow},
               Color(ui_theme.accent, 0.18F), radius + glow * 0.5F);
    }
    c.Fill(rect, Color(selected ? ui_theme.accent_tint : ui_theme.card, 0.98F), radius);
    c.Border(rect, Color(selected ? ui_theme.accent : ui_theme.border, 1.0F),
             c.Px(selected ? 2.6F : 1.1F), radius);
    const float inset = font * 0.55F;
    const Rect glyph_rect{rect.x0 + inset, rect.y0 + inset, rect.x0 + inset + font * 1.55F,
                          rect.y0 + inset + font * 1.55F};
    c.Fill(glyph_rect, Color(selected ? ui_theme.card : ui_theme.accent_tint, 0.85F), font * 0.35F);
    DrawRoomGlyph(c, room, glyph_rect, ui_theme, font);
    const float tx = glyph_rect.x1 + font * 0.35F;
    float ty = rect.y0 + inset + font * 0.05F;
    std::string_view name = info.title;
    if (name.ends_with(" Hall"))
    {
        name.remove_suffix(std::string_view(" Hall").size());
    }

    DrawUIText(c, {tx, ty}, font * 0.98F, ui_theme.text_primary, 1.0F,
               FitUIText(c, name, font * 0.98F, rect.x1 - tx - inset, ui_theme), ui_theme, true);
    ty += font * 1.28F;
    const std::string badge = std::format("{} entries", RoomCatalogCount(st, room));
    const float badge_font = font * 0.72F;
    const float bw = MeasureUIText(c, badge, badge_font, ui_theme).x + (font * 0.55F);
    const Rect count_pill{tx, ty, std::min(rect.x1 - inset, tx + bw), ty + (font * 1.02F)};
    c.Fill(count_pill, Color(selected ? ui_theme.card : ui_theme.accent_tint, 0.88F), font * 0.3F);
    c.Border(count_pill, Color(selected ? ui_theme.accent : ui_theme.border, 0.55F), c.Px(1.0F),
             font * 0.3F);
    DrawUIText(c, {count_pill.x0 + font * 0.27F, ty + font * 0.12F}, badge_font,
               selected ? ui_theme.accent : ui_theme.text_secondary, 1.0F,
               FitUIText(c, badge, badge_font, count_pill.W() - font * 0.4F, ui_theme), ui_theme,
               true);
    ty += font * 1.38F;
    DrawWrappedText(c, info.short_label, rect.x0 + inset, ty, rect.W() - inset * 2.0F, font * 0.78F,
                    font * 1.1F, ui_theme.text_secondary, 1.0F, ui_theme, 3);
    if (selected)
    {
        DrawUIText(c, {rect.x0 + inset, rect.y1 - inset - font * 0.85F}, font * 0.8F,
                   ui_theme.accent, 1.0F, "> enter hall", ui_theme, true);
    }
}

void DrawMapInfoFooter(const Canvas& c, const DevRoomState& st, const Rect& info_rect, float tx,
                       float ty, float max_w, const ui::UITheme& ui_theme, float font, float pad)
{
    ty = std::max(ty + font * 0.25F, info_rect.y1 - pad - font * 3.8F);
    c.Fill({tx, ty, info_rect.x1 - pad, ty + c.Px(1.0F)}, Color(ui_theme.border, 0.55F));
    const auto counts =
        std::format("{} areas · {} encounters · {} items · {} abilities · {} shops · {} masters",
                    st.areas.size(), st.encounters.size(), st.items.size(), st.abilities.size(),
                    st.shops.size(), st.masters.size());
    DrawWrappedText(c, counts, tx, ty + font * 0.45F, max_w, font * 0.82F, font * 1.15F,
                    ui_theme.text_secondary, 1.0F, ui_theme, 3);
}

void DrawMapInfoPanel(const Canvas& c, const DevRoomState& st, const Rect& info_rect,
                      const ui::UITheme& ui_theme, float font, float pad)
{
    float ty = info_rect.y0 + pad;
    const float tx = info_rect.x0 + pad;
    const float max_w = info_rect.W() - pad * 2.0F;
    const int room = core::math::Clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const RoomInfo& info = kRoomInfo[static_cast<std::size_t>(room)];
    const Rect label_pill{tx, ty - font * 0.1F,
                          tx + MeasureUIText(c, "HALL", font * 0.75F, ui_theme).x + font * 0.9F,
                          ty + font * 1.05F};
    c.Fill(label_pill, Color(ui_theme.accent_tint, 0.9F), font * 0.35F);
    DrawUIText(c, {label_pill.x0 + font * 0.45F, ty + font * 0.04F}, font * 0.75F, ui_theme.accent,
               1.0F, "HALL", ui_theme, true);
    DrawUIText(c, {tx + label_pill.W() + font * 0.6F, ty}, font * 1.2F, ui_theme.text_primary, 1.0F,
               info.title, ui_theme, true);
    ty += font * 1.7F;
    ty = DrawWrappedText(c, info.short_label, tx, ty, max_w, font * 0.78F, font * 1.25F,
                         ui_theme.accent, 1.0F, ui_theme, 2);
    ty = DrawWrappedText(c, info.description, tx, ty, max_w, font * 0.82F, font * 1.2F,
                         ui_theme.text_primary, 1.0F, ui_theme, 3);
    ty += font * 0.35F;
    c.Fill({tx, ty, info_rect.x1 - pad, ty + c.Px(1.0F)}, Color(ui_theme.border, 0.7F));
    ty += font * 0.5F;
    for (int i = 0; i < info.sub_count; ++i)
    {
        const RoomSubInfo& sub = info.subs[static_cast<std::size_t>(i)];
        c.CircleFilled({tx + font * 0.2F, ty + font * 0.42F}, font * 0.14F,
                       Color(ui_theme.accent, 0.9F));
        const std::string line = std::format("{}: {}", sub.tab_name, sub.info);
        ty = DrawWrappedText(c, line, tx + font * 0.62F, ty, max_w - font * 0.62F, font * 0.78F,
                             font * 1.1F, ui_theme.text_secondary, 1.0F, ui_theme, 2);
        ty += font * 0.18F;
    }
    DrawMapInfoFooter(c, st, info_rect, tx, ty, max_w, ui_theme, font, pad);
}

void DrawMapView(const Canvas& c, const DevRoomState& st, const Rect& body,
                 const ui::UITheme& ui_theme, float font)
{
    const float pad = font * 0.8F;
    const float gap = font * 1.0F;
    const Rect map_rect{body.x0, body.y0, body.x0 + body.W() * 0.60F, body.y1};
    const Rect info_rect{map_rect.x1 + gap, body.y0, body.x1, body.y1};
    DrawGameSubBox(c, map_rect, ui_theme, 0.94F);
    DrawGameSubBox(c, info_rect, ui_theme, 0.94F);
    c.Note(ProbeKind::Region, "dev_room_map", map_rect);
    c.Note(ProbeKind::Region, "dev_room_map_info", info_rect);
    const float cell =
        std::min((map_rect.W() - pad * 2.0F) / 3.0F, (map_rect.H() - pad * 2.0F) / 3.0F);
    const Rect center = RoomRect(map_rect, cell, static_cast<int>(DevRoomRoom::Arena));
    const float corridor = cell * 0.18F;
    const float center_x = (center.x0 + center.x1) * 0.5F;
    const float center_y = (center.y0 + center.y1) * 0.5F;
    const Rect vertical{center_x - corridor * 0.5F, center.y0 - cell, center_x + corridor * 0.5F,
                        center.y1 + cell};
    const Rect horizontal{center.x0 - cell, center_y - corridor * 0.5F, center.x1 + cell,
                          center_y + corridor * 0.5F};
    c.Fill(vertical, Color(ui_theme.accent_tint, 0.42F), corridor * 0.25F);
    c.Fill(horizontal, Color(ui_theme.accent_tint, 0.42F), corridor * 0.25F);
    c.Border(vertical, Color(ui_theme.border, 0.35F), c.Px(1.0F), corridor * 0.25F);
    c.Border(horizontal, Color(ui_theme.border, 0.35F), c.Px(1.0F), corridor * 0.25F);
    DrawCozyCornerArt(c, map_rect, cell, cell * 0.08F, ui_theme, font);
    for (int room = 0; room < static_cast<int>(DevRoomRoom::Count); ++room)
    {
        DrawMapRoomCard(c, st, RoomRect(map_rect, cell, room), room, ui_theme, font);
    }
    DrawMapInfoPanel(c, st, info_rect, ui_theme, font, pad);
}

Rect DrawHallSearchBox(const Canvas& c, const DevRoomState& st, const Rect& left,
                       const ui::UITheme& ui_theme, float font, float pad)
{
    const float search_h = font * 1.9F;
    const Rect search_rect{left.x0 + pad * 0.6F, left.y0 + pad * 0.6F, left.x1 - pad * 0.6F,
                           left.y0 + pad * 0.6F + search_h};
    c.Fill(search_rect, Color(ui_theme.card, 0.96F), font * 0.3F);
    c.Border(search_rect, Color(st.InActionPane() ? ui_theme.border : ui_theme.accent, 0.9F),
             c.Px(1.2F), font * 0.3F);
    const std::string search_text =
        st.search.empty() ? "Filter this hall..." : "Filter: " + st.search + "_";
    c.CircleFilled({search_rect.x0 + font * 0.85F, (search_rect.y0 + search_rect.y1) * 0.5F},
                   font * 0.32F, Color(ui_theme.accent, 0.75F));
    c.CircleFilled({search_rect.x0 + font * 0.85F, (search_rect.y0 + search_rect.y1) * 0.5F},
                   font * 0.21F,
                   Color(st.search.empty() ? ui_theme.card : ui_theme.card_active, 1.0F));
    c.Line({search_rect.x0 + font * 1.08F, search_rect.y0 + search_rect.H() * 0.62F},
           {search_rect.x0 + font * 1.32F, search_rect.y0 + search_rect.H() * 0.82F},
           Color(ui_theme.accent, 0.75F), std::max(c.Px(1.2F), font * 0.1F));
    const std::string count_pill = st.search.empty()
                                       ? std::format("{} entries", st.rows.size())
                                       : std::format("{} / {}", st.visible.size(), st.rows.size());
    const float pill_font = font * 0.76F;
    const float pill_pad_x = font * 0.45F;
    const float pill_w = MeasureUIText(c, count_pill, pill_font, ui_theme).x + (pill_pad_x * 2.0F);
    const Rect pill_rect{search_rect.x1 - pill_w - font * 0.25F, search_rect.y0 + font * 0.24F,
                         search_rect.x1 - font * 0.25F, search_rect.y1 - font * 0.24F};
    c.Fill(pill_rect, Color(ui_theme.accent_tint, st.search.empty() ? 0.48F : 0.90F), font * 0.28F);
    c.Border(pill_rect, Color(st.search.empty() ? ui_theme.border : ui_theme.accent, 0.65F),
             c.Px(1.0F), font * 0.28F);
    c.Note(ProbeKind::Region, "dev_room_match_count", pill_rect);
    const Vec2 pill_measured = MeasureUIText(c, count_pill, pill_font, ui_theme);
    DrawUIText(c,
               {pill_rect.x0 + pill_pad_x, pill_rect.y0 + (pill_rect.H() - pill_measured.y) * 0.5F},
               pill_font, st.visible.empty() ? ui_theme.danger : ui_theme.text_secondary, 1.0F,
               count_pill, ui_theme, true);
    const float text_max_w = std::max(font * 2.0F, pill_rect.x0 - (search_rect.x0 + font * 1.9F));
    DrawUIText(c,
               {search_rect.x0 + font * 1.6F,
                search_rect.y0 +
                    (search_rect.H() - MeasureUIText(c, search_text, font, ui_theme).y) * 0.5F},
               font * 0.92F, st.search.empty() ? ui_theme.text_muted : ui_theme.text_primary, 1.0F,
               FitUIText(c, search_text, font * 0.92F, text_max_w, ui_theme), ui_theme);
    return search_rect;
}

void DrawHallListRow(const Canvas& c, const DevRoomRow& row, const Rect& row_rect,
                     const ui::UITheme& ui_theme, float font, bool odd, bool selected,
                     bool action_focus)
{
    const float row_h = row_rect.H();
    if (odd)
    {
        c.Fill(row_rect, Color(ui_theme.card_active, 0.22F), font * 0.25F);
    }
    if (selected)
    {
        c.Fill(row_rect, Color(ui_theme.accent_tint, action_focus ? 0.45F : 0.95F), font * 0.25F);
        if (!action_focus)
        {
            const float bar_w = std::max(c.Px(2.0F), font * 0.14F);
            c.Fill({row_rect.x0, row_rect.y0 + font * 0.2F, row_rect.x0 + bar_w,
                    row_rect.y1 - font * 0.2F},
                   Color(ui_theme.accent, 0.95F), bar_w * 0.5F);
            c.Border(row_rect, Color(ui_theme.accent, 0.75F), c.Px(1.2F), font * 0.25F);
            DrawUIText(c, {row_rect.x0 + font * 0.3F, row_rect.y0 + (row_h - font) * 0.5F}, font,
                       ui_theme.accent, 1.0F, ">", ui_theme);
        }
    }
    Color4 text_color = ui_theme.text_secondary;
    if (row.disabled)
    {
        text_color = ui_theme.text_muted;
    }
    else if (selected)
    {
        text_color = ui_theme.text_primary;
    }
    const float list_font = font * 0.85F;
    const std::string label =
        FitUIText(c, row.label, list_font, row_rect.W() - font * 1.6F, ui_theme);
    DrawUIText(c,
               {row_rect.x0 + font * 1.1F,
                row_rect.y0 + (row_h - MeasureUIText(c, label, list_font, ui_theme).y) * 0.5F},
               list_font, text_color, 1.0F, label, ui_theme, selected && !action_focus);
}

void DrawHallList(const Canvas& c, const DevRoomState& st, const Rect& left,
                  const Rect& search_rect, const ui::UITheme& ui_theme, float font, float pad)
{
    const float list_top = search_rect.y1 + pad * 0.6F;
    const float list_bottom = left.y1 - pad * 0.6F;
    if (st.visible.empty())
    {
        DrawUIText(c, {left.x0 + pad, list_top + pad}, font, ui_theme.text_secondary, 1.0F,
                   st.search.empty() ? "No entries available" : "No matches", ui_theme);
        return;
    }
    const float row_h = (list_bottom - list_top) / kDevRoomVisibleRows;
    const int start = core::math::Clamp(
        st.list_scroll, 0, std::max(0, static_cast<int>(st.visible.size()) - kDevRoomVisibleRows));
    for (int i = 0; i < kDevRoomVisibleRows; ++i)
    {
        const int index = start + i;
        if (std::cmp_greater_equal(index, st.visible.size()))
        {
            break;
        }
        const DevRoomRow& row =
            st.rows[static_cast<std::size_t>(st.visible[static_cast<std::size_t>(index)])];
        const float y0 = list_top + row_h * static_cast<float>(i);
        const Rect row_rect{left.x0 + pad * 0.4F, y0, left.x1 - pad * 0.4F, y0 + row_h};
        DrawHallListRow(c, row, row_rect, ui_theme, font, (i % 2) != 0, index == st.list_cursor,
                        st.InActionPane());
    }
    const Rect track{left.x1 - pad * 0.7F, list_top, left.x1 - pad * 0.45F, list_bottom};
    DrawGameScrollbar(c, track, static_cast<float>(start) * row_h, list_bottom - list_top,
                      static_cast<float>(st.visible.size()) * row_h, ui_theme, 1.0F);
}

void DrawHallActions(const Canvas& c, const DevRoomState& st, const Rect& right, float actions_top,
                     float action_row_h, const ui::UITheme& ui_theme, float font, float pad)
{
    const float details_left = right.x0 + pad;
    c.Fill(Rect{details_left, actions_top - font * 0.35F, right.x1 - pad,
                actions_top - font * 0.35F + c.Px(1.0F)},
           Color(ui_theme.border, 0.8F));
    DrawUIText(c, {details_left, actions_top}, font * 0.82F, ui_theme.text_secondary, 1.0F,
               "Actions", ui_theme, true);
    float ay = actions_top + font * 1.5F;
    for (int i = 0; std::cmp_less(i, st.actions.size()); ++i)
    {
        const DevRoomActionView& action = st.actions[static_cast<std::size_t>(i)];
        const Rect ar{right.x0 + pad * 0.5F, ay, right.x1 - pad * 0.5F, ay + action_row_h};
        const bool selected = st.InActionPane() && i == st.action_cursor;
        if (selected)
        {
            c.Fill(ar, Color(ui_theme.accent_tint, 0.95F), font * 0.25F);
            c.Border(ar, Color(ui_theme.accent, 1.0F), c.Px(1.5F), font * 0.25F);
            DrawUIText(c, {ar.x0 + font * 0.3F, ay + (action_row_h - font) * 0.5F}, font,
                       ui_theme.accent, 1.0F, ">", ui_theme);
        }
        const float action_font = font * 0.82F;
        const std::string action_label =
            FitUIText(c, action.label, action_font, ar.W() - font * 1.5F, ui_theme);
        const Color4 tone =
            action.disabled ? ui_theme.text_muted : ClassifyActionTone(action.label, ui_theme);
        DrawUIText(
            c,
            {ar.x0 + font * 1.1F,
             ay + (action_row_h - MeasureUIText(c, action_label, action_font, ui_theme).y) * 0.5F},
            action_font, tone, 1.0F, action_label, ui_theme, selected);
        ay += action_row_h;
    }
}

void DrawHallView(const Canvas& c, const DevRoomState& st, const Rect& body, Device device,
                  const ui::UITheme& ui_theme, float font)
{
    const float pad = font * 0.8F;
    const float gap = font * 0.9F;
    const Rect left{body.x0, body.y0, body.x0 + body.W() * 0.42F, body.y1};
    const Rect right{left.x1 + gap, body.y0, body.x1, body.y1};
    const bool list_active = !st.InActionPane();
    DrawGameSubBox(c, left, ui_theme, list_active ? 0.97F : 0.80F);
    DrawGameSubBox(c, right, ui_theme, list_active ? 0.82F : 0.97F);
    const Rect& active_pane = list_active ? left : right;
    const float rail_w = std::max(c.Px(2.5F), font * 0.18F);
    c.Fill({active_pane.x0, active_pane.y0 + font * 0.35F, active_pane.x0 + rail_w,
            active_pane.y1 - font * 0.35F},
           Color(ui_theme.accent, 0.95F), rail_w * 0.5F);
    c.Border(active_pane, Color(ui_theme.accent, 0.72F), c.Px(1.5F), font * 0.35F);
    c.Note(ProbeKind::Region, "dev_room_list", left);
    c.Note(ProbeKind::Region, "dev_room_detail", right);
    const Rect search_rect = !st.search.empty() || (device == Device::Keyboard &&
                                                    !st.InActionPane() && st.rows.size() > 1U)
                                 ? DrawHallSearchBox(c, st, left, ui_theme, font, pad)
                                 : Rect{left.x0, left.y0, left.x1, left.y0};
    DrawHallList(c, st, left, search_rect, ui_theme, font, pad);
    const int action_count = static_cast<int>(st.actions.size());
    const float max_actions_h = right.H() * 0.58F;
    float action_row_h = font * 1.5F;
    if (action_count > 0 &&
        font * 1.7F + action_row_h * static_cast<float>(action_count) > max_actions_h)
    {
        action_row_h = std::max(font * 1.05F,
                                (max_actions_h - font * 1.7F) / static_cast<float>(action_count));
    }
    const float actions_h =
        st.actions.empty() ? 0.0F : font * 1.7F + action_row_h * static_cast<float>(action_count);
    const float actions_top = std::max(right.y0 + pad, right.y1 - pad - actions_h);
    const float details_bottom = actions_top - font * 0.6F;
    const float detail_font = font * 0.8F;
    const float line_h = font * 1.12F;
    float ty = right.y0 + pad;
    for (const std::string& line : st.details)
    {
        if (ty + line_h > details_bottom)
        {
            break;
        }
        ty = DrawWrappedText(c, line, right.x0 + pad, ty, right.W() - pad * 2.0F, detail_font,
                             line_h, ui_theme.text_primary, 1.0F, ui_theme, 1);
    }
    if (!st.actions.empty())
    {
        DrawHallActions(c, st, right, actions_top, action_row_h, ui_theme, font, pad);
    }
}

} // namespace

// ---- State bootstrap and scrolling -------------------------------------------

namespace
{
template <typename T>
void LoadIndexedCatalog(int (*count_fn)(), bool (*get_fn)(int, T&), std::vector<T>& out,
                        int start_index = 0)
{
    if (count_fn == nullptr || get_fn == nullptr)
    {
        return;
    }
    const int count = count_fn();
    for (int i = start_index; i < count; ++i)
    {
        T entry{};
        if (get_fn(i, entry))
        {
            out.push_back(entry);
        }
    }
}
} // namespace

void DevRoomInitState(DevRoomState& st, const runtime::DevRoom& svc)
{
    const Localization* saved_localization = st.localization;
    st = DevRoomState{};
    st.localization = saved_localization;
    LoadIndexedCatalog(svc.area_count, svc.area, st.areas);
    LoadIndexedCatalog(svc.scripted_count, svc.scripted, st.encounters, 1);
    LoadIndexedCatalog(svc.enemy_count, svc.enemy, st.enemies);
    LoadIndexedCatalog(svc.flag_count, svc.flag, st.flags);
    LoadIndexedCatalog(svc.asset_count, svc.asset, st.assets);
    if (svc.actor_count != nullptr && svc.actor != nullptr)
    {
        const int count = svc.actor_count();
        for (int i = 0; i < count; ++i)
        {
            runtime::DevRoomActor actor{};
            if (svc.actor(i, actor) && !actor.party && actor.in_use)
            {
                st.actors.push_back(actor);
            }
        }
    }
    if (svc.item_count != nullptr && svc.item != nullptr)
    {
        for (int category = 0; category < 5; ++category)
        {
            const int count = svc.item_count(category);
            for (int id = 1; id < count; ++id)
            {
                runtime::DevRoomItem item{};
                if (svc.item(category, id, item))
                {
                    st.items.push_back(item);
                }
            }
        }
    }
    LoadIndexedCatalog(svc.ability_count, svc.ability, st.abilities, 1);
    LoadIndexedCatalog(svc.shop_count, svc.shop, st.shops);
    LoadIndexedCatalog(svc.master_count, svc.master, st.masters);
    st.initialized = true;
    st.EnterMapView();
    st.map_room = static_cast<int>(DevRoomRoom::Arena);
    st.tab = static_cast<int>(DevRoomTab::Areas);
    RefreshAll(st, svc);
}

void DevRoomOpenRoom(DevRoomState& st, int room, const runtime::DevRoom& svc)
{
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
    EnterRoom(st, room, svc);
}

void DevRoomOpenRoomAtTab(DevRoomState& st, int room, int tab, const runtime::DevRoom& svc)
{
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
    if (tab >= 0 && tab < static_cast<int>(DevRoomTab::Count))
    {
        st.tab = tab;
        const int resolved_room = RoomForTab(tab);
        EnterRoom(st, resolved_room, svc);
        return;
    }
    EnterRoom(st, room, svc);
}

void DevRoomScroll(DevRoomState& st, const runtime::DevRoom& svc, int delta)
{
    if (st.InMapView() || st.visible.empty() || delta == 0)
    {
        return;
    }
    st.list_cursor =
        core::math::Clamp(st.list_cursor + delta, 0, static_cast<int>(st.visible.size()) - 1);
    KeepCursorVisible(st);
    RefreshSelection(st, svc);
}

// ---- Input handling -----------------------------------------------------------

namespace
{
NavMask NormalizeDevRoomNav(const TextInputEvent& text_ev, NavMask nav_fired)
{
    NavMask nav = nav_fired;
    if (text_ev.up)
    {
        nav |= Bit(NavKey::Up);
    }
    if (text_ev.down)
    {
        nav |= Bit(NavKey::Down);
    }
    if (text_ev.page_up)
    {
        nav |= Bit(NavKey::CoarsePrev);
    }
    if (text_ev.page_down)
    {
        nav |= Bit(NavKey::CoarseNext);
    }
    return nav;
}

int VerticalNavDelta(NavMask nav, int page_step)
{
    if ((nav & Bit(NavKey::Up)) != 0U)
    {
        return -1;
    }
    if ((nav & Bit(NavKey::Down)) != 0U)
    {
        return 1;
    }
    if ((nav & Bit(NavKey::CoarsePrev)) != 0U)
    {
        return -page_step;
    }
    if ((nav & Bit(NavKey::CoarseNext)) != 0U)
    {
        return page_step;
    }
    return 0;
}

bool MoveMapViewCursor(DevRoomState& st, NavMask nav, OverlayState& ov)
{
    int dx = 0;
    int dy = 0;
    if ((nav & Bit(NavKey::Left)) != 0U)
    {
        dx = -1;
    }
    else if ((nav & Bit(NavKey::Right)) != 0U)
    {
        dx = 1;
    }
    else if ((nav & Bit(NavKey::Up)) != 0U)
    {
        dy = -1;
    }
    else if ((nav & Bit(NavKey::Down)) != 0U)
    {
        dy = 1;
    }
    if (dx == 0 && dy == 0)
    {
        return false;
    }
    const int next = MoveMapRoom(st.map_room, dx, dy);
    if (next != st.map_room)
    {
        st.map_room = next;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
    }
    return true;
}

bool UpdateDevRoomMapView(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav, bool back,
                          bool confirm, const runtime::DevRoom& svc, OverlayState& ov)
{
    if (back)
    {
        return true;
    }
    for (const char ch : text_ev.text)
    {
        if (ch >= '1' && ch <= '5')
        {
            const int target_room = ch - '1';
            st.map_room = target_room;
            EnterRoom(st, target_room, svc);
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
            return false;
        }
    }
    if ((nav & (Bit(NavKey::TabNext) | Bit(NavKey::TabPrev))) != 0U)
    {
        const int delta = (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1;
        const int count = static_cast<int>(DevRoomRoom::Count);
        st.map_room = (st.map_room + delta + count) % count;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (MoveMapViewCursor(st, nav, ov))
    {
        return false;
    }
    if (confirm)
    {
        EnterRoom(st, st.map_room, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
    }
    return false;
}

void HandleActionCursorMove(DevRoomState& st, NavMask nav, OverlayState& ov)
{
    const int last = static_cast<int>(st.actions.size()) - 1;
    int next = 0;
    if ((nav & Bit(NavKey::First)) != 0U)
    {
        next = 0;
    }
    else if ((nav & Bit(NavKey::Last)) != 0U)
    {
        next = last;
    }
    else
    {
        next =
            core::math::Clamp(st.action_cursor + VerticalNavDelta(nav, kDevRoomPageStep), 0, last);
    }
    if (next != st.action_cursor)
    {
        st.action_cursor = next;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
    }
}

bool HandleActionHorizontalOrConfirm(DevRoomState& st, NavMask nav, bool confirm,
                                     const runtime::DevRoom& svc, OverlayState& ov)
{
    const DevRoomActionView action = st.actions[static_cast<std::size_t>(st.action_cursor)];
    if (action.disabled && (action.choice || (nav & Bit(NavKey::Left)) == 0U))
    {
        return false;
    }
    if ((nav & Bit(NavKey::Left)) != 0U)
    {
        if (action.choice)
        {
            CycleChoice(st, action, -1, svc);
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        }
        else
        {
            st.EnterListPane();
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Cancel);
        }
        return false;
    }
    if (action.choice && ((nav & Bit(NavKey::Right)) != 0U || confirm))
    {
        CycleChoice(st, action, 1, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (confirm)
    {
        const DevRoomRow row =
            st.rows[static_cast<std::size_t>(st.visible[static_cast<std::size_t>(st.list_cursor)])];
        return ExecuteAction(st, svc, row, action, ov) == ActionResult::Close;
    }
    return false;
}

bool UpdateDevRoomActionFocus(DevRoomState& st, NavMask nav, bool back, bool confirm,
                              const runtime::DevRoom& svc, OverlayState& ov)
{
    if (back)
    {
        st.EnterListPane();
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Cancel);
        return false;
    }
    if ((nav & (Bit(NavKey::TabNext) | Bit(NavKey::TabPrev))) != 0U)
    {
        ChangeTab(st, (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (st.actions.empty())
    {
        return false;
    }
    st.action_cursor =
        core::math::Clamp(st.action_cursor, 0, static_cast<int>(st.actions.size()) - 1);
    const int prev_cursor = st.action_cursor;
    HandleActionCursorMove(st, nav, ov);
    constexpr NavMask kVerticalMask = Bit(NavKey::Up) | Bit(NavKey::Down) |
                                      Bit(NavKey::CoarsePrev) | Bit(NavKey::CoarseNext) |
                                      Bit(NavKey::First) | Bit(NavKey::Last);
    if (st.action_cursor != prev_cursor || (nav & kVerticalMask) != 0U)
    {
        return false;
    }
    return HandleActionHorizontalOrConfirm(st, nav, confirm, svc, ov);
}

bool ApplyDevRoomSearchInput(DevRoomState& st, const TextInputEvent& text_ev,
                             const runtime::DevRoom& svc)
{
    bool changed = false;
    if (text_ev.backspace && !st.search.empty())
    {
        st.search.pop_back();
        changed = true;
    }
    for (const char ch : text_ev.text)
    {
        if (ch == '\x15' && !st.search.empty())
        {
            st.search.clear();
            changed = true;
            continue;
        }
        const auto u = static_cast<unsigned char>(ch);
        if (u >= kSearchPrintableMin && u <= kSearchPrintableMax)
        {
            st.search.push_back(ch);
            changed = true;
        }
    }
    if (changed)
    {
        st.list_cursor = 0;
        st.list_scroll = 0;
        RebuildVisible(st);
        RefreshSelection(st, svc);
    }
    return changed;
}

void UpdateDevRoomListNav(DevRoomState& st, NavMask nav, bool confirm, const runtime::DevRoom& svc,
                          OverlayState& ov)
{
    if (st.visible.empty())
    {
        return;
    }
    const int last = static_cast<int>(st.visible.size()) - 1;
    int target = 0;
    if ((nav & Bit(NavKey::First)) != 0U)
    {
        target = 0;
    }
    else if ((nav & Bit(NavKey::Last)) != 0U)
    {
        target = last;
    }
    else
    {
        target =
            core::math::Clamp(st.list_cursor + VerticalNavDelta(nav, kDevRoomVisibleRows), 0, last);
    }
    if (target != st.list_cursor)
    {
        st.list_cursor = target;
        KeepCursorVisible(st);
        RefreshSelection(st, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return;
    }
    if (!st.actions.empty() && ((nav & Bit(NavKey::Right)) != 0U || confirm))
    {
        st.EnterActionPane();
        st.action_cursor = 0;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
    }
}
} // namespace

bool UpdateDevRoom(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov)
{
    if (ov.cfg.host.game == nullptr || ov.cfg.host.game->dev_room.area_count == nullptr)
    {
        return true;
    }
    const runtime::DevRoom& svc = ov.cfg.host.game->dev_room;
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
    const NavMask nav = NormalizeDevRoomNav(text_ev, nav_fired);
    const bool back = text_ev.escape || (nav & Bit(NavKey::Back)) != 0U;
    const bool confirm = text_ev.enter || (nav & Bit(NavKey::Confirm)) != 0U;
    if (st.InMapView())
    {
        return UpdateDevRoomMapView(st, text_ev, nav, back, confirm, svc, ov);
    }
    if (st.InActionPane())
    {
        return UpdateDevRoomActionFocus(st, nav, back, confirm, svc, ov);
    }
    if (back)
    {
        st.EnterMapView();
        st.map_room = RoomForTab(st.tab);
        st.result.clear();
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Cancel);
        return false;
    }
    if ((nav & (Bit(NavKey::TabNext) | Bit(NavKey::TabPrev))) != 0U)
    {
        ChangeTab(st, (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (!ApplyDevRoomSearchInput(st, text_ev, svc))
    {
        UpdateDevRoomListNav(st, nav, confirm, svc, ov);
    }
    return false;
}

// ---- Public overlay render ---------------------------------------------------

namespace
{
void DrawDevRoomFooter(const Canvas& c, const DevRoomState& st, const Rect& footer, Device device,
                       const Keybindings& bindings, const ui::UITheme& ui_theme, float font)
{
    std::array<HintSpec, 4> commands{};
    std::size_t count = 0U;
    if (st.InMapView() || (st.InActionPane() ? st.actions.size() : st.visible.size()) > 1U)
    {
        commands[count++] = {"Navigate", {NavKey::Up, NavKey::Down}};
    }
    if (st.InMapView())
    {
        commands[count++] = {"Enter hall", {NavKey::Confirm, NavKey::Count}};
        if (device == Device::Keyboard)
        {
            commands[count++] = {.label = "Jump", .literal = "1-5"};
        }
    }
    else
    {
        if (st.InActionPane() && st.action_cursor >= 0 &&
            std::cmp_less(st.action_cursor, st.actions.size()))
        {
            const auto& action = st.actions[static_cast<std::size_t>(st.action_cursor)];
            if (!action.disabled)
            {
                commands[count++] = action.choice
                                        ? HintSpec{"Change", {NavKey::Left, NavKey::Right}}
                                        : HintSpec{"Select", {NavKey::Confirm, NavKey::Count}};
            }
        }
        else if (!st.visible.empty() && !st.actions.empty())
        {
            commands[count++] = {"Actions", {NavKey::Confirm, NavKey::Count}};
        }
        commands[count++] = {"Switch tab", {NavKey::TabPrev, NavKey::TabNext}};
    }
    commands[count++] = {st.InMapView()      ? "Close"
                         : st.InActionPane() ? "Back"
                                             : "Map",
                         {NavKey::Back, NavKey::Count}};
    Rect hints = footer;
    if (!st.result.empty())
    {
        hints.x1 -= footer.W() * 0.45F + font;
    }
    const FooterHintBarSpec spec{
        .area = hints,
        .font = font,
        .hint_font = font * 0.88F,
        .status_font = font * 0.88F,
        .alpha = 1.0F,
        .pad = 0.0F,
        .hints = std::span(commands).first(count),
        .status = {},
        .probe_name = {},
        .draw_box = false,
    };
    DrawFooterHintBar(c, spec, device, bindings, ui_theme);
    DrawFooterStatusPill(c, footer, st.result, ui_theme, font);
}
} // namespace

void DrawDevRoom(const Canvas& c, const DevRoomState& st, Device device,
                 const Keybindings& bindings, const ui::UITheme& ui_theme)
{
    const UIFrame& fr = c.Frame();
    const float font = std::min(c.FontPx(16.0F), fr.Safe().W() / 60.0F);
    const float pad = std::max(c.Px(10.0F), font * 1.35F);
    const float margin = c.Px(14.0F);
    const Rect safe = fr.Safe();
    const Rect panel{safe.x0 + margin, safe.y0 + margin, safe.x1 - margin, safe.y1 - margin};
    c.Fill(
        fr.Window(),
        Color(Color4{ui_theme.backdrop.r, ui_theme.backdrop.g, ui_theme.backdrop.b, 1.0F}, 1.0F));
    DrawThemedPanel(c, panel, ui_theme, 0.98F, font * 0.45F);
    c.Note(ProbeKind::Region, "dev_room", panel);
    const float header_bottom = DrawDevRoomHeader(c, panel, st, ui_theme, font, pad);
    const Rect footer{panel.x0 + pad, panel.y1 - pad - font * 1.6F, panel.x1 - pad, panel.y1 - pad};
    const Rect inner{panel.x0 + pad, header_bottom, panel.x1 - pad, footer.y0 - font * 0.5F};
    if (st.InMapView())
    {
        DrawMapView(c, st, inner, ui_theme, font);
    }
    else
    {
        const Rect tabs{inner.x0, inner.y0, inner.x1, inner.y0 + font * 1.8F};
        DrawTabStrip(c, st, tabs, ui_theme, font);
        const Rect body{inner.x0, tabs.y1 + font * 0.6F, inner.x1, inner.y1};
        DrawHallView(c, st, body, device, ui_theme, font);
    }
    DrawDevRoomFooter(c, st, footer, device, bindings, ui_theme, font);
}

// NOLINTEND(readability-magic-numbers, readability-math-missing-parentheses)

} // namespace ui

// ---- Overlay entry and mode integration ---------------------------------------

namespace ui::detail
{

void OpenDevRoom(OverlayState& ov, int room, int tab)
{
    const Settings* settings = ov.cfg.host.settings;
    const runtime::DevRoom* svc =
        ov.cfg.host.game != nullptr ? &ov.cfg.host.game->dev_room : nullptr;
    if (AssistsLocked(ov))
    {
        PushToast(ov,
                  ov.cfg.host.vanilla ? "Dev Room is unavailable in vanilla mode"
                                      : "Dev Room is disabled in Hardcore mode",
                  ActiveTheme(ov).danger);
        return;
    }
    if (settings == nullptr || !settings->developer_mode || svc == nullptr ||
        svc->area_count == nullptr)
    {
        PushToast(ov, "Dev Room unavailable (developer mode required)", ActiveTheme(ov).danger);
        return;
    }
    if (svc->load_catalog != nullptr && ov.cfg.host.disc != nullptr)
    {
        svc->load_catalog(ov.cfg.host.disc);
    }
    ov.dev_room.localization = &ov.localization;
    ui::DevRoomInitState(ov.dev_room, *svc);
    if (tab >= 0)
    {
        ui::DevRoomOpenRoomAtTab(ov.dev_room, room, tab, *svc);
    }
    else if (room >= 0)
    {
        ui::DevRoomOpenRoom(ov.dev_room, room, *svc);
    }
    EnsureSkinAtlasLoaded(ov);
    SetMode(ov, OverlayMode::DevRoom);
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(true);
    }
}

void DrawForcedDevRoomCapture(OverlayState& ov, std::string_view surface)
{
    ov.dev_room.localization = &ov.localization;
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->dev_room.area_count != nullptr)
    {
        ui::DevRoomInitState(ov.dev_room, ov.cfg.host.game->dev_room);
        const auto& names = kTabNames;
        const auto tab = std::ranges::find(names, surface);
        if (tab != names.end())
        {
            ui::DevRoomOpenRoomAtTab(ov.dev_room, 0, static_cast<int>(tab - names.begin()),
                                     ov.cfg.host.game->dev_room);
        }
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::Canvas c(ov.active_backend, CurrentFrame(ov));
    ui::DrawDevRoom(c, ov.dev_room, ActiveDevice(ov), ov.bindings, ActiveTheme(ov));
}

void DrawDevRoomMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::DevRoom || ov.active_backend == nullptr)
    {
        return;
    }
    ov.dev_room.localization = &ov.localization;
    EnsureSkinAtlasLoaded(ov);
    const float wheel = ov.active_backend->Input().mouse_wheel;
    if (wheel != 0.0F && ov.cfg.host.game != nullptr)
    {
        constexpr int kWheelStep = 3;
        ui::DevRoomScroll(ov.dev_room, ov.cfg.host.game->dev_room,
                          wheel > 0.0F ? -kWheelStep : kWheelStep);
    }
    if (ui::UpdateDevRoom(ov.dev_room, ov.active_backend->ConsumeTextInput(), ov.nav_fired, ov))
    {
        if (ov.dev_room.InMapView())
        {
            CloseMenuTool(ov);
        }
        else if (ov.mode == OverlayMode::DevRoom)
        {
            CloseAllMenus(ov);
        }
        return;
    }
    ui::DrawDevRoom(ui::Canvas(ov.active_backend, CurrentFrame(ov)), ov.dev_room, ActiveDevice(ov),
                    ov.bindings, ActiveTheme(ov));
}

} // namespace ui::detail
