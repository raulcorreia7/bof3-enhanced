#include "ui/screens/menu.h"

#include "base/build_info.h"
#include "base/math/math.h"
#include "engine/hud_layout.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "runtime/ui_skin.h"
#include "ui/screens/widescreen_gap.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kFont = 16.0F;
constexpr float kGameGlyphBaseH = 12.0F;
constexpr float kArrowW = 1.5F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kPanelMarginPx = 14.0F;
constexpr float kPanelPadPx = 14.0F;
constexpr float kPanelMaxWidthPx = 1040.0F;
constexpr int kWheelScrollRows = 3;
constexpr float kRowBoundaryEpsilon = 0.01F;
constexpr float kFooterHeightFrac = 1.7F;
constexpr float kHelpHeightFrac = 1.55F;
constexpr float kRowInnerPadFrac = 0.8F;
constexpr float kTrackTopFrac = 0.4F;
constexpr float kTrackBottomFrac = 0.6F;
constexpr float kDialogMaxWidthFrac = 0.8F;
constexpr float kDialogWidthFontMult = 30.0F;
constexpr float kDialogPadXFrac = 2.0F;
constexpr float kDialogLineHeightFrac = 1.4F;
constexpr float kDialogChromeHeightFrac = 5.6F;
constexpr float kDialogBtnGapFrac = 3.0F;
constexpr float kDialogBtnOffsetFrac = 3.4F;
constexpr float kDialogBtnHeightFrac = 2.4F;
constexpr float kRadiusFrac = 0.45F;
constexpr float kGridBarHeightFrac = 2.1F;
constexpr float kGridGapFrac = 0.6F;
constexpr float kTitleOffsetXFrac = 0.4F;
constexpr float kTitleOffsetYFrac = 0.3F;
constexpr float kTabTextOffsetXFrac = 0.8F;
constexpr float kGameTabPadPx = 4.0F;
constexpr float kGameIconSizePx = 8.0F;
constexpr float kGameCursorClearancePx = 7.0F;
constexpr float kGameColumnGapFrac = 0.6F;
constexpr float kHeaderFontScale = 0.85F;
constexpr float kBadgeFontScale = 0.72F;
constexpr float kHelpFontScale = 0.86F;
constexpr float kFooterFontScale = 0.88F;
constexpr std::size_t kSearchTypingHintCount = 2U;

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

constexpr StyleMetrics kGameMetrics = {1.95F, 1.55F, 1.95F, 1.75F, 1.85F, 2.15F, 0.24F,
                                       0.42F, 0.52F, 0.0F,  0.33F, 1.0F,  1.0F,  1.0F};
constexpr StyleMetrics kModernMetrics = {2.4F,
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

const StyleMetrics& MetricsFor(bool game_style) noexcept
{
    return game_style ? kGameMetrics : kModernMetrics;
}

constexpr std::size_t kTabIconPlay = 6U;
constexpr std::size_t kTabIconGameplay = 9U;
constexpr std::size_t kTabIconDisplay = 10U;
constexpr std::size_t kTabIconSound = 15U;
constexpr std::size_t kTabIconControls = 8U;
constexpr std::size_t kTabIconDeveloper = 14U;
constexpr std::array<std::size_t, kMaxMenuTabs> kTabIconIds = {
    kTabIconPlay,  kTabIconGameplay, kTabIconDisplay,
    kTabIconSound, kTabIconControls, kTabIconDeveloper,
};

Rect ClipRect(const Rect& r, const Rect& to) noexcept
{
    return {std::max(r.x0, to.x0), std::max(r.y0, to.y0), std::min(r.x1, to.x1),
            std::min(r.y1, to.y1)};
}

float RowHeight(const Row& r, float f, bool game_style) noexcept
{
    if (!r.visible)
    {
        return 0.0F;
    }
    const StyleMetrics& sm = MetricsFor(game_style);
    const float h = (r.kind == Row::Kind::Header ? sm.header_h : sm.row_h) * f;
    return game_style ? std::ceil(h) : h;
}

int FirstFocusable(std::span<const Row> rows)
{
    const auto it = std::ranges::find_if(rows, [](const Row& r) { return r.Focusable(); });
    return it == rows.end() ? 0 : static_cast<int>(it - rows.begin());
}

int LastFocusable(std::span<const Row> rows)
{
    const auto it = std::ranges::find_if(rows.rbegin(), rows.rend(), &Row::Focusable);
    return it == rows.rend() ? 0 : static_cast<int>(rows.rend() - it - 1);
}

int StepFocusable(std::span<const Row> rows, int from, int dir)
{
    const int n = static_cast<int>(rows.size());
    if (n <= 0 || dir == 0)
    {
        return from;
    }
    for (int step = 1; step <= n; ++step)
    {
        const int i = (((from + (dir * step)) % n) + n) % n;
        if (rows[static_cast<std::size_t>(i)].Focusable())
        {
            return i;
        }
    }
    return from;
}

int ActiveTabIndex(const Model& model, const MenuState& st) noexcept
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

template <typename ModelT> auto& ActiveRows(ModelT& model, const MenuState& st)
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

int& ActiveFocusRef(MenuState& st) noexcept
{
    return st.CurrentFrame().focus_index;
}

float& ActiveScrollRef(MenuState& st) noexcept
{
    return st.CurrentFrame().scroll;
}

int ActiveFocusIndex(const Model& model, const MenuState& st)
{
    const PageFrame& frame = st.CurrentFrame();
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        const int count = static_cast<int>(model.grid.cards.size());
        return count <= 0 ? 0 : core::Clamp(frame.focus_index, 0, count - 1);
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    if (rows.empty())
    {
        return 0;
    }
    const int clamped = core::Clamp(frame.focus_index, 0, static_cast<int>(rows.size()) - 1);
    return rows[static_cast<std::size_t>(clamped)].Focusable() ? clamped : FirstFocusable(rows);
}

float ActiveMenuScroll(const Model& model, const MenuState& st) noexcept
{
    (void)model;
    return st.CurrentFrame().scroll;
}

struct VisibleRowMeasure
{
    std::size_t row_idx = 0U;
    Rect full{};
    float value_text_w = 0.0F;
    float label_w = 0.0F;
    float raw_label_w = 0.0F;
    float badge_w = 0.0F;
    std::string detail_text{};
    bool has_detail_text = false;
};

float RowBadgeWidth(const Canvas& c, const Row& r, float font)
{
    return MeasureBadgeList(c, r.badges, font * kBadgeFontScale);
}

float ValueTextWidth(const Canvas& c, const Row& r, float f, const ui::UITheme& ui_theme,
                     std::string* detail_out = nullptr, bool* has_detail_out = nullptr)
{
    if (r.kind != Row::Kind::Value)
    {
        float dw = 0.0F;
        if (r.detail)
        {
            std::string detail = r.detail();
            dw = MeasureUIText(c, detail, f, ui_theme).x;
            if (detail_out != nullptr)
            {
                *detail_out = std::move(detail);
            }
            if (has_detail_out != nullptr)
            {
                *has_detail_out = true;
            }
        }
        const bool has_arrow = r.kind == Row::Kind::Link || r.kind == Row::Kind::Expander;
        return has_arrow ? dw + (f * kArrowW) : dw;
    }
    float w = 0.0F;
    if (r.options.empty())
    {
        for (const int v : {r.min, r.max})
        {
            w = std::max(w, MeasureUIText(c, r.ValueText(v), f, ui_theme, true).x);
        }
        return w;
    }
    for (const std::string& o : r.options)
    {
        w = std::max(w, MeasureUIText(c, o, f, ui_theme, true).x);
    }
    return w;
}

std::vector<std::string> WrapText(const Canvas& c, const std::string& text, float f, float max_w,
                                  const ui::UITheme& ui_theme)
{
    std::vector<std::string> lines;
    std::istringstream words(text);
    std::string word;
    std::string line;
    while (words >> word)
    {
        std::string next = line;
        if (!next.empty())
        {
            next += ' ';
        }
        next += word;
        if (!line.empty() && MeasureUIText(c, next, f, ui_theme).x > max_w)
        {
            lines.push_back(std::move(line));
            line = std::move(word);
        }
        else
        {
            line = std::move(next);
        }
    }
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
    return lines;
}

bool HasNav(NavMask fired, NavKey k) noexcept
{
    return (fired & Bit(k)) != 0U;
}

int NavDelta(NavMask fired, NavKey neg, NavKey pos) noexcept
{
    return (HasNav(fired, pos) ? 1 : 0) - (HasNav(fired, neg) ? 1 : 0);
}

void EmitSfx(runtime::SkinSfxID* sfx_out, runtime::SkinSfxID id) noexcept
{
    if (sfx_out != nullptr)
    {
        *sfx_out = id;
    }
}

void OpenDialog(MenuState& st, std::string text, std::function<void()> run,
                runtime::SkinSfxID* sfx_out)
{
    st.OpenDialog(std::move(text), std::move(run));
    EmitSfx(sfx_out, runtime::SkinSfxID::Open);
}

Result RunRowAction(Row& r, MenuState& st, runtime::SkinSfxID* sfx_out)
{
    if (!r.run)
    {
        return Result::None;
    }
    if (!r.confirm.empty())
    {
        OpenDialog(st, r.confirm, r.run, sfx_out);
        return Result::None;
    }
    if (r.kind == Row::Kind::Link)
    {
        st.CurrentFrame().focus_key = std::string(r.StableID());
    }
    // Acknowledge the press before running actions that may rebuild the page,
    // close the menu, or wait on a backend operation.
    runtime::SkinSfxID sfx = runtime::SkinSfxID::Confirm;
    if (r.kind == Row::Kind::Link)
    {
        sfx = runtime::SkinSfxID::Open;
    }
    else if (r.kind == Row::Kind::Expander)
    {
        sfx = runtime::SkinSfxID::Toggle;
    }
    EmitSfx(sfx_out, sfx);
    r.run();
    return Result::Changed;
}

Result ActivateRow(Row& r, int row_index, MenuState& st, runtime::SkinSfxID* sfx_out)
{
    if (!r.enabled)
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Error);
        return Result::None;
    }
    if (r.IsEditableValue())
    {
        if (st.IsEditingRow(row_index))
        {
            st.ClearEdit();
            EmitSfx(sfx_out, runtime::SkinSfxID::Confirm);
            return Result::None;
        }
        st.BeginEdit(row_index, r.get());
        EmitSfx(sfx_out, runtime::SkinSfxID::Open);
        return Result::None;
    }
    if (r.IsToggle() && r.get && r.set)
    {
        r.set(r.get() == 0 ? 1 : 0);
        EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
        return Result::Changed;
    }
    return r.kind == Row::Kind::Value ? Result::None : RunRowAction(r, st, sfx_out);
}

Result AdjustRow(Row& r, int dir, runtime::SkinSfxID* sfx_out, int mult = 1)
{
    if (!r.enabled || r.kind != Row::Kind::Value || !r.get || !r.set)
    {
        return Result::None;
    }
    const int cur = r.get();
    const std::int64_t effective_mult = r.options.empty() ? std::max(1, mult) : 1;
    const std::int64_t step = std::max(1, r.step);
    const std::int64_t delta = static_cast<std::int64_t>(dir) * step * effective_mult;
    const auto next64 =
        core::Clamp<std::int64_t>(static_cast<std::int64_t>(cur) + delta, r.HardMin(), r.HardMax());
    const auto next = static_cast<int>(next64);
    if (next == cur)
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Error);
        return Result::None;
    }
    r.set(next);
    EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
    return Result::Changed;
}

void ClampFocus(MenuState& st, const Model& model)
{
    if (model.tab_count <= 0)
    {
        return;
    }
    if (model.TabIndex(st.tab_id) < 0)
    {
        st.tab_id = model[static_cast<std::size_t>(ActiveTabIndex(model, st))].id;
    }
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        const int cards = static_cast<int>(model.grid.cards.size());
        PageFrame& frame = st.CurrentFrame();
        frame.focus_index = cards <= 0 ? 0 : core::Clamp(frame.focus_index, 0, cards - 1);
        const int actions = static_cast<int>(model.grid.actions.size());
        st.grid_action = actions <= 0 ? 0 : core::Clamp(st.grid_action, 0, actions - 1);
        return;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    int& focus = ActiveFocusRef(st);
    if (rows.empty())
    {
        focus = 0;
        return;
    }
    focus = core::Clamp(focus, 0, static_cast<int>(rows.size()) - 1);
    if (!rows[static_cast<std::size_t>(focus)].Focusable())
    {
        focus = FirstFocusable(rows);
    }
}

void SyncFocusKey(const Model& model, MenuState& st)
{
    PageFrame& frame = st.CurrentFrame();
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        if (!model.grid.cards.empty())
        {
            const auto index = static_cast<std::size_t>(
                core::Clamp(frame.focus_index, 0, static_cast<int>(model.grid.cards.size()) - 1));
            frame.focus_key = model.grid.cards[index].id;
        }
        return;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    if (rows.empty())
    {
        frame.focus_key.clear();
        return;
    }
    const auto index = static_cast<std::size_t>(
        core::Clamp(frame.focus_index, 0, static_cast<int>(rows.size()) - 1));
    if (rows[index].Focusable())
    {
        frame.focus_key = std::string(rows[index].StableID());
    }
    else
    {
        frame.focus_key.clear();
    }
}

bool SwitchTab(MenuState& st, const Model& model, int to)
{
    if (model.tab_count <= 0)
    {
        return false;
    }
    const int max_tab = model.tab_count - 1;
    const int next = core::Clamp(to, 0, max_tab);
    const Tab& tab = model[static_cast<std::size_t>(next)];
    if (tab.id == st.tab_id)
    {
        return false;
    }
    st.SetTab(tab.id, tab.root_page);
    ClampFocus(st, model);
    return true;
}

float ScrollToFitRow(std::span<const Row> rows, int index, float bottom, const Layout& lay,
                     bool game_style)
{
    float top = 0.0F;
    for (int i = 0; i < index && top + lay.row_area.H() + kRowBoundaryEpsilon < bottom; ++i)
    {
        top += RowHeight(rows[static_cast<std::size_t>(i)], lay.font, game_style);
    }
    return top;
}

