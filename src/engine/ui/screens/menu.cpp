#include "engine/ui/screens/menu.h"

#include "engine/core/math/hash.h"
#include "engine/core/math/math.h"
#include "engine/ui/screens/menu_internal.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/mod_theme.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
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
using detail::ActiveMenuScroll;
using detail::ActiveRows;
using detail::ActiveTabIndex;
using detail::ComputeLayoutInto;
using detail::EnsureCacheBuffer;
using detail::FirstFocusable;
using detail::GameCursorWidth;
using detail::kFont;
using detail::kHalf;
using detail::kRowBoundaryEpsilon;
using detail::LayoutDialog;
using detail::LayoutGrid;
using detail::LayoutPanels;
using detail::LayoutRows;
using detail::MetricsFor;
using detail::ResolveFocusedRect;
using detail::RowHeight;
using detail::ScrollToFitRow;

constexpr int kWheelScrollRows = 3;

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

int& ActiveFocusRef(MenuState& st) noexcept
{
    return st.CurrentFrame().focus_index;
}

float& ActiveScrollRef(MenuState& st) noexcept
{
    return st.CurrentFrame().scroll;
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
    const auto next64 = core::math::Clamp<std::int64_t>(static_cast<std::int64_t>(cur) + delta,
                                                        r.HardMin(), r.HardMax());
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
        frame.focus_index = cards <= 0 ? 0 : core::math::Clamp(frame.focus_index, 0, cards - 1);
        const int actions = static_cast<int>(model.grid.actions.size());
        st.grid_action = actions <= 0 ? 0 : core::math::Clamp(st.grid_action, 0, actions - 1);
        return;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    int& focus = ActiveFocusRef(st);
    if (rows.empty())
    {
        focus = 0;
        return;
    }
    focus = core::math::Clamp(focus, 0, static_cast<int>(rows.size()) - 1);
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
            const auto index = static_cast<std::size_t>(core::math::Clamp(
                frame.focus_index, 0, static_cast<int>(model.grid.cards.size()) - 1));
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
        core::math::Clamp(frame.focus_index, 0, static_cast<int>(rows.size()) - 1));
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
    const int next = core::math::Clamp(to, 0, max_tab);
    const Tab& tab = model[static_cast<std::size_t>(next)];
    if (tab.id == st.tab_id)
    {
        return false;
    }
    st.SetTab(tab.id, tab.root_page);
    ClampFocus(st, model);
    return true;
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
    // Keep fractional swipe distance while the focused row is fully on screen.
    if (lay.touch_target > 0.0F && !lay.rows.empty() && focus >= lay.rows.front().index &&
        focus <= lay.rows.back().index)
    {
        return;
    }
    float& scroll = ActiveScrollRef(st);
    float y = 0.0F;
    for (int i = 0; i < focus; ++i)
    {
        y += RowHeight(rows[static_cast<std::size_t>(i)], lay.font, game_style, lay.row_scale);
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
        const float h =
            RowHeight(rows[static_cast<std::size_t>(focus)], lay.font, game_style, lay.row_scale);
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
    const bool decline = !back && st.dialog_btn == 0 && static_cast<bool>(st.dialog_cancel);
    auto cancel_run = decline ? std::exchange(st.dialog_cancel, {}) : std::function<void()>{};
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
    if (decline && cancel_run)
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
        cancel_run();
        return Result::Changed;
    }
    EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
    return Result::None;
}

int ResolveGridActionIndex(const GridModel& grid, const MenuState& st, int action_override) noexcept
{
    const int max_action = static_cast<int>(grid.actions.size()) - 1;
    return action_override >= 0 ? core::math::Clamp(action_override, 0, max_action)
                                : core::math::Clamp(st.grid_action, 0, max_action);
}

