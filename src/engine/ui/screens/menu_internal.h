#pragma once

#include "engine/core/math/math.h"
#include "engine/ui/screens/menu.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <string_view>

namespace ui::detail
{

inline constexpr float kFont = 16.0F;
inline constexpr float kHalf = 0.5F;
inline constexpr float kDouble = 2.0F;
inline constexpr float kRowBoundaryEpsilon = 0.01F;
inline constexpr float kRadiusFrac = 0.45F;
inline constexpr float kHeaderFontScale = 0.85F;
inline constexpr float kHelpFontScale = 0.86F;
inline constexpr float kFooterFontScale = 0.88F;

struct MenuFocus
{
    std::string_view help;
    const char* confirm = nullptr;
    const char* secondary = nullptr;
    bool adjustable = false;
    bool numeric_slider = false;
};

[[nodiscard]] MenuFocus DescribeFocus(const Model& model, const MenuState& st);
[[nodiscard]] const char* GridActionLabel(const Model& model, const MenuState& st, int index);

struct StyleMetrics
{
    float row_h;
    float header_h;
    float tab_step;
    float tab_h;
    float title_h;
    float cursor_inset;
    float slider_frac;
    float scrim_alpha;
    float card_thumb_ratio;
    float rail_pad_frac;
    float rail_max_frac;
    float help_font_scale;
    float footer_font_scale;
    float header_font_scale;
};

inline constexpr StyleMetrics kGameMetrics = {1.95F, 1.55F, 1.95F, 1.75F, 1.85F, 2.15F, 0.24F,
                                              0.42F, 0.52F, 0.0F,  0.33F, 1.0F,  1.0F,  1.0F};
inline constexpr StyleMetrics kModernMetrics = {2.4F,
                                                1.85F,
                                                2.5F,
                                                2.3F,
                                                2.2F,
                                                2.45F,
                                                0.30F,
                                                0.55F,
                                                0.58F,
                                                2.4F,
                                                1.0F,
                                                kHelpFontScale,
                                                kFooterFontScale,
                                                kHeaderFontScale};

[[nodiscard]] inline const StyleMetrics& MetricsFor(bool game_style) noexcept
{
    return game_style ? kGameMetrics : kModernMetrics;
}

[[nodiscard]] inline float RowHeight(const Row& r, float f, bool game_style,
                                     float row_scale = 1.0F) noexcept
{
    if (!r.visible)
    {
        return 0.0F;
    }
    const StyleMetrics& sm = MetricsFor(game_style);
    constexpr float kPackRowEm = 1.75F;
    const float row_h = game_style && !r.pack.type.empty() ? kPackRowEm : sm.row_h;
    const float h = (r.kind == Row::Kind::Header ? sm.header_h : row_h) * f * row_scale;
    return game_style ? std::ceil(h) : h;
}

[[nodiscard]] inline int FirstFocusable(std::span<const Row> rows)
{
    const auto it = std::ranges::find_if(rows, [](const Row& r) { return r.Focusable(); });
    return it == rows.end() ? 0 : static_cast<int>(it - rows.begin());
}

[[nodiscard]] inline int ActiveTabIndex(const Model& model, const MenuState& st) noexcept
{
    int index = model.TabIndex(st.tab_id);
    if (index < 0)
    {
        index = model.TabIndex(model.tab_id);
    }
    if (index < 0 && model.tab_count > 0)
    {
        index = 0;
    }
    return std::max(0, std::min(index, std::max(0, model.tab_count - 1)));
}

template <typename ModelT> [[nodiscard]] auto& ActiveRows(ModelT& model, const MenuState& st)
{
    if (model.in_subpage)
    {
        return model.sub_rows;
    }
    if (model.tab_count <= 0)
    {
        return model.sub_rows;
    }
    const int tab = ActiveTabIndex(model, st);
    return model[static_cast<std::size_t>(tab)].rows;
}

[[nodiscard]] inline int ActiveFocusIndex(const Model& model, const MenuState& st)
{
    const PageFrame& frame = st.CurrentFrame();
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        const int count = static_cast<int>(model.grid.cards.size());
        return count <= 0 ? 0 : core::math::Clamp(frame.focus_index, 0, count - 1);
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    if (rows.empty())
    {
        return 0;
    }
    const int clamped = core::math::Clamp(frame.focus_index, 0, static_cast<int>(rows.size()) - 1);
    return rows[static_cast<std::size_t>(clamped)].Focusable() ? clamped : FirstFocusable(rows);
}

[[nodiscard]] inline float ActiveMenuScroll(const Model& model, const MenuState& st) noexcept
{
    (void)model;
    return st.CurrentFrame().scroll;
}

[[nodiscard]] inline float ScrollToFitRow(std::span<const Row> rows, int index, float bottom,
                                          const Layout& lay, bool game_style)
{
    float top = 0.0F;
    for (int i = 0; i < index && top + lay.row_area.H() + kRowBoundaryEpsilon < bottom; ++i)
    {
        top += RowHeight(rows[static_cast<std::size_t>(i)], lay.font, game_style, lay.row_scale);
    }
    return top;
}

[[nodiscard]] float GameCursorWidth(const ui::UITheme& ui_theme);
void LayoutPanels(const Canvas& c, const Model& model, const MenuState& st, Layout& lay,
                  const ui::UITheme& ui_theme);
void LayoutGrid(Layout& lay, const GridModel& grid, bool has_sub_header, bool game_style);
void LayoutRows(const Canvas& c, std::span<const Row> rows, float scroll, Layout& lay,
                bool has_sub_header, const ui::UITheme& ui_theme);
void LayoutDialog(const Canvas& c, const MenuState& st, Layout& lay, const ui::UITheme& ui_theme);
[[nodiscard]] Rect ResolveFocusedRect(const Layout& lay, const Model& model,
                                      const MenuState& st) noexcept;

[[nodiscard]] Layout& EnsureCacheBuffer(const MenuState& st);
[[nodiscard]] bool CachedLayoutMatches(const MenuState::CachedLayout& cache, const Canvas& c,
                                       const Model& model, const MenuState& st,
                                       const ui::UITheme& ui_theme) noexcept;
void ComputeLayoutInto(const Canvas& c, const Model& model, const MenuState& st,
                       const ui::UITheme& ui_theme, Layout& lay);

} // namespace ui::detail