void KeepFocusVisible(const Layout& lay, const Model& model, MenuState& st, bool game_style)
{
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        return;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    if (rows.empty())
    {
        return;
    }
    const int focus = ActiveFocusRef(st);
    float& scroll = ActiveScrollRef(st);
    float y = 0.0F;
    for (int i = 0; i < focus; ++i)
    {
        y += RowHeight(rows[static_cast<std::size_t>(i)], lay.font, game_style);
    }
    if (y < scroll)
    {
        scroll = focus == FirstFocusable(rows) ? 0.0F : y;
        return;
    }

    // LayoutRows snaps the old scroll offset to a row boundary after a resize.
    if (lay.rows.empty() || focus > lay.rows.back().index)
    {
        // Advance only by complete rows until the focused row fits.
        const float h = RowHeight(rows[static_cast<std::size_t>(focus)], lay.font, game_style);
        scroll = ScrollToFitRow(rows, focus, y + h, lay, game_style);
    }
}

Result NavigateDialog(MenuState& st, NavMask fired, runtime::SkinSfxID* sfx_out)
{
    const bool move_prev = HasNav(fired, NavKey::Left) || HasNav(fired, NavKey::Up);
    const bool move_next = HasNav(fired, NavKey::Right) || HasNav(fired, NavKey::Down);
    if (move_prev != move_next)
    {
        const int next = move_next ? 1 : 0;
        if (next != st.dialog_btn)
        {
            st.dialog_btn = next;
            EmitSfx(sfx_out, runtime::SkinSfxID::Move);
        }
    }
    const bool back = HasNav(fired, NavKey::Back);
    if (!back && !HasNav(fired, NavKey::Confirm))
    {
        return Result::None;
    }
    const bool accept = !back && st.dialog_btn == 1;
    // Reset and title actions can clear the menu while the callback is running.
    auto run = st.CloseDialog();
    if (accept && run)
    {
        // Feedback precedes the action so destructive or slow callbacks never
        // delay the confirmation cue.
        EmitSfx(sfx_out, runtime::SkinSfxID::Decide);
        run();
        return Result::Changed;
    }
    EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
    return Result::None;
}

int ResolveGridActionIndex(const GridModel& grid, const MenuState& st, int action_override) noexcept
{
    const int max_action = static_cast<int>(grid.actions.size()) - 1;
    return action_override >= 0 ? core::Clamp(action_override, 0, max_action)
                                : core::Clamp(st.grid_action, 0, max_action);
}

bool TryOpenGridConfirm(const GridModel& grid, MenuState& st, const GridCard& card, int card_index,
                        int action_index, runtime::SkinSfxID* sfx_out)
{
    const GridAction& action = grid.actions[static_cast<std::size_t>(action_index)];
    if (!action.confirm)
    {
        return false;
    }
    std::string prompt = action.confirm(card, card_index + 1);
    if (prompt.empty())
    {
        return false;
    }
    OpenDialog(
        st, std::move(prompt),
        [fn = grid.run, card_index, action_index]()
        {
            if (fn)
            {
                fn(card_index, action_index);
            }
        },
        sfx_out);
    return true;
}

Result RunGridAction(const Model& model, MenuState& st, runtime::SkinSfxID* sfx_out,
                     int action_override = -1)
{
    const GridModel& grid = model.grid;
    if (grid.actions.empty() || grid.cards.empty())
    {
        return Result::None;
    }
    const int action_index = ResolveGridActionIndex(grid, st, action_override);
    const int card_index =
        core::Clamp(st.CurrentFrame().focus_index, 0, static_cast<int>(grid.cards.size()) - 1);
    const GridCard& card = grid.cards[static_cast<std::size_t>(card_index)];
    const GridAction& action = grid.actions[static_cast<std::size_t>(action_index)];
    if (action.enabled && !action.enabled(card))
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Error);
        return Result::None;
    }
    if (TryOpenGridConfirm(grid, st, card, card_index, action_index, sfx_out))
    {
        return Result::None;
    }
    EmitSfx(sfx_out, runtime::SkinSfxID::Decide);
    if (grid.run)
    {
        grid.run(card_index, action_index);
    }
    return Result::Changed;
}

Result NavigateGrid(const Model& model, MenuState& st, NavMask fired, runtime::SkinSfxID* sfx_out)
{
    const GridModel& grid = model.grid;
    const int count = static_cast<int>(grid.cards.size());
    if (count <= 0)
    {
        return Result::None;
    }
    const int cols = std::max(1, grid.columns);
    const int rows = std::max(1, (count + cols - 1) / cols);
    const int prev = st.CurrentFrame().focus_index;
    const int prev_col = prev % cols;
    const int prev_row = prev / cols;
    const int next_col =
        core::Clamp(prev_col + NavDelta(fired, NavKey::Left, NavKey::Right), 0, cols - 1);
    const int next_row =
        core::Clamp(prev_row + NavDelta(fired, NavKey::Up, NavKey::Down), 0, rows - 1);
    const int candidate = (next_row * cols) + next_col;
    st.CurrentFrame().focus_index = core::Clamp(candidate, 0, count - 1);
    if (st.CurrentFrame().focus_index != prev)
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    if (const int act_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext); act_dir != 0)
    {
        const int actions = static_cast<int>(grid.actions.size());
        if (actions > 0)
        {
            const int next_act = core::PosMod(st.grid_action + act_dir, actions);
            if (next_act != st.grid_action)
            {
                st.grid_action = next_act;
                EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
            }
        }
    }
    if (HasNav(fired, NavKey::Secondary))
    {
        return RunGridAction(model, st, sfx_out, grid.destructive_action);
    }
    if (HasNav(fired, NavKey::Search))
    {
        return RunGridAction(model, st, sfx_out, grid.alternate_action);
    }
    return HasNav(fired, NavKey::Confirm) ? RunGridAction(model, st, sfx_out) : Result::None;
}

Result HandleBackAction(Model& model, MenuState& st, runtime::SkinSfxID* sfx_out)
{
    EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
    if (st.IsEditing())
    {
        std::vector<Row>& rows = ActiveRows(model, st);
        if (st.editing_row >= 0 && std::cmp_less(st.editing_row, rows.size()))
        {
            Row& edited = rows[static_cast<std::size_t>(st.editing_row)];
            if (edited.set)
            {
                edited.set(st.edit_initial_value);
            }
        }
        st.ClearEdit();
        return Result::Changed;
    }
    if (model.in_subpage)
    {
        st.PopPage();
        return Result::None;
    }
    return Result::Close;
}

void MoveRowFocus(std::span<const Row> rows, MenuState& st, NavMask fired,
                  runtime::SkinSfxID* sfx_out)
{
    int& focus = ActiveFocusRef(st);
    int next = focus;
    if (HasNav(fired, NavKey::First))
    {
        next = FirstFocusable(rows);
    }
    else if (HasNav(fired, NavKey::Last))
    {
        next = LastFocusable(rows);
    }
    else if (const int dir = NavDelta(fired, NavKey::Up, NavKey::Down); dir != 0)
    {
        next = StepFocusable(rows, focus, dir);
    }
    if (next != focus)
    {
        st.ClearEdit();
        focus = next;
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
}

Result NavigateRowHorizontally(Model& model, MenuState& st, Row* focused_row, NavMask fired,
                               runtime::SkinSfxID* sfx_out)
{
    const int h_dir = NavDelta(fired, NavKey::Left, NavKey::Right);
    if (h_dir != 0 && focused_row != nullptr && focused_row->kind == Row::Kind::Expander &&
        focused_row->enabled)
    {
        if (h_dir > 0 && !focused_row->expanded)
        {
            return RunRowAction(*focused_row, st, sfx_out);
        }
        if (h_dir < 0 && focused_row->expanded)
        {
            return RunRowAction(*focused_row, st, sfx_out);
        }
    }
    if (h_dir < 0)
    {
        if (model.in_subpage)
        {
            return HandleBackAction(model, st, sfx_out);
        }
        st.in_tabs = true;
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    return Result::None;
}

Result NavigateEditingRow(std::vector<Row>& rows, MenuState& st, NavMask fired,
                          runtime::SkinSfxID* sfx_out)
{
    if (st.editing_row < 0 || !std::cmp_less(st.editing_row, rows.size()) ||
        !rows[static_cast<std::size_t>(st.editing_row)].IsEditableValue())
    {
        st.ClearEdit();
        return Result::None;
    }
    Row& row = rows[static_cast<std::size_t>(st.editing_row)];
    if (HasNav(fired, NavKey::Confirm))
    {
        st.ClearEdit();
        EmitSfx(sfx_out, runtime::SkinSfxID::Confirm);
        return Result::None;
    }
    if (const int c_dir = NavDelta(fired, NavKey::CoarsePrev, NavKey::CoarseNext); c_dir != 0)
    {
        constexpr int kCoarseMinMult = 5;
        return AdjustRow(row, c_dir, sfx_out, std::max(kCoarseMinMult, st.step_multiplier));
    }
    if (const int h_dir = NavDelta(fired, NavKey::Left, NavKey::Right); h_dir != 0)
    {
        return AdjustRow(row, h_dir, sfx_out, st.step_multiplier);
    }
    return Result::None;
}

Result NavigateRowList(Model& model, MenuState& st, NavMask fired, runtime::SkinSfxID* sfx_out)
{
    std::vector<Row>& rows = ActiveRows(model, st);
    Row* row = nullptr;
    int focus = 0;
    if (!rows.empty())
    {
        MoveRowFocus(rows, st, fired, sfx_out);
        focus = ActiveFocusRef(st);
        row = &rows[static_cast<std::size_t>(focus)];
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        return row != nullptr && row->Focusable() ? ActivateRow(*row, focus, st, sfx_out)
                                                  : Result::None;
    }
    if (HasNav(fired, NavKey::Secondary) && row != nullptr && row->secondary_run)
    {
        row->secondary_run();
        EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
        return Result::Changed;
    }
    if ((fired & (Bit(NavKey::Up) | Bit(NavKey::Down) | Bit(NavKey::First) | Bit(NavKey::Last))) !=
        0U)
    {
        return Result::None;
    }
    return NavigateRowHorizontally(model, st, row, fired, sfx_out);
}

Result NavigateTabs(Model& model, MenuState& st, NavMask fired, runtime::SkinSfxID* sfx_out)
{
    const int current = ActiveTabIndex(model, st);
    int to = current + NavDelta(fired, NavKey::Up, NavKey::Down);
    if (HasNav(fired, NavKey::First))
    {
        to = 0;
    }
    else if (HasNav(fired, NavKey::Last))
    {
        to = std::max(0, model.tab_count - 1);
    }
    if (to != current && SwitchTab(st, model, to))
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    if (HasNav(fired, NavKey::Right) || HasNav(fired, NavKey::Confirm))
    {
        st.in_tabs = false;
        EmitSfx(sfx_out, runtime::SkinSfxID::Confirm);
    }
    return Result::None;
}

Result NavigateListPage(Model& model, MenuState& st, MenuInteraction interaction, NavMask fired,
                        runtime::SkinSfxID* sfx_out)
{
    if (!model.in_subpage)
    {
        if (HasNav(fired, NavKey::Search) && model.open_search)
        {
            model.open_search();
            EmitSfx(sfx_out, runtime::SkinSfxID::Open);
            return Result::Changed;
        }
        if (const int tab_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext); tab_dir != 0)
        {
            const int tab_count = std::max(1, model.tab_count);
            const int next_tab = core::PosMod(ActiveTabIndex(model, st) + tab_dir, tab_count);
            if (SwitchTab(st, model, next_tab))
            {
                EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
            }
            return Result::None;
        }
        if (interaction == MenuInteraction::Tabs)
        {
            return NavigateTabs(model, st, fired, sfx_out);
        }
    }
    return NavigateRowList(model, st, fired, sfx_out);
}

Result Navigate(Model& model, MenuState& st, NavMask fired, runtime::SkinSfxID* sfx_out)
{
    const MenuInteraction interaction = MenuInteractionOf(model, st);
    if (interaction == MenuInteraction::Dialog)
    {
        return NavigateDialog(st, fired, sfx_out);
    }
    if (HasNav(fired, NavKey::Back))
    {
        return HandleBackAction(model, st, sfx_out);
    }
    switch (interaction)
    {
    case MenuInteraction::Grid:
        return NavigateGrid(model, st, fired, sfx_out);
    case MenuInteraction::EditValue:
        return NavigateEditingRow(ActiveRows(model, st), st, fired, sfx_out);
    case MenuInteraction::Tabs:
    case MenuInteraction::Rows:
        return NavigateListPage(model, st, interaction, fired, sfx_out);
    case MenuInteraction::Dialog:
        break;
    }
    return Result::None;
}

Result ClickEditableValueRow(Row& row, const RowBox& b, MenuState& st, Vec2 pos,
                             runtime::SkinSfxID* sfx_out)
{
    if (!st.IsEditingRow(b.index))
    {
        st.BeginEdit(b.index, row.get());
        EmitSfx(sfx_out, runtime::SkinSfxID::Open);
        return Result::None;
    }
    if (row.slider && !b.track.Empty() && pos.x >= b.track.x0 && pos.x <= b.track.x1)
    {
        const float t = core::Clamp((pos.x - b.track.x0) / b.track.W(), 0.0F, 1.0F);
        const std::int64_t span =
            static_cast<std::int64_t>(row.max) - static_cast<std::int64_t>(row.min);
        const std::int64_t step = std::max<std::int64_t>(1, row.step);
        const std::int64_t steps = std::max<std::int64_t>(1, span / step);
        const std::int64_t v64 =
            static_cast<std::int64_t>(row.min) +
            (std::llround(static_cast<double>(t) * static_cast<double>(steps)) * step);
        const int v =
            static_cast<int>(core::Clamp<std::int64_t>(v64, row.HardMin(), row.HardMax()));
        if (v == row.get())
        {
            return Result::None;
        }
        row.set(v);
        EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
        return Result::Changed;
    }
    if (b.value.Contains(pos))
    {
        return AdjustRow(row, pos.x < (b.value.x0 + b.value.x1) * kHalf ? -1 : 1, sfx_out);
    }
    st.ClearEdit();
    EmitSfx(sfx_out, runtime::SkinSfxID::Confirm);
    return Result::None;
}

Result ClickRow(Row& row, const RowBox& b, MenuState& st, Vec2 pos, runtime::SkinSfxID* sfx_out)
{
    if (!row.enabled)
    {
        st.ClearEdit();
        return Result::None;
    }
    if (row.IsEditableValue())
    {
        return ClickEditableValueRow(row, b, st, pos, sfx_out);
    }
    st.ClearEdit();
    return ActivateRow(row, b.index, st, sfx_out);
}

bool TryGridActionMouse(const Layout& lay, MenuState& st, const Mouse& m,
                        runtime::SkinSfxID* sfx_out)
{
    const std::size_t action_count = lay.grid_action_btns.size();
    if (action_count == 0U)
    {
        return false;
    }
    if (!m.clicked && m.wheel != 0.0F && lay.panel.Contains(m.pos))
    {
        const int step = m.wheel > 0.0F ? -1 : 1;
        st.grid_action = core::PosMod(st.grid_action + step, static_cast<int>(action_count));
        EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
        return true;
    }
    for (std::size_t i = 0U; i < action_count; ++i)
    {
        if (m.ClickedIn(lay.grid_action_btns[i]))
        {
            st.grid_action = static_cast<int>(i);
            EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
            return true;
        }
    }
    return false;
}

Result HandleGridMouse(const Layout& lay, const Model& model, MenuState& st, const Mouse& m,
                       bool moved, runtime::SkinSfxID* sfx_out)
{
    if (TryGridActionMouse(lay, st, m, sfx_out))
    {
        return Result::None;
    }
    for (std::size_t i = 0U; i < lay.grid_cards.size(); ++i)
    {
        const bool clicked = m.ClickedIn(lay.grid_cards[i]);
        if (clicked || (moved && lay.grid_cards[i].Contains(m.pos)))
        {
            st.CurrentFrame().focus_index = static_cast<int>(i);
            return clicked ? RunGridAction(model, st, sfx_out) : Result::None;
        }
    }
    return Result::None;
}

bool IsMouseRowTarget(const RowBox& b, std::span<const Row> rows, const MenuState& st,
                      const Mouse& m, bool moved, bool clicked) noexcept
{
    const bool hovered = moved && !st.IsEditing() && b.row.Contains(m.pos);
    return (clicked || hovered) && std::cmp_less(b.index, rows.size()) &&
           rows[static_cast<std::size_t>(b.index)].Focusable();
}

Result HandleRowsMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m, bool moved,
                       runtime::SkinSfxID* sfx_out)
{
    std::vector<Row>& rows = ActiveRows(model, st);
    for (const RowBox& b : lay.rows)
    {
        const bool clicked = m.ClickedIn(b.row);
        if (!IsMouseRowTarget(b, rows, st, m, moved, clicked))
        {
            continue;
        }
        if (clicked && st.IsEditing() && !st.IsEditingRow(b.index))
        {
            st.ClearEdit();
        }
        st.in_tabs = false;
        ActiveFocusRef(st) = b.index;
        return clicked ? ClickRow(rows[static_cast<std::size_t>(b.index)], b, st, m.pos, sfx_out)
                       : Result::None;
    }
    if (m.clicked && st.IsEditing())
    {
        st.ClearEdit();
        EmitSfx(sfx_out, runtime::SkinSfxID::Confirm);
        return Result::None;
    }
    return Result::None;
}