bool TryOpenGridConfirm(const GridModel& grid, MenuState& st, const GridCard& card, int card_index,
                        int action_index, runtime::SkinSfxID* sfx_out)
{
    const GridAction& action = grid.actions[static_cast<std::size_t>(action_index)];
    if (!action.confirm)
    {
        return false;
    }
    std::string prompt = action.confirm(card, card_index);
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
    const int card_index = core::math::Clamp(st.CurrentFrame().focus_index, 0,
                                             static_cast<int>(grid.cards.size()) - 1);
    const GridCard& card = grid.cards[static_cast<std::size_t>(card_index)];
    const GridAction& action = grid.actions[static_cast<std::size_t>(action_index)];
    if (!action.Available(card))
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

void CycleGridAction(const GridModel& grid, MenuState& st, int step, runtime::SkinSfxID* sfx_out)
{
    const int count = static_cast<int>(grid.actions.size());
    const auto& card = grid.cards[static_cast<std::size_t>(st.CurrentFrame().focus_index)];
    for (int i = 1; i < count; ++i)
    {
        const int next = core::math::PosMod(st.grid_action + i * step, count);
        const auto& action = grid.actions[static_cast<std::size_t>(next)];
        if (action.Available(card))
        {
            st.grid_action = next;
            EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
            return;
        }
    }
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
        core::math::Clamp(prev_col + NavDelta(fired, NavKey::Left, NavKey::Right), 0, cols - 1);
    const int next_row =
        core::math::Clamp(prev_row + NavDelta(fired, NavKey::Up, NavKey::Down), 0, rows - 1);
    const int candidate = (next_row * cols) + next_col;
    st.CurrentFrame().focus_index = core::math::Clamp(candidate, 0, count - 1);
    if (st.CurrentFrame().focus_index != prev)
    {
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    if (const int act_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext); act_dir != 0)
    {
        CycleGridAction(grid, st, act_dir, sfx_out);
    }
    if (HasNav(fired, NavKey::Secondary) && grid.destructive_action >= 0)
    {
        return RunGridAction(model, st, sfx_out, grid.destructive_action);
    }
    if (HasNav(fired, NavKey::Search) && grid.alternate_action >= 0)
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
    return st.PopPage() || model.in_subpage ? Result::None : Result::Close;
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
    if (HasNav(fired, NavKey::Secondary) && row != nullptr && row->enabled && row->secondary_run)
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
            const int next_tab = core::math::PosMod(ActiveTabIndex(model, st) + tab_dir, tab_count);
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

Result ClickEditableValueRow(Row& row, const RowBox& b, MenuState& st, Vec2 pos, bool touch,
                             runtime::SkinSfxID* sfx_out)
{
    if (!touch && !st.IsEditingRow(b.index))
    {
        st.BeginEdit(b.index, row.get());
        EmitSfx(sfx_out, runtime::SkinSfxID::Open);
        return Result::None;
    }
    if (row.slider && !b.track.Empty() && pos.x >= b.track.x0 && pos.x <= b.track.x1 &&
        (!touch || pos.y >= b.value.y0))
    {
        const float t = core::math::Clamp((pos.x - b.track.x0) / b.track.W(), 0.0F, 1.0F);
        const std::int64_t span =
            static_cast<std::int64_t>(row.max) - static_cast<std::int64_t>(row.min);
        const std::int64_t step = std::max<std::int64_t>(1, row.step);
        const std::int64_t steps = std::max<std::int64_t>(1, span / step);
        const std::int64_t v64 =
            static_cast<std::int64_t>(row.min) +
            (std::llround(static_cast<double>(t) * static_cast<double>(steps)) * step);
        const int v =
            static_cast<int>(core::math::Clamp<std::int64_t>(v64, row.HardMin(), row.HardMax()));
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
    if (st.IsEditing())
    {
        st.ClearEdit();
        EmitSfx(sfx_out, runtime::SkinSfxID::Confirm);
    }
    return Result::None;
}

Result ClickRow(Row& row, const RowBox& b, MenuState& st, Vec2 pos, bool touch,
                runtime::SkinSfxID* sfx_out)
{
    if (!row.enabled)
    {
        st.ClearEdit();
        return Result::None;
    }
    if (row.IsEditableValue())
    {
        return ClickEditableValueRow(row, b, st, pos, touch, sfx_out);
    }
    st.ClearEdit();
    return ActivateRow(row, b.index, st, sfx_out);
}

bool TryGridActionMouse(const Layout& lay, const GridModel& grid, MenuState& st, const Mouse& m,
                        runtime::SkinSfxID* sfx_out)
{
    if (grid.cards.empty())
    {
        return false;
    }
    for (std::size_t i = 0U; i < lay.grid_action_btns.size() && i < grid.actions.size(); ++i)
    {
        const auto& button = lay.grid_action_btns[i];
        if (!m.clicked && m.wheel != 0.0F && button.Contains(m.pos))
        {
            CycleGridAction(grid, st, m.wheel > 0.0F ? -1 : 1, sfx_out);
            return true;
        }
        if (m.ClickedIn(button))
        {
            const auto& card = grid.cards[static_cast<std::size_t>(st.CurrentFrame().focus_index)];
            const auto& action = grid.actions[i];
            if (action.Available(card))
            {
                st.grid_action = static_cast<int>(i);
                EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
            }
            return true;
        }
    }
    return false;
}

Result HandleGridMouse(const Layout& lay, const Model& model, MenuState& st, const Mouse& m,
                       bool moved, runtime::SkinSfxID* sfx_out)
{
    if (TryGridActionMouse(lay, model.grid, st, m, sfx_out))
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
        return clicked ? ClickRow(rows[static_cast<std::size_t>(b.index)], b, st, m.pos,
                                  lay.touch_target > 0.0F, sfx_out)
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

void ScrollRows(const Canvas& c, const Layout& lay, const Model& model, MenuState& st,
                const Mouse& mouse, const ui::UITheme& ui_theme)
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
    const float row_h = MetricsFor(game_style).row_h * lay.font * lay.row_scale;
    const float stride =
        static_cast<float>(kWheelScrollRows) * (game_style ? std::ceil(row_h) : row_h);
    float& scroll = ActiveScrollRef(st);
    const float distance = mouse.touch_scroll != 0.0F ? mouse.touch_scroll : mouse.wheel * stride;
    scroll = core::math::Clamp(scroll - distance, 0.0F, max_scroll);

    const Layout scrolled = ComputeLayout(c, model, st, ui_theme);
    if (scrolled.rows.empty())
    {
        return;
    }
    st.in_tabs = false;
    int& focus = ActiveFocusRef(st);
    const int first = scrolled.rows.front().index;
    const int last = scrolled.rows.back().index;
    const int visible = core::math::Clamp(focus, first, last);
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
    const bool moved =
        !model.touch_first && (m.pos.x != st.last_mouse.x || m.pos.y != st.last_mouse.y);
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
    const bool swipe = m.touch_scroll != 0.0F;
    if (!m.clicked && (swipe || m.wheel != 0.0F) &&
        lay.list_frame.Contains(swipe ? m.press_pos : m.pos))
    {
        ScrollRows(c, lay, model, st, m, ui_theme);
        return Result::None;
    }
    return HandleRowsMouse(lay, model, st, m, moved, sfx_out);
}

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
    lay.touch_target = 0.0F;
    lay.preview = {};
    lay.tabs = {};
    lay.rows.clear();
    lay.grid_cards.clear();
    lay.grid_action_btns.clear();
    lay.focused_rect = {};
    lay.font = kFont;
    lay.content_h = 0.0F;
    lay.value_col_w = 0.0F;
    lay.slider_track_w = 0.0F;
    lay.dialog = {};
    lay.dialog_btn = {};
    lay.dialog_lines.clear();
}

bool SameRect(const Rect& a, const Rect& b) noexcept
{
    return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
}

void MixHashInt(std::uint64_t& h, std::uint64_t v) noexcept
{
    h = core::hash::Fnv1a64UpdateLe64(h, v);
}

void MixHashString(std::uint64_t& h, std::string_view s) noexcept
{
    MixHashInt(h, s.size());
    h = core::hash::Fnv1a64Update(h, s);
}

std::uint64_t ComputeLayoutContentHash(const Model& model, const MenuState& st,
                                       const Layout& lay) noexcept
{
    std::uint64_t h = core::hash::kFnv1a64OffsetBasis;
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        MixHashString(h, model[static_cast<std::size_t>(i)].name);
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    MixHashInt(h, st.Previewing() && !st.in_tabs);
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

void StoreCachedLayout(const MenuState& st, const Canvas& c, const Model& model,
                       const ui::UITheme& ui_theme, const Layout& lay)
{
    MenuState::CachedLayout& cache = st.cached_layout;
    const UIFrame& f = c.Frame();
    cache.theme_revision = ThemeRevision();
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
    cache.scale_x = f.scale_x;
    cache.scale_y = f.scale_y;
    cache.font_scale = f.font_scale;
    cache.scroll = ActiveMenuScroll(model, st);
    cache.in_subpage = model.in_subpage;
    cache.touch_first = model.touch_first;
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

} // namespace

namespace detail
{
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

const char* GridActionLabel(const Model& model, const MenuState& st, int index)
{
    const GridModel& grid = model.grid;
    if (grid.cards.empty() || index < 0 || !std::cmp_less(index, grid.actions.size()))
    {
        return nullptr;
    }
    const GridAction& action = grid.actions[static_cast<std::size_t>(index)];
    const auto& card = grid.cards[static_cast<std::size_t>(ActiveFocusIndex(model, st))];
    return action.Available(card) && !action.label.empty() ? action.label.c_str() : nullptr;
}

MenuFocus DescribeGridFocus(const Model& model, const MenuState& st)
{
    if (const char* label = GridActionLabel(model, st, st.grid_action))
    {
        return {model.grid.actions[static_cast<std::size_t>(st.grid_action)].help, label};
    }
    const auto& grid = model.grid;
    if (GridActionLabel(model, st, grid.alternate_action))
    {
        return {grid.actions[static_cast<std::size_t>(grid.alternate_action)].help};
    }
    return {};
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
    if (!row.pack.type.empty())
    {
        return "Toggle";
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
    if (!row.Focusable() || !row.enabled)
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

Layout& EnsureCacheBuffer(const MenuState& st)
{
    if (!st.cached_layout.layout)
    {
        st.cached_layout.layout = std::make_shared<Layout>();
    }
    return *st.cached_layout.layout;
}

bool CachedLayoutMatches(const MenuState::CachedLayout& cache, const Canvas& c, const Model& model,
                         const MenuState& st, const ui::UITheme& ui_theme) noexcept
{
    if (!cache.valid || !cache.layout || cache.theme_revision != ThemeRevision())
    {
        return false;
    }
    const UIFrame& f = c.Frame();
    const bool gs = ui_theme.HasGameStyle();
    const int cursor_w = static_cast<int>(GameCursorWidth(ui_theme));
    const bool has_emblem = ui_theme.emblem.front() != 0;
    return SameRect(cache.window, f.Window()) && SameRect(cache.safe, f.Safe()) &&
           cache.dpi == f.dpi && cache.scale_x == f.scale_x && cache.scale_y == f.scale_y &&
           cache.font_scale == f.font_scale && cache.game_style == gs &&
           cache.game_skin == ui_theme.game_skin && cache.ui_font == ui_theme.ui_font &&
           cache.cursor_w == cursor_w && cache.has_emblem == has_emblem &&
           cache.localization == model.localization && cache.tab_count == model.tab_count &&
           cache.tab_id == model.tab_id && cache.state_tab_id == st.tab_id &&
           cache.page_id == model.page_id && cache.sub_title == model.sub_title &&
           cache.sub_breadcrumb == model.sub_breadcrumb && cache.in_subpage == model.in_subpage &&
           cache.touch_first == model.touch_first && cache.page_layout == model.page_layout &&
           cache.grid_columns == model.grid.columns &&
           cache.row_count == ActiveRows(model, st).size() &&
           cache.scroll == ActiveMenuScroll(model, st) && cache.dialog == st.dialog &&
           cache.dialog_text == st.dialog_text && cache.editing_row == st.editing_row &&
           cache.grid_cards == model.grid.cards.size() &&
           cache.grid_actions == model.grid.actions.size() &&
           cache.content_hash == ComputeLayoutContentHash(model, st, *cache.layout);
}

void ComputeLayoutInto(const Canvas& c, const Model& model, const MenuState& st,
                       const ui::UITheme& ui_theme, Layout& lay)
{
    ResetLayout(lay);
    LayoutPanels(c, model, st, lay, ui_theme);
    if (model.in_subpage && lay.back.Empty())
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

} // namespace detail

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

std::string Row::ValueText(int v) const
{
    if (!options.empty())
    {
        return options[static_cast<std::size_t>(
            core::math::Clamp(v - min, 0, static_cast<int>(options.size()) - 1))];
    }
    return fmt ? fmt(v) : std::to_string(v);
}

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
    search_origin = {};
    search_destination.clear();
    search_typing = false;
    CurrentFrame().search_query.clear();
    ClearEdit();
    step_multiplier = 1;
    grid_action = 0;
    modified_only = false;
    live_preview = false;
    showing_before = false;
    compare_mode = CompareMode::Off;
    compare_ref_label.clear();
    compare_draft_label.clear();
    (void)CloseDialog();
    expanders.clear();
    cached_layout.Invalidate();
}

} // namespace ui