Result HandleDialogMouse(const Layout& lay, MenuState& st, const Mouse& m, bool moved,
                         runtime::SkinSfxID* sfx_out)
{
    for (int i = 0; (moved || m.clicked) && i < 2; ++i)
    {
        const Rect& btn = lay.dialog_btn[static_cast<std::size_t>(i)];
        const bool clicked = m.ClickedIn(btn);
        if (clicked || (moved && btn.Contains(m.pos)))
        {
            st.dialog_btn = i;
            return clicked ? NavigateDialog(st, Bit(NavKey::Confirm), sfx_out) : Result::None;
        }
    }
    if (m.clicked && !lay.dialog.Contains(m.pos))
    {
        return NavigateDialog(st, Bit(NavKey::Back), sfx_out);
    }
    return Result::None;
}

int TabAt(const Layout& lay, const Model& model, const MenuState& st, Vec2 pos)
{
    (void)st;
    if (model.in_subpage)
    {
        return -1;
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        if (lay.tabs[static_cast<std::size_t>(i)].Contains(pos))
        {
            return i;
        }
    }
    return -1;
}

bool TryClickTab(const Layout& lay, Model& model, MenuState& st, const Mouse& m,
                 runtime::SkinSfxID* sfx_out)
{
    const int i = TabAt(lay, model, st, m.pos);
    if (i < 0 || !m.ClickedIn(lay.tabs[static_cast<std::size_t>(i)]))
    {
        return false;
    }
    st.ClearEdit();
    SwitchTab(st, model, i);
    st.in_tabs = false;
    EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
    return true;
}

void ScrollRowsByWheel(const Canvas& c, const Layout& lay, const Model& model, MenuState& st,
                       float wheel, const ui::UITheme& ui_theme)
{
    st.ClearEdit();
    const std::span<const Row> rows = ActiveRows(model, st);
    if (lay.rows.empty() || lay.content_h <= lay.list.H() + kRowBoundaryEpsilon)
    {
        return;
    }
    const bool game_style = ui_theme.HasGameStyle();
    const float content_h = lay.content_h - (lay.list.H() - lay.row_area.H());
    const float max_scroll =
        ScrollToFitRow(rows, static_cast<int>(rows.size()) - 1, content_h, lay, game_style);
    const float row_h = MetricsFor(game_style).row_h * lay.font;
    const float stride =
        static_cast<float>(kWheelScrollRows) * (game_style ? std::ceil(row_h) : row_h);
    float& scroll = ActiveScrollRef(st);
    scroll = core::Clamp(scroll - (wheel * stride), 0.0F, max_scroll);

    const Layout scrolled = ComputeLayout(c, model, st, ui_theme);
    if (scrolled.rows.empty())
    {
        return;
    }
    st.in_tabs = false;
    int& focus = ActiveFocusRef(st);
    const int first = scrolled.rows.front().index;
    const int last = scrolled.rows.back().index;
    const int visible = core::Clamp(focus, first, last);
    if (visible != focus)
    {
        const int dir = focus < first ? 1 : -1;
        focus = rows[static_cast<std::size_t>(visible)].Focusable()
                    ? visible
                    : StepFocusable(rows, visible, dir);
    }
}

bool MouseRequestsBack(const Layout& lay, const Mouse& m)
{
    if (m.right_clicked)
    {
        return true;
    }
    if (!m.clicked || m.pos.x < 0.0F || lay.panel.Contains(m.pos))
    {
        return false;
    }
    return m.press_pos.x < 0.0F || !lay.panel.Contains(m.press_pos);
}

Result HandleMouse(const Canvas& c, const Layout& lay, Model& model, MenuState& st, const Mouse& m,
                   const ui::UITheme& ui_theme, runtime::SkinSfxID* sfx_out)
{
    const bool moved = m.pos.x != st.last_mouse.x || m.pos.y != st.last_mouse.y;
    switch (MenuInteractionOf(model, st))
    {
    case MenuInteraction::Dialog:
        return HandleDialogMouse(lay, st, m, moved, sfx_out);
    case MenuInteraction::Grid:
        return HandleGridMouse(lay, model, st, m, moved, sfx_out);
    case MenuInteraction::EditValue:
    case MenuInteraction::Tabs:
    case MenuInteraction::Rows:
        break;
    }
    if (m.clicked && TryClickTab(lay, model, st, m, sfx_out))
    {
        return Result::None;
    }
    if (!m.clicked && lay.list_frame.Contains(m.pos) && m.wheel != 0.0F)
    {
        ScrollRowsByWheel(c, lay, model, st, m.wheel, ui_theme);
        return Result::None;
    }
    return HandleRowsMouse(lay, model, st, m, moved, sfx_out);
}

float GameCursorWidth(const ui::UITheme& ui_theme)
{
    return static_cast<float>(std::max(ui_theme.cursor.width, ui_theme.cursor_alt.width));
}

float GameCursorGutter(const ui::UITheme& ui_theme, float scale)
{
    return scale * (std::max(GameCursorWidth(ui_theme), kGameIconSizePx) + kGameCursorClearancePx);
}

float MenuRowsHeight(std::span<const Row> rows, float f, bool gs)
{
    float height = 0.0F;
    for (const Row& row : rows)
    {
        height += RowHeight(row, f, gs);
    }
    return height;
}

void LayoutGamePanelRegions(Layout& lay, const Model& model, const MenuState& st,
                            const ui::UITheme& ui_theme, float sf, float label_w, float frame_inset,
                            float tab_units)
{
    constexpr float kBarPadPx = 10.0F;
    constexpr float kFullBarEm = 1.65F;
    constexpr float kTwoLineHeight = 28.0F;
    constexpr float kGameScrollGapPx = 3.0F;
    constexpr float kEmblemHeight = 3.5F;
    const float f = lay.font;
    const float inner = frame_inset + (sf * kDouble);
    const float rail_pad =
        GameCursorGutter(ui_theme, sf) + (sf * kGameTabPadPx * kDouble) + (inner * kDouble);
    const float rail_w = std::min(label_w + rail_pad, lay.panel.W() * kGameMetrics.rail_max_frac);
    const float emblem_h = ui_theme.emblem.front() == 0 ? 0.0F : f * kEmblemHeight;
    const float tabs_h = (tab_units * f) + emblem_h;
    const bool has_sub_header =
        model.in_subpage && (!model.sub_title.empty() || !model.sub_breadcrumb.empty());
    const float sub_header_h = has_sub_header ? f * kGameMetrics.header_h : 0.0F;
    const float rows_h = MenuRowsHeight(ActiveRows(model, st), f, true) + sub_header_h;
    const bool grid_layout = model.in_subpage && model.page_layout == PageLayoutKind::Grid;
    const float min_bar_h = f + (sf * kBarPadPx);
    const float full_bar_h = std::max({min_bar_h, f * kFullBarEm, f + (frame_inset * kDouble)});
    const float gap = std::max(sf * 5.0F, 6.0F);
    const float min_body_h =
        (static_cast<float>(std::min(model.tab_count, static_cast<int>(kMaxMenuTabs)) + 1) * f) +
        (inner * kDouble);
    const float max_bar_h =
        std::max(min_bar_h, (lay.panel.H() - min_body_h - (gap * kDouble)) * kHalf);
    const float bar_h = std::min(full_bar_h, max_bar_h);
    const float help_h = lay.panel.H() >= f * kTwoLineHeight ? bar_h + f : bar_h;
    const float chrome_h = help_h + bar_h + (gap * kDouble);
    const float panel_h = lay.panel.H();
    const float body_h = std::max(0.0F, panel_h - chrome_h);
    const float rail_h = std::min(body_h, tabs_h + (inner * kDouble));
    const float top = lay.panel.y0;
    const float bottom = lay.panel.y1;
    lay.help_bar = {lay.panel.x0, top, lay.panel.x1, std::min(bottom, top + help_h)};
    lay.footer = {lay.panel.x0, std::max(top, bottom - bar_h), lay.panel.x1, bottom};
    const float body_y = lay.help_bar.y1 + gap;
    const float body_bottom = std::max(body_y, lay.footer.y0 - gap);
    lay.rail = {lay.panel.x0, body_y, lay.panel.x0 + rail_w,
                std::min(body_bottom, body_y + rail_h)};
    lay.list_frame = {lay.rail.x1 + gap, body_y, lay.panel.x1, body_bottom};
    lay.scrollbar = {lay.list_frame.x1 - inner - frame_inset, body_y + inner,
                     lay.list_frame.x1 - inner, lay.list_frame.y1 - inner};
    lay.list = {lay.list_frame.x0 + inner, body_y + inner, lay.list_frame.x1 - inner,
                lay.list_frame.y1 - inner};
    if (!grid_layout && rows_h > lay.list.H() + kRowBoundaryEpsilon)
    {
        lay.list.x1 = lay.scrollbar.x0 - (sf * kGameScrollGapPx);
    }
}

void LayoutModernPanelRegions(Layout& lay, float f, float rail_w, float pad)
{
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (f * kFooterHeightFrac),
                  lay.panel.x1 - pad, lay.panel.y1 - pad};
    lay.help_bar = {lay.panel.x0 + pad, lay.footer.y0 - (f * kHelpHeightFrac) - (pad * kHalf),
                    lay.panel.x1 - pad, lay.footer.y0 - (pad * kHalf)};
    lay.rail = {lay.panel.x0 + pad, lay.panel.y0 + pad, lay.panel.x0 + pad + rail_w,
                lay.help_bar.y0 - (pad * kHalf)};
    lay.list = {lay.rail.x1 + pad, lay.rail.y0, lay.panel.x1 - pad, lay.rail.y1};
    lay.list_frame = lay.list;
}

Rect PanelRect(const Canvas& c, bool gs)
{
    constexpr float kGameSafeMarginPx = 9.0F;
    constexpr float kMaxMarginFrac = 0.12F;
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float raw_m = gs ? std::max(std::floor(c.Px(kPanelMarginPx)), sf * kGameSafeMarginPx)
                           : c.Px(kPanelMarginPx);
    const Rect safe = c.Frame().Safe();
    const float aspect = safe.H() > 0.0F ? (safe.W() / safe.H()) : runtime::kReferenceAspect4x3;
    const runtime::ResolvedHUDLayout hud_layout = ResolveActiveHUDLayout(aspect);
    const float m = std::min(raw_m, std::min(safe.W(), safe.H()) * kMaxMarginFrac);
    const float layout_pw = safe.W() * hud_layout.menu_frame_width;
    const float max_pw = std::max(c.Px(kPanelMaxWidthPx), layout_pw);
    const float pw = std::max(1.0F, std::min(safe.W() - (kDouble * m), max_pw));
    const float centered = safe.x0 + ((safe.W() - pw) * kHalf);
    const float px0 = gs ? std::floor(centered) : centered;
    const float py0 = gs ? std::floor(safe.y0 + m) : (safe.y0 + m);
    const float py1 = gs ? std::floor(safe.y1 - m) : (safe.y1 - m);
    return {px0, py0, px0 + pw, std::max(py0 + 1.0F, py1)};
}

void LayoutPanels(const Canvas& c, const Model& model, const MenuState& st, Layout& lay,
                  const ui::UITheme& ui_theme)
{
    constexpr float kFrameInsetPx = 8.0F;
    const bool gs = ui_theme.HasGameStyle();
    const StyleMetrics& sm = MetricsFor(gs);
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float f = gs ? (kGameGlyphBaseH * sf) : c.Px(kFont);
    lay.font = f;
    lay.panel = PanelRect(c, gs);
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    const bool is_sub = model.in_subpage;
    const int visible_tabs = gs && is_sub ? 1 : count;
    float rail_w = 0.0F;
    for (int i = 0; i < count; ++i)
    {
        rail_w = std::max(
            rail_w, MeasureUIText(c, model[static_cast<std::size_t>(i)].name, f, ui_theme, true).x);
    }
    const float frame_inset = gs ? (sf * kFrameInsetPx) : 0.0F;
    const float units =
        sm.title_h + (static_cast<float>(std::max(0, visible_tabs - 1)) * sm.tab_step) + sm.tab_h;
    if (gs)
    {
        LayoutGamePanelRegions(lay, model, st, ui_theme, sf, rail_w, frame_inset, units);
    }
    else
    {
        rail_w = std::min(rail_w + (f * sm.rail_pad_frac), lay.panel.W() * sm.rail_max_frac);
        LayoutModernPanelRegions(lay, f, rail_w, c.Px(kPanelPadPx));
    }
    if (visible_tabs <= 0)
    {
        return;
    }

    const Rect rail = lay.rail.Inset(gs ? (frame_inset + (sf * kDouble)) : 0.0F);
    const float min_unit = f / std::min(sm.title_h, sm.tab_h);
    const float unit = core::Clamp((rail.y1 - rail.y0) / units, min_unit, f);
    const float tab_h = std::max(f, unit * sm.tab_h);
    const float tab_step = std::max(tab_h, unit * sm.tab_step);
    const float title_h = std::max(f, unit * sm.title_h);
    for (int i = 0; i < visible_tabs; ++i)
    {
        const float y = rail.y0 + title_h + (static_cast<float>(i) * tab_step);
        lay.tabs[static_cast<std::size_t>(i)] = {rail.x0, y, rail.x1, y + tab_h};
    }
}

constexpr float kSliderGapFrac = 0.6F;

Rect SliderTrackRect(const Layout& lay, const Rect& value, const Rect& full)
{
    const float tw = lay.slider_track_w;
    if (tw <= 0.0F)
    {
        return {};
    }
    const float x1 = value.x0 - (lay.font * kSliderGapFrac);
    const float h = full.H();
    return {x1 - tw, full.y0 + (h * kTrackTopFrac), x1, full.y0 + (h * kTrackBottomFrac)};
}

Rect LayoutRowValue(RowBox& box, const Layout& lay, const Row& row, const Rect& full, float text_w,
                    float row_value_col_w)
{
    const float vx1 = full.x1 - (lay.font * kRowInnerPadFrac);
    if (row.kind != Row::Kind::Value)
    {
        const float col_w = text_w > 0.0F ? row_value_col_w : 0.0F;
        return {vx1 - col_w, full.y0, vx1, full.y1};
    }

    const float aw = lay.font * kArrowW;
    const float vw = row_value_col_w > 0.0F ? row_value_col_w : text_w + (kDouble * aw);
    const Rect value{vx1 - vw, full.y0, vx1, full.y1};
    box.arrow_l = {value.x0, full.y0, value.x0 + aw, full.y1};
    box.arrow_r = {value.x1 - aw, full.y0, value.x1, full.y1};
    if (row.slider)
    {
        box.track = SliderTrackRect(lay, value, full);
    }
    return value;
}

float DynamicRowValueWidth(const Layout& lay, const Row& r, float full_x1, float left_x,
                           float own_label_w, float text_w, bool gs) noexcept
{
    const float f = lay.font;
    const float need = r.kind == Row::Kind::Value ? text_w + (kDouble * f * kArrowW) : text_w;
    if (need <= lay.value_col_w)
    {
        return lay.value_col_w;
    }
    const float vx1 = full_x1 - (f * kRowInnerPadFrac);
    const float track_area =
        (r.slider && lay.slider_track_w > 0.0F) ? lay.slider_track_w + (f * kSliderGapFrac) : 0.0F;
    const float gap = gs ? (f * kDouble * kGameColumnGapFrac) : f;
    const float avail = vx1 - (left_x + own_label_w + gap + track_area);
    return std::max(lay.value_col_w, std::min(need, avail));
}

RowBox BuildRowBox(const Canvas& c, const Layout& lay, const Row& r, VisibleRowMeasure& measured,
                   const ui::UITheme& ui_theme)
{
    const float f = lay.font;
    const bool gs = ui_theme.HasGameStyle();
    const StyleMetrics& sm = MetricsFor(gs);
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float cursor_inset = gs ? GameCursorGutter(ui_theme, sf) : f * sm.cursor_inset;
    const float left_x = measured.full.x0 + cursor_inset;
    RowBox b;
    b.index = static_cast<int>(measured.row_idx);
    b.row = ClipRect(measured.full, lay.list);
    if (r.kind == Row::Kind::Header)
    {
        return b;
    }
    const float badge_w = measured.badge_w;
    const float own_label_w = measured.raw_label_w + badge_w;
    const float text_w = measured.value_text_w;
    const float row_vw =
        DynamicRowValueWidth(lay, r, measured.full.x1, left_x, own_label_w, text_w, gs);
    const Rect value = LayoutRowValue(b, lay, r, measured.full, text_w, row_vw);
    float label_end = (b.track.Empty() ? value.x0 : b.track.x0) - f;
    if (gs && !value.Empty())
    {
        const float track_area =
            lay.slider_track_w > 0.0F ? lay.slider_track_w + (f * kSliderGapFrac) : 0.0F;
        const float column_gap = f * kGameColumnGapFrac;
        b.divider_x = std::floor(value.x1 - row_vw - track_area - column_gap);
        label_end = b.divider_x - column_gap;
    }
    const float lim = std::max(left_x, label_end - badge_w);
    b.badge_right = label_end;
    b.value = ClipRect(value, lay.list);
    b.label = ClipRect({left_x, measured.full.y0,
                        core::Clamp(left_x + measured.raw_label_w, left_x, lim), measured.full.y1},
                       lay.list);
    b.detail_text = std::move(measured.detail_text);
    b.has_detail_text = measured.has_detail_text;
    return b;
}

void LayoutGrid(Layout& lay, const GridModel& grid, bool has_sub_header, bool game_style)
{
    const float f = lay.font;
    const float header_off = has_sub_header ? (f * MetricsFor(game_style).header_h) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    lay.row_area = area;
    const float gap = f * kGridGapFrac;
    const float bar_h = f * kGridBarHeightFrac;
    const std::size_t action_count = grid.actions.size();
    lay.grid_action_btns.clear();
    if (action_count > 0U)
    {
        const float btn_w = (area.W() - (gap * static_cast<float>(action_count - 1U))) /
                            static_cast<float>(action_count);
        lay.grid_action_btns.reserve(action_count);
        for (std::size_t i = 0U; i < action_count; ++i)
        {
            const float x = area.x0 + (static_cast<float>(i) * (btn_w + gap));
            lay.grid_action_btns.push_back({x, area.y0, x + btn_w, area.y0 + bar_h});
        }
    }
    const float grid_y0 = area.y0 + (action_count > 0U ? (bar_h + gap) : 0.0F);
    const int columns = std::max(1, grid.columns);
    const std::size_t card_count = grid.cards.size();
    const int row_count =
        card_count == 0U ? 1 : (static_cast<int>(card_count) + columns - 1) / columns;
    const float cell_w =
        (area.W() - (gap * static_cast<float>(columns - 1))) / static_cast<float>(columns);
    const float cell_h =
        (std::max(1.0F, area.y1 - grid_y0) - (gap * static_cast<float>(row_count - 1))) /
        static_cast<float>(std::max(1, row_count));
    lay.grid_cards.clear();
    lay.grid_cards.reserve(card_count);
    for (std::size_t idx = 0U; idx < card_count; ++idx)
    {
        const int col = static_cast<int>(idx) % columns;
        const int row = static_cast<int>(idx) / columns;
        const float x = area.x0 + (static_cast<float>(col) * (cell_w + gap));
        const float y = grid_y0 + (static_cast<float>(row) * (cell_h + gap));
        lay.grid_cards.push_back({x, y, x + cell_w, y + cell_h});
    }
}

float ModernSliderTrackWidth(std::span<const Row> rows, std::span<const VisibleRowMeasure> visible,
                             const Layout& lay)
{
    constexpr float kMinTrackEm = 3.0F;
    const float f = lay.font;
    const float label_x = lay.list.x0 + (f * kModernMetrics.cursor_inset);
    const float track_x1 =
        lay.list.x1 - (f * kRowInnerPadFrac) - lay.value_col_w - (f * kSliderGapFrac);
    float tw = lay.list.W() * kModernMetrics.slider_frac;
    for (const VisibleRowMeasure& m : visible)
    {
        const Row& r = rows[m.row_idx];
        if (r.kind == Row::Kind::Value && r.slider)
        {
            tw = std::min(tw, track_x1 - (label_x + m.raw_label_w + f));
        }
    }
    return tw < f * kMinTrackEm ? 0.0F : tw;
}

void FitGameValueColumns(const Canvas& c, Layout& lay, const ui::UITheme& ui_theme, float label_w,
                         bool has_slider)
{
    constexpr float kMinValueTextEm = 3.0F;
    constexpr float kMinTrackEm = 3.0F;
    constexpr float kMinValueFloorFrac = 0.34F;
    const float f = lay.font;
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float column_padding = f * (kRowInnerPadFrac + (kDouble * kGameColumnGapFrac));
    const float value_room =
        lay.list.W() - GameCursorGutter(ui_theme, sf) - label_w - column_padding - sf;
    const float min_value_w =
        std::max(f * ((kDouble * kArrowW) + kMinValueTextEm),
                 std::min(lay.value_col_w, lay.list.W() * kMinValueFloorFrac));
    lay.value_col_w = std::min(lay.value_col_w, std::max(value_room, min_value_w));
    if (has_slider)
    {
        const float track_room = value_room - lay.value_col_w - (f * kSliderGapFrac);
        const float track_w = std::min(lay.list.W() * kGameMetrics.slider_frac, track_room);
        lay.slider_track_w = track_w >= f * kMinTrackEm ? track_w : 0.0F;
    }
}

struct ValueColumnMetrics
{
    float value_w = 0.0F;
    float label_w = 0.0F;
    bool has_slider = false;
};

ValueColumnMetrics MeasureVisibleColumnMetrics(const Canvas& c, std::span<const Row> rows,
                                               std::span<VisibleRowMeasure> visible, float font,
                                               bool game_style, const ui::UITheme& ui_theme)
{
    ValueColumnMetrics metrics;
    for (VisibleRowMeasure& m : visible)
    {
        const Row& r = rows[m.row_idx];
        if (r.kind == Row::Kind::Header)
        {
            continue;
        }
        m.badge_w = RowBadgeWidth(c, r, font);
        m.raw_label_w = MeasureUIText(c, r.label, font, ui_theme).x;
        m.label_w = m.raw_label_w + m.badge_w;
        m.value_text_w = ValueTextWidth(c, r, font, ui_theme, &m.detail_text, &m.has_detail_text);
        metrics.value_w =
            std::max(metrics.value_w, r.kind == Row::Kind::Value
                                          ? m.value_text_w + (kDouble * font * kArrowW)
                                          : m.value_text_w);
        if (game_style && (r.kind != Row::Kind::Action || m.value_text_w > 0.0F))
        {
            metrics.label_w = std::max(metrics.label_w, m.label_w);
        }
        metrics.has_slider |= r.kind == Row::Kind::Value && r.slider;
    }
    return metrics;
}

void MeasureValueColumns(const Canvas& c, std::span<const Row> rows,
                         std::span<VisibleRowMeasure> visible, Layout& lay,
                         const ui::UITheme& ui_theme)
{
    constexpr float kMaxValueColFrac = 0.52F;
    const bool gs = ui_theme.HasGameStyle();
    const ValueColumnMetrics metrics =
        MeasureVisibleColumnMetrics(c, rows, visible, lay.font, gs, ui_theme);
    lay.value_col_w = std::min(metrics.value_w, lay.list.W() * kMaxValueColFrac);
    if (gs)
    {
        FitGameValueColumns(c, lay, ui_theme, metrics.label_w, metrics.has_slider);
    }
    else if (metrics.has_slider)
    {
        lay.slider_track_w = ModernSliderTrackWidth(rows, visible, lay);
    }
}

void LayoutRows(const Canvas& c, std::span<const Row> rows, float scroll, Layout& lay,
                bool has_sub_header, const ui::UITheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float header_off = has_sub_header ? (lay.font * MetricsFor(gs).header_h) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    lay.row_area = area;
    const float rows_h = MenuRowsHeight(rows, lay.font, gs);
    lay.content_h = header_off + rows_h;
    if (!rows.empty() && gs)
    {
        const auto last = static_cast<int>(rows.size()) - 1;
        scroll = std::min(scroll, ScrollToFitRow(rows, last, rows_h, lay, gs));
    }
    // Normalize to the top of a row after resizing or changing the menu model.
    float top = 0.0F;
    std::size_t first_idx = 0U;
    for (; first_idx < rows.size(); ++first_idx)
    {
        const float h = RowHeight(rows[first_idx], lay.font, gs);
        if (top + h > scroll + kRowBoundaryEpsilon)
        {
            break;
        }
        top += h;
    }
    float y = area.y0;
    std::vector<VisibleRowMeasure> visible;
    visible.reserve(32U);
    for (std::size_t i = first_idx; i < rows.size(); ++i)
    {
        if (!rows[i].visible)
        {
            continue;
        }
        const float h = RowHeight(rows[i], lay.font, gs);
        const Rect full{area.x0, y, area.x1, y + h};
        y += h;
        if (full.y1 > area.y1 + kRowBoundaryEpsilon)
        {
            break;
        }
        if (full.y0 >= area.y0 - kRowBoundaryEpsilon)
        {
            visible.push_back(VisibleRowMeasure{.row_idx = i, .full = full});
        }
    }
    MeasureValueColumns(c, rows, visible, lay, ui_theme);
    lay.rows.reserve(visible.size());
    for (VisibleRowMeasure& m : visible)
    {
        lay.rows.push_back(BuildRowBox(c, lay, rows[m.row_idx], m, ui_theme));
    }
}

void LayoutDialog(const Canvas& c, const MenuState& st, Layout& lay, const ui::UITheme& ui_theme)
{
    const float f = lay.font;
    const float dw = std::min(lay.panel.W() * kDialogMaxWidthFrac, f * kDialogWidthFontMult);
    lay.dialog_lines = WrapText(c, st.dialog_text, f, dw - (f * kDialogPadXFrac), ui_theme);
    const float dh = (static_cast<float>(lay.dialog_lines.size()) * f * kDialogLineHeightFrac) +
                     (f * kDialogChromeHeightFrac);
    const Vec2 mid((lay.panel.x0 + lay.panel.x1) * kHalf, (lay.panel.y0 + lay.panel.y1) * kHalf);
    lay.dialog = {mid.x - (dw * kHalf), mid.y - (dh * kHalf), mid.x + (dw * kHalf),
                  mid.y + (dh * kHalf)};
    const float bw = (dw - (f * kDialogBtnGapFrac)) * kHalf;
    const float by = lay.dialog.y1 - (f * kDialogBtnOffsetFrac);
    const float bh = f * kDialogBtnHeightFrac;
    lay.dialog_btn[0] = {lay.dialog.x0 + f, by, lay.dialog.x0 + f + bw, by + bh};
    lay.dialog_btn[1] = {lay.dialog.x1 - f - bw, by, lay.dialog.x1 - f, by + bh};
}

struct MenuFocus
{
    std::string_view help;
    const char* confirm = nullptr;
    const char* secondary = nullptr;
    bool adjustable = false;
    bool numeric_slider = false;
};

const char* ValueBrowseConfirmLabel(const Row& row) noexcept
{
    if (row.toggle)
    {
        return "Toggle";
    }
    if (row.slider && row.options.empty())
    {
        return "Adjust";
    }
    return row.options.empty() ? "Edit" : "Choose";
}

MenuFocus DescribeGridFocus(const Model& model, const MenuState& st)
{
    if (model.grid.actions.empty())
    {
        return {};
    }
    const auto action = static_cast<std::size_t>(
        core::Clamp(st.grid_action, 0, static_cast<int>(model.grid.actions.size()) - 1));
    const GridAction& entry = model.grid.actions[action];
    return {entry.help, entry.label.empty() ? nullptr : entry.label.c_str()};
}

const char* RowConfirmLabel(const Row& row, bool editing) noexcept
{
    if (row.kind == Row::Kind::Value)
    {
        return editing ? "Done" : ValueBrowseConfirmLabel(row);
    }
    if (row.kind == Row::Kind::Expander)
    {
        return row.expanded ? "Collapse" : "Expand";
    }
    if (row.id == "action:search")
    {
        return "Search";
    }
    return row.IsLink() ? "Open" : "Select";
}

MenuFocus DescribeRowFocus(const Model& model, const MenuState& st)
{
    const auto& rows = ActiveRows(model, st);
    const int focus = ActiveFocusIndex(model, st);
    if (focus < 0 || !std::cmp_less(focus, rows.size()))
    {
        return {};
    }
    const Row& row = rows[static_cast<std::size_t>(focus)];
    if (!row.Focusable())
    {
        return {row.help};
    }
    const char* sec =
        (row.secondary_run && !row.secondary_label.empty()) ? row.secondary_label.c_str() : nullptr;
    const bool editing = row.kind == Row::Kind::Value && st.IsEditingRow(focus);
    const bool slider = row.kind == Row::Kind::Value && row.slider && row.options.empty();
    return {row.help, RowConfirmLabel(row, editing), sec, editing, slider};
}

MenuFocus DescribeFocus(const Model& model, const MenuState& st)
{
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        return DescribeGridFocus(model, st);
    }
    if (st.in_tabs && !model.in_subpage)
    {
        if (model.tab_count <= 0)
        {
            return {};
        }
        const int tab_index = ActiveTabIndex(model, st);
        return {model[static_cast<std::size_t>(tab_index)].help, "Open"};
    }
    return DescribeRowFocus(model, st);
}

struct DrawCtx
{
    const Canvas& canvas;
    const ui::UITheme& theme;
    float font;
    float radius;
    float alpha;
    MenuFocus focus;
    const Localization* localization;

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const
    {
        return localization != nullptr ? localization->Text(id, fallback) : fallback;
    }

    [[nodiscard]] Color32 Col(Color4 v) const { return Color(v, alpha); }

    [[nodiscard]] float CenterTextY(float cy, std::string_view s, float sz = 0.0F) const
    {
        return cy - (MeasureUIText(canvas, s, sz > 0.0F ? sz : font, theme).y * kHalf);
    }
};

float DrawTabIcon(const DrawCtx& ctx, const Rect& r, int idx, int px, bool focused)
{
    const auto sf = static_cast<float>(px);
    const float cy = (r.y0 + r.y1) * kHalf;
    const float gutter = GameCursorGutter(ctx.theme, sf);
    if (focused)
    {
        DrawCursorSprite(ctx.canvas, {r.x0 + gutter, cy}, ctx.font, ctx.theme, ctx.alpha);
    }
    else
    {
        const float icon_half = (kGameIconSizePx * sf) * kHalf;
        const float icon_x = r.x0 + (gutter * kHalf) - icon_half;
        DrawGameIcon8(ctx.canvas, {icon_x, cy - icon_half},
                      kTabIconIds[static_cast<std::size_t>(idx) % kMaxMenuTabs], px, ctx.theme,
                      ctx.alpha);
    }
    return r.x0 + gutter + (sf * kGameTabPadPx);
}

void DrawTabBackground(const DrawCtx& ctx, const Rect& r, float sf, bool active, bool focused,
                       bool hovered)
{
    if (ctx.theme.HasGameStyle())
    {
        DrawGameSubBox(ctx.canvas, r, ctx.theme, ctx.alpha, active, false);
        if (hovered && !active)
        {
            ctx.canvas.Fill(r.Inset(sf), ctx.Col(ctx.theme.accent_tint));
        }
    }
    else if (active || hovered)
    {
        DrawUIBox(ctx.canvas, r, ctx.theme, ctx.alpha, ctx.radius, focused || hovered);
    }
}

void DrawSingleTab(const DrawCtx& ctx, const Rect& r, const std::string& name, int idx, bool active,
                   bool tab_focused, bool hovered)
{
    const bool gs = ctx.theme.HasGameStyle();
    const int px = GamePixelScale(ctx.canvas);
    const auto sf = static_cast<float>(px);
    const bool focused = active && tab_focused;
    DrawTabBackground(ctx, r, sf, active, focused, hovered);
    const float tx =
        gs ? DrawTabIcon(ctx, r, idx, px, focused) : r.x0 + (ctx.font * kTabTextOffsetXFrac);
    const float max_w = std::max(1.0F, r.x1 - tx - (gs ? sf * kGameTabPadPx : 0.0F));
    const std::string fit = FitUIText(ctx.canvas, name, ctx.font, max_w, ctx.theme, true);
    const Vec2 t = MeasureUIText(ctx.canvas, fit, ctx.font, ctx.theme, true);
    const Color4 inactive_col = gs ? ctx.theme.text_primary : ctx.theme.text_secondary;
    const Color4 active_col = gs ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUIText(ctx.canvas, {tx, r.y0 + ((r.H() - t.y) * kHalf)}, ctx.font,
               active ? active_col : inactive_col, ctx.alpha, fit, ctx.theme, true, gs && active);
    ctx.canvas.Note(ProbeKind::Label, "tab", {tx, r.y0, tx + t.x, r.y1});
}

void DrawEmblem(const DrawCtx& ctx, Rect rail, float top)
{
    if (ctx.theme.emblem.front() == 0)
    {
        return;
    }
    constexpr auto kSide = ui::UITheme::kEmblemSize;
    const float step =
        std::floor(std::min({rail.W(), rail.y1 - top, ctx.font * 4.0F}) / (kSide + 2U));
    if (step < 1.0F)
    {
        return;
    }
    const std::array palette{ctx.theme.accent, ctx.theme.text_primary, ctx.theme.danger};
    const float left = std::floor(rail.x0 + ((rail.W() - (step * kSide)) * kHalf));
    const float start = std::floor(top + ((rail.y1 - top - (step * kSide)) * kHalf));
    for (std::size_t i = 0; i < ctx.theme.emblem.size(); ++i)
    {
        const char pixel = ctx.theme.emblem[i];
        if (pixel >= '1' && pixel <= '3')
        {
            const auto row = i / kSide;
            const auto column = i % kSide;
            const float x = left + (static_cast<float>(column) * step);
            const float y = start + (static_cast<float>(row) * step);
            ctx.canvas.Fill({x, y, x + step, y + step},
                            ctx.Col(palette[static_cast<std::size_t>(pixel - '1')]));
        }
    }
}

void DrawTabBack(const DrawCtx& ctx, const Rect& back, const MenuState& st, Vec2 mouse)
{
    const bool hovered = !st.dialog && back.Contains(mouse);
    DrawUIBox(ctx.canvas, back, ctx.theme, ctx.alpha, ctx.radius, hovered);
    const std::string_view text = st.search_typing ? ctx.Text("menu.hint.cancel", "Cancel")
                                                   : ctx.Text("menu.hint.back", "Back");
    const std::string label =
        FitUIText(ctx.canvas, text, ctx.font, back.W() - ctx.font, ctx.theme, true);
    const float width = MeasureUIText(ctx.canvas, label, ctx.font, ctx.theme, true).x;
    const float y = (back.y0 + back.y1) * kHalf;
    DrawUIText(ctx.canvas, {back.x0 + ((back.W() - width) * kHalf), ctx.CenterTextY(y, label)},
               ctx.font, ctx.theme.text_primary, ctx.alpha, label, ctx.theme, true);
    ctx.canvas.Note(ProbeKind::Label, "menu-back", back);
}

float DrawRailTitle(const DrawCtx& ctx, const Layout& lay, std::string_view title, bool gs)
{
    const Rect& first = lay.tabs.front();
    const float inset = gs ? first.x0 - lay.rail.x0 : ctx.font * kTitleOffsetXFrac;
    const float width = std::max(1.0F, lay.rail.W() - (inset * kDouble));
    const auto label = FitUIText(ctx.canvas, title, ctx.font, width, ctx.theme, true);
    float tx = lay.rail.x0 + inset;
    float ty = lay.rail.y0 + (ctx.font * kTitleOffsetYFrac);
    if (gs)
    {
        const float text_w = MeasureUIText(ctx.canvas, label, ctx.font, ctx.theme, true).x;
        tx += (width - text_w) * kHalf;
        ty = ctx.CenterTextY((lay.rail.y0 + inset + first.y0) * kHalf, label);
    }
    DrawUIText(ctx.canvas, {tx, ty}, ctx.font, ctx.theme.accent, ctx.alpha, label, ctx.theme, true);
    return ty;
}

void DrawRootTabRail(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
                     int active_tab, float title_y, bool gs)
{
    const Vec2 mouse = ctx.canvas.Input().mouse_pos;
    if (!gs && model.vanilla)
    {
        const float bf = ctx.font * kBadgeFontScale;
        const float bw = MeasurePillBadge(ctx.canvas, "Vanilla", bf);
        DrawPillBadge(ctx.canvas, {lay.rail.x1 - bw, title_y}, "Vanilla", bf, ctx.theme.card_active,
                      ctx.theme.accent, ctx.alpha);
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        const auto index = static_cast<std::size_t>(i);
        const Rect& tab = lay.tabs[index];
        DrawSingleTab(ctx, tab, model[index].name, i, i == active_tab, st.in_tabs,
                      !st.dialog && tab.Contains(mouse));
    }
    if (count > 0)
    {
        DrawEmblem(ctx, lay.rail, lay.tabs[static_cast<std::size_t>(count - 1)].y1);
    }
}

void DrawTabs(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
              std::string_view title)
{
    const bool gs = ctx.theme.HasGameStyle();
    if (gs)
    {
        DrawGameWindow(ctx.canvas, lay.rail, ctx.theme, ctx.alpha, 0);
    }
    const bool is_sub = model.in_subpage;
    const int active_tab = ActiveTabIndex(model, st);
    if (is_sub && model.tab_count > 0)
    {
        title = model[static_cast<std::size_t>(active_tab)].name;
    }
    const float title_y = DrawRailTitle(ctx, lay, title, gs);
    if (is_sub)
    {
        const Vec2 mouse = ctx.canvas.Input().mouse_pos;
        DrawTabBack(ctx, lay.back, st, mouse);
        DrawEmblem(ctx, lay.rail, lay.back.y1);
        return;
    }
    DrawRootTabRail(ctx, lay, model, st, active_tab, title_y, gs);
}

void DrawValueRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused, bool hovered,
                  bool editing)
{
    const int v = r.get ? r.get() : r.min;
    const std::string text = r.ValueText(v);
    const double span = std::max(1.0, static_cast<double>(r.max) - static_cast<double>(r.min));
    const float frac = core::Clamp(
        static_cast<float>((static_cast<double>(v) - static_cast<double>(r.min)) / span), 0.0F,
        1.0F);
    DrawStepperValue(ctx.canvas,
                     StepperValueSpec{
                         .row = b.row,
                         .value = b.value,
                         .arrow_l = b.arrow_l,
                         .arrow_r = b.arrow_r,
                         .track = b.track,
                         .label = r.label,
                         .value_text = text,
                         .font = ctx.font,
                         .radius = ctx.radius,
                         .alpha = ctx.alpha,
                         .slider_fraction = frac,
                         .has_slider = r.slider,
                         .show_arrows = static_cast<bool>(r.set) && r.HardMax() > r.HardMin(),
                         .at_min = v <= r.HardMin(),
                         .at_max = v >= r.HardMax(),
                         .focused = focused,
                         .hovered = hovered,
                         .editing = editing,
                     },
                     ctx.theme);
}

void DrawExpanderIndicator(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy,
                           bool focused)
{
    constexpr std::size_t kSymDown = 1U;
    constexpr std::size_t kSymRight = 5U;
    constexpr float kExpPadPx = 2.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const std::size_t sym = r.expanded ? kSymDown : kSymRight;
    if (gs && sym < ctx.theme.font_symbols.size() && ctx.theme.font_symbols[sym].Valid())
    {
        const runtime::SkinUvRect& uv = ctx.theme.font_symbols[sym];
        const auto sf = static_cast<float>(GameFontScale(ctx.canvas, ctx.font));
        const float w = static_cast<float>(uv.width) * sf;
        const float h = static_cast<float>(uv.height) * sf;
        const float x0 = std::floor(b.value.x1 - w - (sf * kExpPadPx));
        const float y0 = std::floor(cy - (h * kHalf) - (focused ? sf : 0.0F));
        ctx.canvas.Image(ctx.theme.skin_tex, {x0, y0, x0 + w, y0 + h}, {uv.u0, uv.v0},
                         {uv.u1, uv.v1}, Color(ctx.theme.accent, ctx.alpha));
        return;
    }
    const char* glyph = r.expanded ? "v" : ">";
    const Vec2 gt = MeasureUIText(ctx.canvas, glyph, ctx.font, ctx.theme, true);
    DrawUIText(ctx.canvas, {b.value.x1 - gt.x, ctx.CenterTextY(cy, glyph)}, ctx.font,
               ctx.theme.accent, ctx.alpha, glyph, ctx.theme, true, gs && focused);
}

void DrawNonValueDetail(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    const bool lift = ctx.theme.HasGameStyle() && focused;
    const bool has_right_glyph = r.kind == Row::Kind::Link || r.kind == Row::Kind::Expander;
    if (r.detail)
    {
        const Color4 col = lift ? ctx.theme.accent : ctx.theme.text_secondary;
        const float arrow_w = has_right_glyph ? ctx.font * kArrowW : 0.0F;
        std::string fetched;
        const std::string& detail_src = b.has_detail_text ? b.detail_text : (fetched = r.detail());
        const std::string d =
            FitUIText(ctx.canvas, detail_src, ctx.font, b.value.W() - arrow_w, ctx.theme);
        const float dw = MeasureUIText(ctx.canvas, d, ctx.font, ctx.theme).x;
        const float dx = std::max(b.value.x0, ((b.value.x0 + b.value.x1 - arrow_w) - dw) * kHalf);
        DrawUIText(ctx.canvas, {dx, ctx.CenterTextY(cy, d)}, ctx.font, col, ctx.alpha, d, ctx.theme,
                   false, lift);
        ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    }
    if (r.kind == Row::Kind::Expander)
    {
        DrawExpanderIndicator(ctx, b, r, cy, focused);
        return;
    }
    if (r.kind == Row::Kind::Link)
    {
        DrawChevron(ctx.canvas, {b.value.x1 - (ctx.font * kArrowW), b.row.y0, b.value.x1, b.row.y1},
                    1.0F, false, ctx.font, ctx.theme, ctx.alpha);
    }
}

void DrawHeaderRow(const DrawCtx& ctx, const RowBox& b, const Row& r)
{
    const float hf = ctx.font * MetricsFor(ctx.theme.HasGameStyle()).header_font_scale;
    DrawSectionHeader(ctx.canvas, b.row, r.label, hf, ctx.font * kRowInnerPadFrac, ctx.alpha,
                      ctx.theme, true, true);
}

void DrawRowBackground(const DrawCtx& ctx, const RowBox& b, float sf, bool focused)
{
    constexpr float kRowSeparatorOpacity = 0.55F;
    constexpr float kValueDividerOpacity = 0.65F;
    constexpr float kDivInsetPx = 4.0F;
    if (!ctx.theme.HasGameStyle())
    {
        DrawFocusFrame(ctx.canvas, b.row, ctx.theme, ctx.alpha, ctx.radius, focused);
        return;
    }
    if (focused)
    {
        DrawGameSubBox(ctx.canvas, b.row.Inset(sf), ctx.theme, ctx.alpha, true, false);
    }
    else
    {
        const float bottom = b.row.y1 - sf;
        ctx.canvas.Line({b.row.x0 + sf, bottom}, {b.row.x1 - sf, bottom},
                        Color(ctx.theme.border, ctx.alpha * kRowSeparatorOpacity), sf);
    }
    if (b.divider_x > b.label.x1)
    {
        ctx.canvas.Line({b.divider_x, b.row.y0 + (sf * kDivInsetPx)},
                        {b.divider_x, b.row.y1 - (sf * kDivInsetPx)},
                        Color(ctx.theme.border, ctx.alpha * kValueDividerOpacity), sf);
    }
}

void DrawSingleRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused, bool hovered,
                   bool editing)
{
    const float cy = (b.row.y0 + b.row.y1) * kHalf;
    if (r.kind == Row::Kind::Header)
    {
        DrawHeaderRow(ctx, b, r);
        return;
    }
    const bool gs = ctx.theme.HasGameStyle();
    const bool lift = gs && focused;
    const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
    DrawRowBackground(ctx, b, sf, focused);
    if (focused)
    {
        DrawCursorSprite(ctx.canvas, {b.label.x0 - (gs ? kDouble * sf : 0.0F), cy}, ctx.font,
                         ctx.theme, ctx.alpha);
    }
    const std::string label = FitUIText(ctx.canvas, r.label, ctx.font, b.label.W(), ctx.theme);
    Color4 label_col = lift ? ctx.theme.accent : ctx.theme.text_primary;
    if (!r.enabled)
    {
        label_col = ctx.theme.text_muted;
    }
    DrawUIText(ctx.canvas, {b.label.x0, ctx.CenterTextY(cy, label)}, ctx.font, label_col, ctx.alpha,
               label, ctx.theme, false, lift);
    ctx.canvas.Note(ProbeKind::Label, r.label, b.label);
    if (!r.badges.empty())
    {
        constexpr float kBadgePadYFrac = 0.18F;
        const float bf = ctx.font * kBadgeFontScale;
        const float badge_w = MeasureBadgeList(ctx.canvas, r.badges, bf);
        const float min_bx = b.label.x0 + MeasureUIText(ctx.canvas, label, ctx.font, ctx.theme).x +
                             (ctx.font * kHalf);
        const float bx = b.badge_right > 0.0F ? std::max(min_bx, b.badge_right - badge_w) : min_bx;
        const float by =
            cy - (ctx.canvas.Measure(r.badges.front(), bf, true).y * kHalf) - (bf * kBadgePadYFrac);
        DrawBadgeList(ctx.canvas,
                      {.pos = {bx, by}, .labels = r.badges, .font = bf, .alpha = ctx.alpha},
                      ctx.theme);
    }
    if (r.kind == Row::Kind::Value)
    {
        DrawValueRow(ctx, b, r, focused, hovered, editing);
    }
    else
    {
        DrawNonValueDetail(ctx, b, r, cy, focused);
    }
}

void DrawSubViewTitle(const DrawCtx& ctx, const Layout& lay, std::string_view title, bool gs)
{
    const float hdr_f = ctx.font * MetricsFor(gs).header_font_scale;
    const Rect header_rect{lay.list.x0, lay.list.y0, lay.list.x1, lay.row_area.y0};
    DrawSectionHeader(ctx.canvas, header_rect, title, hdr_f, ctx.font * kRowInnerPadFrac, ctx.alpha,
                      ctx.theme, false, false);
    ctx.canvas.Note(ProbeKind::Label, "subpage-breadcrumb", header_rect);
}

void DrawSubpageHeader(const DrawCtx& ctx, const Layout& lay, const Model& model)
{
    if (!model.in_subpage)
    {
        return;
    }
    constexpr std::size_t kBreadcrumbBufSize = 256U;
    std::array<char, kBreadcrumbBufSize> buf{};
    const std::string_view heading = FormatSubpageBreadcrumb(model, buf);
    if (!heading.empty())
    {
        DrawSubViewTitle(ctx, lay, heading, ctx.theme.HasGameStyle());
    }
}

void DrawClippedRow(const DrawCtx& ctx, const RowBox& b, const Row& row, bool focused, bool hovered,
                    bool editing, bool gs)
{
    if (gs)
    {
        ctx.canvas.PushClipRect(b.row, true);
    }
    DrawSingleRow(ctx, b, row, focused, hovered, editing);
    if (gs)
    {
        ctx.canvas.PopClipRect();
    }
}

void DrawRows(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const std::span<const Row> rows = ActiveRows(model, st);
    const bool is_sub = model.in_subpage && model.page_layout != PageLayoutKind::Grid;
    const bool gs = ctx.theme.HasGameStyle();
    if (is_sub)
    {
        DrawSubpageHeader(ctx, lay, model);
    }
    ctx.canvas.PushClipRect(lay.row_area, true);
    const int focused_index = ActiveFocusIndex(model, st);
    const bool list_focused = !st.in_tabs || is_sub;
    const Vec2 mouse = ctx.canvas.Input().mouse_pos;
    for (const RowBox& b : lay.rows)
    {
        const bool row_focused = list_focused && b.index == focused_index;
        const bool row_hovered = !st.dialog && b.row.Contains(mouse);
        DrawClippedRow(ctx, b, rows[static_cast<std::size_t>(b.index)], row_focused, row_hovered,
                       row_focused && st.IsEditingRow(b.index), gs);
    }
    ctx.canvas.PopClipRect();
    if (gs && !lay.scrollbar.Empty())
    {
        DrawGameScrollbar(ctx.canvas, lay.scrollbar, ActiveMenuScroll(model, st), lay.list.H(),
                          lay.content_h, ctx.theme, ctx.alpha);
    }
}

void DrawGridCard(const DrawCtx& ctx, const Rect& card, const GridCard& item, bool focused)
{
    const bool gs = ctx.theme.HasGameStyle();
    DrawGridCardComponent(ctx.canvas,
                          GridCardSpec{
                              .card = card,
                              .title = item.title,
                              .subtitle = item.subtitle,
                              .thumbnail = item.thumbnail,
                              .font = ctx.font,
                              .radius = ctx.radius,
                              .alpha = ctx.alpha,
                              .thumb_ratio = MetricsFor(gs).card_thumb_ratio,
                              .occupied = item.occupied,
                              .corrupted = item.corrupted,
                              .active = item.active,
                              .focused = focused,
                              .enabled = item.enabled,
                              .note_probe = true,
                          },
                          ctx.theme);
}

void DrawGrid(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    DrawSubpageHeader(ctx, lay, model);
    const bool gs = ctx.theme.HasGameStyle();
    for (std::size_t i = 0U; i < lay.grid_action_btns.size() && i < model.grid.actions.size(); ++i)
    {
        const Rect& br = lay.grid_action_btns[i];
        const GridAction& action = model.grid.actions[i];
        const bool sel = std::cmp_equal(i, st.grid_action);
        DrawUIBox(ctx.canvas, br, ctx.theme, ctx.alpha, ctx.radius, sel);
        const Vec2 ts = MeasureUIText(ctx.canvas, action.label, ctx.font, ctx.theme, true);
        DrawUIText(ctx.canvas,
                   {br.x0 + ((br.W() - ts.x) * kHalf), br.y0 + ((br.H() - ts.y) * kHalf)}, ctx.font,
                   sel ? ctx.theme.accent : ctx.theme.text_secondary, ctx.alpha, action.label,
                   ctx.theme, true, gs && sel);
    }
    for (std::size_t i = 0U; i < lay.grid_cards.size() && i < model.grid.cards.size(); ++i)
    {
        DrawGridCard(ctx, lay.grid_cards[i], model.grid.cards[i],
                     std::cmp_equal(i, st.CurrentFrame().focus_index));
    }
}

void DrawHelpBar(const DrawCtx& ctx, const Layout& lay)
{
    constexpr float kGameHelpPadPx = 8.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const float hf = ctx.font * MetricsFor(gs).help_font_scale;
    const float pad_x =
        gs ? (static_cast<float>(GamePixelScale(ctx.canvas)) * kGameHelpPadPx) : 0.0F;
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, lay.help_bar, ctx.theme, ctx.alpha, false, true);
    }
    else
    {
        ctx.canvas.Line({lay.help_bar.x0, lay.help_bar.y0}, {lay.help_bar.x1, lay.help_bar.y0},
                        ctx.Col(ctx.theme.border));
    }
    const float width = std::max(1.0F, lay.help_bar.W() - (pad_x * kDouble));
    const Color4 color = gs ? ctx.theme.text_primary : ctx.theme.text_secondary;
    std::string_view text = ctx.focus.help;
    float y = lay.help_bar.y0 + ((lay.help_bar.H() - hf) * kHalf);
    if (lay.help_bar.H() >= hf * kDouble &&
        MeasureUIText(ctx.canvas, text, hf, ctx.theme).x > width)
    {
        std::vector<std::size_t> spaces;
        for (std::size_t i = text.find(' '); i != std::string_view::npos;
             i = text.find(' ', i + 1U))
        {
            if (i > 0U)
            {
                spaces.push_back(i);
            }
        }
        std::size_t lo = 0U;
        std::size_t hi = spaces.size();
        while (lo < hi)
        {
            const std::size_t mid = lo + ((hi - lo) / 2U);
            if (MeasureUIText(ctx.canvas, text.substr(0, spaces[mid]), hf, ctx.theme).x <= width)
            {
                lo = mid + 1U;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo > 0U)
        {
            const std::size_t split = spaces[lo - 1U];
            DrawUIText(ctx.canvas, {lay.help_bar.x0 + pad_x, y - (hf * kHalf)}, hf, color,
                       ctx.alpha, text.substr(0, split), ctx.theme);
            text.remove_prefix(split + 1U);
            y += hf * kHalf;
        }
    }
    DrawUIText(ctx.canvas, {lay.help_bar.x0 + pad_x, y}, hf, color, ctx.alpha,
               FitUIText(ctx.canvas, text, hf, width, ctx.theme), ctx.theme);
    ctx.canvas.Note(ProbeKind::Region, "help-bar", lay.help_bar);
}

void DrawDialog(const DrawCtx& ctx, const Layout& lay, const MenuState& st)
{
    DrawConfirmDialogBox(ctx.canvas,
                         ConfirmDialogSpec{
                             .scrim = lay.panel,
                             .box = lay.dialog,
                             .buttons = lay.dialog_btn,
                             .lines = lay.dialog_lines,
                             .labels = {ctx.Text("menu.hint.cancel", "Cancel"),
                                        ctx.Text("menu.hint.confirm", "Confirm")},
                             .selected = st.dialog_btn,
                             .font = ctx.font,
                             .radius = ctx.radius,
                             .alpha = ctx.alpha,
                         },
                         ctx.theme);
}

Rect ResolveFocusedRect(const Layout& lay, const Model& model, const MenuState& st) noexcept
{
    switch (MenuInteractionOf(model, st))
    {
    case MenuInteraction::Dialog:
        return lay.dialog_btn[static_cast<std::size_t>(core::Clamp(st.dialog_btn, 0, 1))];
    case MenuInteraction::Grid:
        if (lay.grid_cards.empty())
        {
            return {};
        }
        return lay.grid_cards[static_cast<std::size_t>(core::Clamp(
            st.CurrentFrame().focus_index, 0, static_cast<int>(lay.grid_cards.size()) - 1))];
    case MenuInteraction::Tabs:
        return lay.tabs[static_cast<std::size_t>(
            core::Clamp(ActiveTabIndex(model, st), 0, static_cast<int>(kMaxMenuTabs) - 1))];
    case MenuInteraction::EditValue:
    case MenuInteraction::Rows:
        break;
    }
    const int target = ActiveFocusIndex(model, st);
    const auto& rows = ActiveRows(model, st);
    for (const RowBox& b : lay.rows)
    {
        if (b.index == target && rows[static_cast<std::size_t>(target)].Focusable())
        {
            return b.row;
        }
    }
    return {};
}

bool EditingNumericSlider(const Model& model, const MenuState& st) noexcept
{
    if (!st.IsEditing())
    {
        return false;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    if (!std::cmp_less(st.editing_row, rows.size()))
    {
        return false;
    }
    const Row& row = rows[static_cast<std::size_t>(st.editing_row)];
    return row.slider && row.options.empty();
}

std::size_t SetEditingFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints,
                                  const Model& model, const MenuState& st, Device device)
{
    const auto& [select, back, move, tabs, change] = kMenuHints;
    std::size_t count = 0U;
    hints[count++] = {.label = "Done", .nav = select.nav};
    hints[count++] = change;
    if (EditingNumericSlider(model, st))
    {
        hints[count++] =
            device == Device::Keyboard
                ? HintSpec{.label = "Coarse", .literal = "Shift"}
                : HintSpec{.label = "Coarse", .nav = {NavKey::CoarsePrev, NavKey::CoarseNext}};
        hints[count++] = HintSpec{.label = "Accelerate", .literal = "Hold"};
    }
    hints[count++] = {.label = "Cancel", .nav = back.nav};
    return count;
}

std::size_t SetModalFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints, const Model& model,
                                const MenuFocus& focus, const MenuState& st, Device device)
{
    const auto& [select, back, move, tabs, change] = kMenuHints;
    switch (MenuInteractionOf(model, st))
    {
    case MenuInteraction::Dialog:
    {
        const std::array dialog_hints = {select, HintSpec{.label = "Cancel", .nav = back.nav},
                                         HintSpec{.label = "Move", .nav = change.nav}};
        std::ranges::copy(dialog_hints, hints.begin());
        return dialog_hints.size();
    }
    case MenuInteraction::Grid:
        std::ranges::copy(kGridHints, hints.begin());
        if (focus.confirm != nullptr)
        {
            hints.front().label = focus.confirm;
        }
        return kGridHints.size();
    case MenuInteraction::EditValue:
        return SetEditingFooterHints(hints, model, st, device);
    case MenuInteraction::Tabs:
    case MenuInteraction::Rows:
        break;
    }
    if (model.IsSearchPage() && st.search_typing)
    {
        hints[0] = {.label = "Browse", .nav = select.nav};
        hints[1] = {.label = "Cancel", .nav = back.nav};
        return kSearchTypingHintCount;
    }
    return 0U;
}

std::size_t SetMenuFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints, const Model& model,
                               const MenuFocus& focus, const MenuState& st, Device device)
{
    if (const std::size_t modal = SetModalFooterHints(hints, model, focus, st, device); modal != 0U)
    {
        return modal;
    }
    const auto& [select, back, move, tabs, change] = kMenuHints;
    std::size_t count = 0U;
    if (focus.confirm != nullptr)
    {
        hints[count++] = {.label = focus.confirm, .nav = select.nav};
    }
    if (focus.adjustable)
    {
        hints[count++] = change;
    }
    if (focus.secondary != nullptr)
    {
        hints[count++] = {.label = focus.secondary, .nav = {NavKey::Secondary, NavKey::Count}};
    }
    hints[count++] = back;
    if (focus.confirm != nullptr || focus.adjustable)
    {
        hints[count++] = move;
    }
    if (model.in_subpage)
    {
        return count;
    }
    const HintSpec tab_hint =
        device == Device::Keyboard ? HintSpec{.label = "Tabs", .literal = "Tab"} : tabs;
    if (count < kMaxMenuFooterHints)
    {
        hints[count++] = tab_hint;
    }
    if (model.open_search && count < kMaxMenuFooterHints)
    {
        hints[count++] = kSearchHint;
    }
    return count;
}

void LocalizeFooterHints(const DrawCtx& ctx, std::span<HintSpec> hints)
{
    static constexpr auto kLabels = std::to_array<std::pair<std::string_view, std::string_view>>({
        {"Select", "menu.hint.select"},       {"Toggle", "menu.hint.toggle"},
        {"Choose", "menu.hint.choose"},       {"Edit", "menu.hint.edit"},
        {"Expand", "menu.hint.expand"},       {"Collapse", "menu.hint.collapse"},
        {"Coarse", "menu.hint.coarse"},       {"Accelerate", "menu.hint.accelerate"},
        {"Back", "menu.hint.back"},           {"Move", "menu.hint.move"},
        {"Tabs", "menu.hint.tabs"},           {"Change", "menu.hint.change"},
        {"Open", "menu.hint.open"},           {"Done", "menu.hint.done"},
        {"Adjust", "menu.hint.adjust"},       {"Browse", "menu.hint.browse"},
        {"Cancel", "menu.hint.cancel"},       {"Confirm", "menu.hint.confirm"},
        {"Load", "menu.hint.load"},           {"Save", "menu.hint.save"},
        {"Delete", "menu.hint.delete"},       {"Action", "menu.hint.action"},
        {"Load/Save", "menu.hint.load_save"}, {"Search", "menu.hint.search"},
        {"Unbind", "menu.hint.unbind"},
    });
    const std::span labels(kLabels);
    for (auto& hint : hints)
    {
        if (hint.label == nullptr)
        {
            continue;
        }
        const auto found =
            std::ranges::find(labels, hint.label, &decltype(kLabels)::value_type::first);
        if (found != labels.end())
        {
            hint.label = ctx.Text(found->second, found->first).data();
        }
    }
}

void DrawMenuFooter(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
                    Device device, const Keybindings& bindings)
{
    std::array<HintSpec, kMaxMenuFooterHints> hints{};
    const std::size_t count = SetMenuFooterHints(hints, model, ctx.focus, st, device);
    LocalizeFooterHints(ctx, std::span(hints).first(count));
    const bool gs = ctx.theme.HasGameStyle();
    const core::BuildInfo& build = core::GetBuildInfo();
    const std::string version_status = core::FormatDisplayVersion(build.version, build.git_commit);
    DrawFooterHintBar(ctx.canvas,
                      FooterHintBarSpec{
                          .area = lay.footer,
                          .font = lay.font,
                          .hint_font = lay.font * MetricsFor(gs).footer_font_scale,
                          .status_font = lay.font * MetricsFor(gs).footer_font_scale,
                          .alpha = ctx.alpha,
                          .pad = 0.0F,
                          .hints = std::span(hints).first(count),
                          .status = version_status,
                          .probe_name = "menu-footer",
                          .draw_box = true,
                      },
                      device, bindings, ctx.theme);
}

}

MenuInteraction MenuInteractionOf(const Model& model, const MenuState& st) noexcept
{
    if (st.dialog)
    {
        return MenuInteraction::Dialog;
    }
    if (model.IsGridPage())
    {
        return MenuInteraction::Grid;
    }
    if (st.IsEditing())
    {
        return MenuInteraction::EditValue;
    }
    if (!model.in_subpage && st.in_tabs)
    {
        return MenuInteraction::Tabs;
    }
    return MenuInteraction::Rows;
}

std::string_view FormatSubpageBreadcrumb(const Model& model, std::span<char> buf) noexcept
{
    constexpr std::string_view kSep = " > ";
    if (buf.empty())
    {
        return {};
    }
    if (model.sub_breadcrumb.empty())
    {
        return model.sub_title;
    }
    if (model.sub_title.empty())
    {
        return model.sub_breadcrumb;
    }
    std::size_t out = 0U;
    auto append = [&](std::string_view part)
    {
        const std::size_t copy_n = std::min(part.size(), buf.size() - out);
        std::ranges::copy_n(part.data(), static_cast<std::ptrdiff_t>(copy_n), buf.data() + out);
        out += copy_n;
    };
    append(model.sub_breadcrumb);
    append(kSep);
    append(model.sub_title);
    return {buf.data(), out};
}

std::size_t BuildFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints, const Model& model,
                             const MenuState& st, Device device)
{
    return SetMenuFooterHints(hints, model, DescribeFocus(model, st), st, device);
}

std::string Row::ValueText(int v) const
{
    if (!options.empty())
    {
        return options[static_cast<std::size_t>(
            core::Clamp(v - min, 0, static_cast<int>(options.size()) - 1))];
    }
    return fmt ? fmt(v) : std::to_string(v);
}

namespace
{
void ResetLayout(Layout& lay) noexcept
{
    lay.panel = {};
    lay.rail = {};
    lay.list = {};
    lay.list_frame = {};
    lay.row_area = {};
    lay.scrollbar = {};
    lay.help_bar = {};
    lay.footer = {};
    lay.back = {};
    lay.tabs = {};
    lay.rows.clear();
    lay.grid_cards.clear();
    lay.grid_action_btns.clear();
    lay.focused_rect = {};
    lay.font = 16.0F;
    lay.content_h = 0.0F;
    lay.value_col_w = 0.0F;
    lay.slider_track_w = 0.0F;
    lay.dialog = {};
    lay.dialog_btn = {};
    lay.dialog_lines.clear();
}

void ComputeLayoutInto(const Canvas& c, const Model& model, const MenuState& st,
                       const ui::UITheme& ui_theme, Layout& lay)
{
    ResetLayout(lay);
    LayoutPanels(c, model, st, lay, ui_theme);
    if (model.in_subpage)
    {
        lay.back = lay.tabs.front();
    }
    const bool has_sub_hdr =
        model.in_subpage && (!model.sub_title.empty() || !model.sub_breadcrumb.empty());
    if (model.IsGridPage())
    {
        LayoutGrid(lay, model.grid, has_sub_hdr, ui_theme.HasGameStyle());
    }
    else
    {
        LayoutRows(c, ActiveRows(model, st), ActiveMenuScroll(model, st), lay, has_sub_hdr,
                   ui_theme);
    }
    if (st.dialog)
    {
        LayoutDialog(c, st, lay, ui_theme);
    }
    lay.focused_rect = ResolveFocusedRect(lay, model, st);
}

bool SameRect(const Rect& a, const Rect& b) noexcept
{
    return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
}

void MixHashByte(std::uint64_t& h, std::uint8_t b) noexcept
{
    constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
    h ^= b;
    h *= kFnvPrime;
}

void MixHashInt(std::uint64_t& h, std::uint64_t v) noexcept
{
    for (int i = 0; i < 8; ++i)
    {
        MixHashByte(h, static_cast<std::uint8_t>(v & 0xFFU));
        v >>= 8U;
    }
}

void MixHashString(std::uint64_t& h, std::string_view s) noexcept
{
    MixHashInt(h, s.size());
    for (char ch : s)
    {
        MixHashByte(h, static_cast<std::uint8_t>(ch));
    }
}

std::uint64_t ComputeLayoutContentHash(const Model& model, const MenuState& st,
                                       const Layout& lay) noexcept
{
    constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
    std::uint64_t h = kFnvOffset;
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        MixHashString(h, model[static_cast<std::size_t>(i)].name);
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    MixHashInt(h, lay.rows.size());
    for (const RowBox& b : lay.rows)
    {
        MixHashInt(h, static_cast<std::uint64_t>(b.index));
        if (b.index < 0 || !std::cmp_less(b.index, rows.size()))
        {
            continue;
        }
        const Row& r = rows[static_cast<std::size_t>(b.index)];
        const std::uint64_t flags = (static_cast<std::uint64_t>(r.kind)) |
                                    (static_cast<std::uint64_t>(r.visible) << 4U) |
                                    (static_cast<std::uint64_t>(r.enabled) << 5U) |
                                    (static_cast<std::uint64_t>(r.expanded) << 6U) |
                                    (static_cast<std::uint64_t>(r.slider) << 7U) |
                                    (static_cast<std::uint64_t>(static_cast<bool>(r.detail)) << 8U);
        MixHashInt(h, flags);
        MixHashInt(h, static_cast<std::uint64_t>(r.min));
        MixHashInt(h, static_cast<std::uint64_t>(r.max));
        MixHashString(h, r.id);
        MixHashString(h, r.label);
        MixHashInt(h, r.options.size());
        for (const std::string& opt : r.options)
        {
            MixHashString(h, opt);
        }
        MixHashInt(h, r.badges.size());
        for (const std::string& badge : r.badges)
        {
            MixHashString(h, badge);
        }
    }
    return h;
}

bool CachedLayoutMatches(const MenuState::CachedLayout& cache, const Canvas& c, const Model& model,
                         const MenuState& st, const ui::UITheme& ui_theme) noexcept
{
    if (!cache.valid || !cache.layout || cache.model != &model)
    {
        return false;
    }
    const UIFrame& f = c.Frame();
    const bool gs = ui_theme.HasGameStyle();
    const int cursor_w = static_cast<int>(GameCursorWidth(ui_theme));
    const bool has_emblem = ui_theme.emblem.front() != 0;
    return SameRect(cache.window, f.Window()) && SameRect(cache.safe, f.Safe()) &&
           cache.dpi == f.dpi && cache.ui_scale == f.scale && cache.game_style == gs &&
           cache.game_skin == ui_theme.game_skin && cache.ui_font == ui_theme.ui_font &&
           cache.cursor_w == cursor_w && cache.has_emblem == has_emblem &&
           cache.localization == model.localization && cache.tab_count == model.tab_count &&
           cache.tab_id == model.tab_id && cache.state_tab_id == st.tab_id &&
           cache.page_id == model.page_id && cache.sub_title == model.sub_title &&
           cache.sub_breadcrumb == model.sub_breadcrumb && cache.in_subpage == model.in_subpage &&
           cache.page_layout == model.page_layout && cache.grid_columns == model.grid.columns &&
           cache.row_count == ActiveRows(model, st).size() &&
           cache.scroll == ActiveMenuScroll(model, st) && cache.dialog == st.dialog &&
           cache.dialog_text == st.dialog_text && cache.editing_row == st.editing_row &&
           cache.grid_cards == model.grid.cards.size() &&
           cache.grid_actions == model.grid.actions.size() &&
           cache.content_hash == ComputeLayoutContentHash(model, st, *cache.layout);
}

void StoreCachedLayout(const MenuState& st, const Canvas& c, const Model& model,
                       const ui::UITheme& ui_theme, const Layout& lay)
{
    MenuState::CachedLayout& cache = st.cached_layout;
    const UIFrame& f = c.Frame();
    cache.model = &model;
    cache.localization = model.localization;
    cache.row_count = ActiveRows(model, st).size();
    cache.tab_count = model.tab_count;
    cache.editing_row = st.editing_row;
    cache.grid_columns = model.grid.columns;
    cache.tab_id = model.tab_id;
    cache.state_tab_id = st.tab_id;
    cache.page_id = model.page_id;
    cache.sub_title = model.sub_title;
    cache.sub_breadcrumb = model.sub_breadcrumb;
    cache.dialog_text = st.dialog_text;
    cache.window = f.Window();
    cache.safe = f.Safe();
    cache.dpi = f.dpi;
    cache.ui_scale = f.scale;
    cache.scroll = ActiveMenuScroll(model, st);
    cache.in_subpage = model.in_subpage;
    cache.dialog = st.dialog;
    cache.game_style = ui_theme.HasGameStyle();
    cache.game_skin = ui_theme.game_skin;
    cache.ui_font = ui_theme.ui_font;
    cache.has_emblem = ui_theme.emblem.front() != 0;
    cache.cursor_w = static_cast<int>(GameCursorWidth(ui_theme));
    cache.page_layout = model.page_layout;
    cache.grid_cards = model.grid.cards.size();
    cache.grid_actions = model.grid.actions.size();
    cache.content_hash = ComputeLayoutContentHash(model, st, lay);
    cache.valid = true;
}

Layout& EnsureCacheBuffer(const MenuState& st)
{
    if (!st.cached_layout.layout)
    {
        st.cached_layout.layout = std::make_shared<Layout>();
    }
    return *st.cached_layout.layout;
}
} // namespace

Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st,
                     const ui::UITheme& ui_theme)
{
    Layout lay;
    ComputeLayoutInto(c, model, st, ui_theme, lay);
    return lay;
}

Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse,
              const ui::UITheme& ui_theme, runtime::SkinSfxID* sfx_out)
{
    st.cached_layout.Invalidate();
    ClampFocus(st, model);
    Layout& lay = EnsureCacheBuffer(st);
    ComputeLayoutInto(c, model, st, ui_theme, lay);
    // Dispatch once against this layout. A click may open a different view.
    const MenuInteraction interaction = MenuInteractionOf(model, st);
    if (HasNav(fired, NavKey::Back) || MouseRequestsBack(lay, mouse) ||
        (interaction != MenuInteraction::Dialog && mouse.ClickedIn(lay.back)))
    {
        fired = Bit(NavKey::Back);
    }
    else if (mouse.clicked)
    {
        fired = 0U;
    }
    const std::string shown_page(st.CurrentPageID());
    const std::string prev_tab = st.tab_id;
    const float prev_scroll = ActiveMenuScroll(model, st);
    const bool prev_dialog = st.dialog;
    const std::string prev_dialog_text = st.dialog_text;
    const Result res = fired != 0U ? Navigate(model, st, fired, sfx_out)
                                   : HandleMouse(c, lay, model, st, mouse, ui_theme, sfx_out);
    st.last_mouse = mouse.pos;
    // A newly opened page arrives with the next model; clamp against the rows this model owns.
    if (st.CurrentPageID() != shown_page)
    {
        st.cached_layout.Invalidate();
        return res;
    }
    ClampFocus(st, model);
    const bool view_changed = res == Result::Changed || st.tab_id != prev_tab ||
                              ActiveMenuScroll(model, st) != prev_scroll ||
                              st.dialog != prev_dialog || st.dialog_text != prev_dialog_text;
    if (view_changed && !model.IsGridPage())
    {
        ComputeLayoutInto(c, model, st, ui_theme, lay);
    }
    // Recompute after tab navigation. Keep the focused row fully visible.
    if (!model.IsGridPage())
    {
        const float before_scroll = ActiveMenuScroll(model, st);
        KeepFocusVisible(lay, model, st, ui_theme.HasGameStyle());
        if (ActiveMenuScroll(model, st) != before_scroll)
        {
            ComputeLayoutInto(c, model, st, ui_theme, lay);
        }
    }
    lay.focused_rect = ResolveFocusedRect(lay, model, st);
    SyncFocusKey(model, st);
    if (res != Result::Changed && st.tab_id == prev_tab)
    {
        StoreCachedLayout(st, c, model, ui_theme, lay);
    }
    return res;
}

void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const ui::UITheme& ui_theme)
{
    constexpr float kGameOpenCutoff = 0.85F;
    Layout& lay = EnsureCacheBuffer(st);
    const bool cache_hit = CachedLayoutMatches(st.cached_layout, c, model, st, ui_theme);
    st.cached_layout.Invalidate();
    if (!cache_hit)
    {
        ComputeLayoutInto(c, model, st, ui_theme, lay);
    }
    else
    {
        lay.focused_rect = ResolveFocusedRect(lay, model, st);
    }
    const DrawCtx ctx{c,
                      ui_theme,
                      lay.font,
                      lay.font * kRadiusFrac,
                      alpha,
                      DescribeFocus(model, st),
                      model.localization};
    const bool gs = ui_theme.HasGameStyle();
    c.Fill(c.Frame().Window(), ctx.Col(Color4(0.0F, 0.0F, 0.0F, MetricsFor(gs).scrim_alpha)));
    c.Note(ProbeKind::Region, "menu", lay.panel);
    if (gs)
    {
        DrawGameWindow(c, lay.list_frame, ui_theme, alpha, 0);
        if (alpha < kGameOpenCutoff)
        {
            DrawGameWindow(c, lay.rail, ui_theme, alpha, 0);
            return;
        }
    }
    else
    {
        DrawThemedPanel(c, lay.panel, ui_theme, alpha, ctx.radius);
    }
    if (!lay.focused_rect.Empty())
    {
        c.Note(ProbeKind::Region, "focus", lay.focused_rect);
    }
    DrawTabs(ctx, lay, model, st, title);
    if (model.in_subpage && model.page_layout == PageLayoutKind::Grid)
    {
        DrawGrid(ctx, lay, model, st);
    }
    else if (model.in_subpage && model.page_layout == PageLayoutKind::Custom && model.custom_draw)
    {
        DrawSubpageHeader(ctx, lay, model);
        model.custom_draw(ctx.canvas, lay.row_area, ctx.theme);
    }
    else
    {
        DrawRows(ctx, lay, model, st);
    }
    DrawHelpBar(ctx, lay);
    DrawMenuFooter(ctx, lay, model, st, device, bindings);
    if (st.dialog)
    {
        DrawDialog(ctx, lay, st);
    }
}

Row Toggle(std::string label, bool& value, std::string help)
{
    Row r = Choice(
        std::move(label), {"Off", "On"}, [&value] { return value ? 1 : 0; },
        [&value](int v) { value = v != 0; }, std::move(help));
    r.toggle = true;
    return r;
}

Row Choice(std::string label, std::vector<std::string> options, std::function<int()> get,
           std::function<void(int)> set, std::string help, std::string badge)
{
    Row r;
    r.kind = Row::Kind::Value;
    r.label = std::move(label);
    r.help = std::move(help);
    if (!badge.empty())
    {
        r.badges.push_back(std::move(badge));
    }
    r.max = static_cast<int>(options.size()) - 1;
    r.options = std::move(options);
    r.get = std::move(get);
    r.set = std::move(set);
    return r;
}

Row Number(std::string label, int min, int max, int step, std::string unit,
           std::function<int()> get, std::function<void(int)> set, std::string help,
           std::string badge)
{
    Row r = Slider(std::move(label), min, max, step, std::move(unit), std::move(get),
                   std::move(set), std::move(help), std::move(badge));
    r.slider = false;
    return r;
}

Row Slider(std::string label, int min, int max, int step, std::string unit,
           std::function<int()> get, std::function<void(int)> set, std::string help,
           std::string badge)
{
    Row r;
    r.kind = Row::Kind::Value;
    r.label = std::move(label);
    r.help = std::move(help);
    if (!badge.empty())
    {
        r.badges.push_back(std::move(badge));
    }
    r.min = min;
    r.max = max;
    r.step = step;
    r.slider = true;
    r.get = std::move(get);
    r.set = std::move(set);
    r.fmt = [unit = std::move(unit)](int v) { return std::to_string(v) + unit; };
    return r;
}

Row Action(std::string label, std::function<void()> run, std::function<std::string()> detail,
           std::string confirm, std::string help, std::string badge)
{
    Row r;
    r.label = std::move(label);
    r.help = std::move(help);
    if (!badge.empty())
    {
        r.badges.push_back(std::move(badge));
    }
    r.run = std::move(run);
    r.detail = std::move(detail);
    r.confirm = std::move(confirm);
    return r;
}

Row Expander(std::string label, bool expanded, std::function<void()> toggle, std::string help)
{
    Row r = Action(std::move(label), std::move(toggle), {}, {}, std::move(help));
    r.kind = Row::Kind::Expander;
    r.expanded = expanded;
    return r;
}

Row LinkRow(std::string label, std::string page_id, std::function<std::string()> detail,
            std::string help, std::string badge)
{
    Row r = Action(std::move(label), {}, std::move(detail), {}, std::move(help), std::move(badge));
    r.kind = Row::Kind::Link;
    r.link_page = std::move(page_id);
    return r;
}

Row Header(std::string label)
{
    Row r;
    r.kind = Row::Kind::Header;
    r.label = std::move(label);
    return r;
}

bool& MenuState::ExpanderMap::operator[](std::string_view key)
{
    for (auto& [k, v] : items)
    {
        if (k == key)
        {
            return v;
        }
    }
    return items.emplace_back(std::string(key), false).second;
}

void MenuState::ExpanderMap::erase(std::string_view key)
{
    std::erase_if(items, [key](const auto& item) noexcept { return item.first == key; });
}

bool MenuState::ExpanderMap::Find(std::string_view key, bool default_open) const noexcept
{
    for (const auto& [k, v] : items)
    {
        if (k == key)
        {
            return v;
        }
    }
    return default_open;
}

void MenuState::ExpanderMap::EraseForPage(std::string_view page_id)
{
    std::erase_if(items,
                  [page_id](const auto& item) noexcept
                  {
                      const std::string_view key = item.first;
                      return key == page_id ||
                             (key.starts_with(page_id) && key.size() > page_id.size() &&
                              key[page_id.size()] == ':');
                  });
}

void MenuState::ClearExpandersForPage(std::string_view page_id)
{
    expanders.EraseForPage(page_id);
}

bool MenuState::IsExpanderOpen(std::string_view key, bool default_open) const
{
    return expanders.Find(key, default_open);
}

void MenuState::ToggleExpander(std::string_view key, bool default_open)
{
    const bool current = IsExpanderOpen(key, default_open);
    expanders[key] = !current;
}

void MenuState::ResetTransientOnClose()
{
    std::vector<PageFrame>& frames = FramesFor(tab_id);
    if (frames.size() > 1U)
    {
        frames.resize(1U);
    }
    if (frames.empty())
    {
        frames.push_back(PageFrame{});
    }
    in_tabs = false;
    search_typing = false;
    CurrentFrame().search_query.clear();
    ClearEdit();
    step_multiplier = 1;
    grid_action = 0;
    modified_only = false;
    (void)CloseDialog();
    expanders.clear();
    cached_layout.Invalidate();
}
}
