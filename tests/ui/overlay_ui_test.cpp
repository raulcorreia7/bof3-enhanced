#include "../suite.h"
#include "engine/core/feature_flags.h"
#include "engine/core/math/geometry.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/metrics.h"
#include "engine/features/registry.h"
#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "engine/modding/script/manifest.h"
#include "engine/platform/api/events.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/input/touch_pad.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/ui/menu/mod_menu_contributor.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/console.h"
#include "engine/ui/screens/dev_hud.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/skin_atlas.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "overlay_ui_test_common.h"
#include "psx/cdrom/disc.h"
#include "psx/pad/pad_bits.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/ui_skin.h"
#include "ui_raster.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::test
{

ui::PageFrame& RootFrameFor(ui::MenuState& st, int tab)
{
    auto& frames = st.FramesFor(kTabIds[static_cast<std::size_t>(tab)]);
    if (frames.empty())
    {
        frames.push_back(
            ui::PageFrame{.page_id = std::string(kTabIds[static_cast<std::size_t>(tab)]),
                          .focus_key = {},
                          .scroll = 0.0F,
                          .search_query = {},
                          .focus_index = 0});
    }
    return frames.front();
}

int& TabFocus(ui::MenuState& st, int tab)
{
    return RootFrameFor(st, tab).focus_index;
}

float& TabScroll(ui::MenuState& st, int tab)
{
    return RootFrameFor(st, tab).scroll;
}

void SetTabFocus(ui::MenuState& st, int tab, int index)
{
    auto& frame = RootFrameFor(st, tab);
    frame.focus_index = index;
    frame.focus_key.clear();
}

void SetFocus(ui::MenuState& st, int index)
{
    st.FocusIndex() = index;
    st.CurrentFrame().focus_key.clear();
}

bool OnPage(const ui::MenuState& st, std::string_view page_id)
{
    return st.HasSubPage() && st.CurrentPageID() == page_id;
}

int TabIndexOf(const ui::MenuState& st)
{
    for (std::size_t i = 0; i < kTabIds.size(); ++i)
    {
        if (kTabIds[i] == st.tab_id)
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

void RootPage(ui::MenuState& st)
{
    auto& frames = st.FramesFor(st.tab_id);
    if (frames.size() > 1U)
    {
        frames.resize(1U);
    }
}

void ShowTestPage(ui::MenuState& st, std::string_view page_id)
{
    auto& frames = st.FramesFor(st.tab_id);
    if (frames.empty())
    {
        frames.push_back(ui::PageFrame{.page_id = std::string(st.tab_id),
                                       .focus_key = {},
                                       .scroll = 0.0F,
                                       .search_query = {},
                                       .focus_index = 0});
    }
    else if (frames.size() > 1U)
    {
        frames.resize(1U);
    }
    frames.push_back(ui::PageFrame{.page_id = std::string(page_id),
                                   .focus_key = {},
                                   .scroll = 0.0F,
                                   .search_query = {},
                                   .focus_index = 0});
    st.in_tabs = false;
}

void ResetTabFocus(ui::MenuState& st)
{
    st.tab_id = "play";
    st.ClearHistory();
    for (std::size_t tab = 0; tab < kTabIds.size(); ++tab)
    {
        auto& frame = RootFrameFor(st, static_cast<int>(tab));
        frame.focus_index = 0;
        frame.focus_key.clear();
        frame.scroll = 0.0F;
    }
}

void InitManualTabs(ui::Model& model)
{
    if (!model.tabs.empty())
    {
        return;
    }
    model.tabs.resize(kTabIds.size());
    for (std::size_t i = 0; i < kTabIds.size(); ++i)
    {
        model.tabs[i].id = std::string(kTabIds[i]);
        model.tabs[i].root_page = std::string(kTabIds[i]);
        model.tabs[i].name = i == 0 ? "Game" : ("Tab" + std::to_string(i));
    }
    model.tab_count = static_cast<int>(model.tabs.size());
}

void RunNavStep(const ui::Canvas& canvas, MenuFixture& fx, ui::MenuState& st, const NavStep& step,
                int index)
{
    ui::Result res = ui::Result::None;
    for (int i = 0; i < step.times; ++i)
    {
        res = ui::Update(canvas, fx.model, st, step.keys, ui::Mouse{});
        if (res == ui::Result::Close)
        {
            break;
        }
    }
    const std::string tag = "step " + std::to_string(index);
    CHECK_MSG(TabIndexOf(st) == step.tab, tag + " tab " + std::to_string(TabIndexOf(st)));
    CHECK_MSG(step.in_tabs == st.in_tabs, tag + " in_tabs");
    if (!st.in_tabs)
    {
        const int tab = TabIndexOf(st);
        CHECK_MSG(TabFocus(st, tab) == step.row, tag + " row " + std::to_string(TabFocus(st, tab)));
    }
    CHECK_MSG(fx.slider == step.slider, tag + " slider");
    CHECK_MSG(fx.choice == step.choice, tag + " choice");
    CHECK_MSG(fx.flag == step.flag, tag + " flag");
    CHECK_MSG(res == step.result, tag + " result");
}

void TestAtlasGrowthKeepsEarlierGlyphs()
{
    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    constexpr float kFirstPx = 12.0F;
    constexpr int kMaxGrowthSizes = 160;
    Gui gui;
    gui.Begin(kSize);
    gui.backend->AddText({0.0F, 0.0F}, kFirstPx, 0xFFFFFFFFU, "S", false);
    const float first_v = gui.backend->CaptureDrawData().vertices[2].v;
    constexpr float kFractionalSize = 23.5F;
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1, {}));
    gui.backend->AddText({0.25F, 0.25F}, kFractionalSize, 0xFFFFFFFFU, "V\nAV", false);
    const auto vertices = gui.backend->CaptureDrawData().vertices;
    const auto advance =
        canvas.Measure("AV", kFractionalSize).x - canvas.Measure("V", kFractionalSize).x;
    CHECK(std::abs(vertices[12].x - vertices[4].x - advance) <= 1.0F);
    CHECK(vertices[8].x == std::round(vertices[8].x));
    CHECK(vertices[8].y == std::round(vertices[8].y));
    std::string glyphs;
    for (char ch = '!'; ch <= '~'; ++ch)
    {
        glyphs.push_back(ch);
    }
    for (int px = 1;
         px <= kMaxGrowthSizes && gui.backend->CaptureDrawData().vertices[2].v == first_v; ++px)
    {
        gui.backend->AddText({0.0F, 0.0F}, kFirstPx + static_cast<float>(px), 0xFFFFFFFFU, glyphs,
                             (px % 2) != 0);
    }
    const auto data = gui.backend->CaptureDrawData();
    CHECK_MSG(data.vertices[2].v != first_v, "atlas grew while drawing");
    const std::span<const ui::DrawVertex> quad(data.vertices.data(), 4U);
    for (const ui::DrawVertex& a : quad)
    {
        for (const ui::DrawVertex& b : quad)
        {
            CHECK_MSG(a.y != b.y || a.v == b.v, "an earlier glyph keeps one v per edge");
        }
    }
    gui.End();
}

void TestMouseHover()
{
    Gui gui;
    gui.Begin(ui::Vec2(1280.0F, 720.0F));
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}));
    {
        const ui::UIFrame f75 = ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}, {}, 0.75F);
        const ui::UIFrame f100 = ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}, {}, 1.0F);
        const ui::UIFrame f150 = ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}, {}, 1.5F);
        const ui::UIFrame f200 = ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}, {}, 2.0F);
        CHECK_MSG(f75.scale < f100.scale && f100.scale < f150.scale && f150.scale <= f200.scale,
                  "UI scale percentage monotonically scales overlay frames");
        CHECK_MSG(f200.scale <= 720.0F / 300.0F && f200.scale <= 1280.0F / 480.0F,
                  "UI scale stays clamped within safe screen bounds");
    }
    MenuFixture fx;
    ui::MenuState st;
    ResetTabFocus(st);
    (void)ui::Update(canvas, fx.model, st, 0U, ui::Mouse{});
    const ui::Layout lay = ui::ComputeLayout(canvas, fx.model, st);
    bool found = false;
    for (const ui::RowBox& b : lay.rows)
    {
        if (b.index != 6)
        {
            continue;
        }
        found = true;
        ui::Mouse m;
        m.pos = ui::Vec2((b.row.x0 + b.row.x1) * 0.5F, (b.row.y0 + b.row.y1) * 0.5F);
        (void)ui::Update(canvas, fx.model, st, 0U, m);
        CHECK_MSG(TabFocus(st, kTabPlay) == 6, "hover focuses the row under the mouse");
        m.clicked = true;
        (void)ui::Update(canvas, fx.model, st, 0U, m);
        CHECK_MSG(fx.ran == 10, "click runs the hovered row's action");
    }
    CHECK_MSG(found, "row 6 is laid out");
    const ui::Rect tab1 = lay.tabs[1];
    ui::Mouse over_tab;
    over_tab.pos = ui::Vec2((tab1.x0 + tab1.x1) * 0.5F, (tab1.y0 + tab1.y1) * 0.5F);
    (void)ui::Update(canvas, fx.model, st, 0U, over_tab);
    CHECK_MSG(st.tab_id == "play" && TabFocus(st, kTabPlay) == 6,
              "moving the mouse across tabs preserves the pane");
    over_tab.clicked = true;
    (void)ui::Update(canvas, fx.model, st, 0U, over_tab);
    CHECK_MSG(st.tab_id == "gameplay" && !st.in_tabs && TabFocus(st, kTabGameplay) == 0,
              "clicking a tab opens its pane");
    gui.End();
}

void CheckSlideOffCancelsClick(const ui::Canvas& canvas, MenuFixture& fx, ui::MenuState& st,
                               const ui::Layout& lay, std::size_t row_idx)
{
    const ui::RowBox& box = lay.rows.at(row_idx);
    const ui::Mouse slide_off{{box.row.x1 + 20.0F, box.row.y0 + 1.0F},
                              true,
                              false,
                              0.0F,
                              {box.value.x0 + 2.0F, box.row.y0 + 1.0F}};
    (void)ui::Update(canvas, fx.model, st, 0U, slide_off);
    CHECK_MSG(fx.slider == 60, "sliding off a value row before release cancels the click");
}

void CheckSelectToEditKeyboard(const ui::Canvas& canvas, MenuFixture& fx, ui::MenuState& st)
{
    constexpr int kFlagRow = 2;
    constexpr int kLevelRow = 3;
    constexpr int kModeRow = 5;
    const auto press = [&](int row, ui::NavKey key)
    {
        SetTabFocus(st, kTabPlay, row);
        return ui::Update(canvas, fx.model, st, ui::Bit(key), ui::Mouse{});
    };
    CHECK((press(kFlagRow, ui::NavKey::Right) == ui::Result::None && !fx.flag));
    CHECK((press(kLevelRow, ui::NavKey::Right) == ui::Result::None && fx.slider == 50));
    CHECK((press(kModeRow, ui::NavKey::Right) == ui::Result::None && fx.choice == 0));
    CHECK((press(kFlagRow, ui::NavKey::Confirm) == ui::Result::Changed && fx.flag));
    CHECK(!st.IsEditing());
    CHECK(
        (press(kLevelRow, ui::NavKey::Confirm) == ui::Result::None && st.IsEditingRow(kLevelRow)));
    CHECK((press(kLevelRow, ui::NavKey::Down) == ui::Result::None &&
           TabFocus(st, kTabPlay) == kLevelRow));
    CHECK((press(kLevelRow, ui::NavKey::Right) == ui::Result::Changed && fx.slider == 60));
    CHECK((press(kLevelRow, ui::NavKey::Back) == ui::Result::Changed && fx.slider == 50));
    CHECK(!st.IsEditing());
    CHECK((press(kModeRow, ui::NavKey::Confirm) == ui::Result::None && st.IsEditingRow(kModeRow)));
    CHECK((press(kModeRow, ui::NavKey::Right) == ui::Result::Changed && fx.choice == 1));
    CHECK((press(kModeRow, ui::NavKey::Confirm) == ui::Result::None && fx.choice == 1));
    CHECK(!st.IsEditing());
}

void TestSelectBeforeChangeAndFooterLayout()
{
    constexpr int kLevelRow = 3;
    Gui gui;
    gui.Begin(ui::Vec2(1280.0F, 720.0F));
    const auto frame = ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame);
    MenuFixture fx;
    ui::MenuState st;
    ResetTabFocus(st);
    CheckSelectToEditKeyboard(canvas, fx, st);

    const ui::Layout lay = ui::ComputeLayout(canvas, fx.model, st);
    const ui::Rect safe = frame.Safe();
    CHECK((lay.panel.y1 <= safe.y1 + 0.5F && lay.footer.y1 <= safe.y1 + 0.5F &&
           lay.footer.y0 >= lay.panel.y0));

    const auto click = [&](int row, float frac)
    {
        for (const ui::RowBox& b : lay.rows)
        {
            if (b.index == row)
            {
                const ui::Mouse m{{b.value.x0 + (b.value.W() * frac), (b.row.y0 + b.row.y1) * 0.5F},
                                  true};
                (void)ui::Update(canvas, fx.model, st, 0U, m);
            }
        }
    };
    click(kLevelRow, 0.75F);
    CHECK((st.IsEditingRow(kLevelRow) && fx.slider == 50));
    click(kLevelRow, 0.75F);
    CHECK(fx.slider == 60);
    CheckSlideOffCancelsClick(canvas, fx, st, lay, kLevelRow);
    gui.End();
}

void TestMixedMenuInput()
{
    Gui gui;
    gui.Begin({1280, 720});
    const ui::Canvas c(gui.backend.get(), ui::MakeFrame({1280, 720}, 1, {}));
    MenuFixture fx;
    ui::MenuState st;
    auto step = [&](ui::NavMask keys, ui::Mouse m = {})
    { return ui::Update(c, fx.model, st, keys, m); };
    auto center = [](ui::Rect r) { return ui::Vec2{(r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2}; };
    step(0);
    auto layout = ui::ComputeLayout(c, fx.model, st);
    const ui::Mouse click{center(layout.focused_rect), true};
    step(kOk, click);
    CHECK(fx.ran == 1);
    CHECK(step(kOk | kBack, click) == ui::Result::Close);
    CHECK(fx.ran == 1);
    step(kD | kR);
    CHECK((TabFocus(st, kTabPlay) == 2 && !fx.flag));
    step(kD, {center(layout.tabs[1])});
    CHECK((TabFocus(st, kTabPlay) == 3 && st.tab_id == "play"));
    step(0, {center(layout.tabs[1])});
    CHECK(st.tab_id == "play");
    const auto& slider = layout.rows.at(3);
    step(0, {{slider.track.x1 - 1, slider.row.y0 + 1}, true});
    CHECK((st.IsEditingRow(3) && fx.slider == 50));
    step(0, {{slider.track.x1 - 1, slider.row.y0 + 1}, true});
    CHECK(fx.slider == 100);
    st.ClearEdit();
    st.dialog = true;
    st.dialog_run = [&] { ++fx.ran; };
    layout = ui::ComputeLayout(c, fx.model, st);
    step(0, {center(layout.dialog_btn[1])});
    CHECK((st.dialog_btn == 1 && fx.ran == 1));
    step(kOk, {{}, false, true});
    CHECK((!st.dialog && !st.dialog_run && fx.ran == 1));
    fx.model[kTabPlay].rows[3] = ui::LinkRow("Open", "display.filters");
    fx.model[kTabPlay].rows[3].run = [&]
    {
        fx.model.in_subpage = true;
        ShowTestPage(st, "display.filters");
    };
    CHECK((step(kR) == ui::Result::None && !st.HasSubPage()));
    CHECK(step(kOk) == ui::Result::Changed);
    CHECK(OnPage(st, "display.filters"));
    layout = ui::ComputeLayout(c, fx.model, st);
    CHECK(!layout.back.Empty());
    step(0, {center(layout.back), true});
    CHECK((!st.HasSubPage() && TabFocus(st, kTabPlay) == 3));
    gui.End();
}

void TestDialogActionSurvivesMenuReset()
{
    Gui gui;
    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    gui.Begin(kSize);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}), &probe);
    MenuFixture fx;
    ui::MenuState st;
    st.ShowPage("play.save_states");
    st.grid_action = 2;
    auto action_state = std::make_shared<int>(0);
    const std::weak_ptr<int> observed = action_state;
    bool survived_reset = false;
    st.dialog = true;
    st.dialog_btn = 1;
    st.dialog_text = "Delete Save State Slot 1?";
    st.dialog_run = [&st, &survived_reset, state = std::move(action_state)]
    {
        auto* const menu = &st;
        auto* const survived = &survived_reset;
        const std::weak_ptr<int> observed_during_action = state;
        menu->ResetTransientOnClose();
        *survived = !observed_during_action.expired();
    };
    ui::Draw(canvas, fx.model, st, ui::Device::PlayStation, DefaultKeybindings(), 1.0F, "Menu");
    CHECK(std::ranges::count(probe.items, "hint-label", &ui::ProbeItem::name) == 3);
    CHECK(ui::Update(canvas, fx.model, st, kOk, {}) == ui::Result::Changed);
    CHECK(survived_reset);
    CHECK((observed.expired() && !st.dialog && !st.dialog_run));
    gui.End();
}

void TestPointerEvents()
{
    Gui gui;
    const ui::Canvas c(gui.backend.get(), ui::MakeFrame({1280, 720}, 1, {}));
    platform::HostEvent e{};
    e.type = platform::HostEventType::MouseWheel;
    e.pointer.mouse_x = 42;
    e.pointer.mouse_y = 70;
    e.pointer.y = 1;
    e.pointer.wheel_flipped = true;
    gui.backend->ProcessEvent(e);
    gui.Begin({1280, 720});
    CHECK((c.Input().mouse_pos.x == 42 && c.Input().mouse_pos.y == 70 &&
           c.Input().mouse_wheel == -1));
    gui.End();
    e.type = platform::HostEventType::MouseButtonDown;
    e.pointer.button = platform::kMouseButtonLeft;
    gui.backend->ProcessEvent(e);
    e.type = platform::HostEventType::WindowFocusLost;
    gui.backend->ProcessEvent(e);
    gui.Begin({1280, 720});
    CHECK(!c.Input().mouse_left_clicked);
    gui.End();
}

void TestNavigation()
{
    Gui gui;
    gui.Begin(ui::Vec2(1280.0F, 720.0F));
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}));
    MenuFixture fx;
    ui::MenuState st;
    ResetTabFocus(st);
    using Res = ui::Result;
    const std::array<NavStep, 24> script = {{
        {kD, 1, 0, 2, false, 50, 0, false, Res::None},
        {kOk, 1, 0, 2, false, 50, 0, true, Res::Changed},
        {kD, 1, 0, 3, false, 50, 0, true, Res::None},
        {kOk, 1, 0, 3, false, 50, 0, true, Res::None},
        {kR, 1, 0, 3, false, 60, 0, true, Res::Changed},
        {kL, 2, 0, 3, false, 40, 0, true, Res::Changed},
        {kOk, 1, 0, 3, false, 40, 0, true, Res::None},
        {kD, 1, 0, 5, false, 40, 0, true, Res::None},
        {kOk, 1, 0, 5, false, 40, 0, true, Res::None},
        {kR, 1, 0, 5, false, 40, 1, true, Res::Changed},
        {kR, 2, 0, 5, false, 40, 2, true, Res::None},
        {kOk, 1, 0, 5, false, 40, 2, true, Res::None},
        {kD, 1, 0, 6, false, 40, 2, true, Res::None},
        {kR, 1, 0, 6, false, 40, 2, true, Res::None},
        {kL, 1, 0, 6, true, 40, 2, true, Res::None},
        {kD, 1, 1, 0, true, 40, 2, true, Res::None},
        {kR, 1, 1, 0, false, 40, 2, true, Res::None},
        {kD, 1, 1, 1, false, 40, 2, true, Res::None},
        {kL, 1, 1, 1, true, 40, 2, true, Res::None},
        {kU, 1, 0, 0, true, 40, 2, true, Res::None},
        // Returning to tab 0 restores row 6; 5 upward steps wrap 6->5->3->2->1->6.
        {kR, 1, 0, 6, false, 40, 2, true, Res::None},
        {kU, 5, 0, 6, false, 40, 2, true, Res::None},
        {kBack, 1, 0, 6, false, 40, 2, true, Res::Close},
        {kL, 1, 0, 6, true, 40, 2, true, Res::None},
    }};
    int n = 0;
    for (const NavStep& step : script)
    {
        RunNavStep(canvas, fx, st, step, n++);
    }
    gui.End();
}

void TestFocusAfterResize()
{
    constexpr int kLastRow = 18;
    Gui gui;
    ui::Model model;
    InitManualTabs(model);
    model[kTabPlay].rows.assign(kLastRow + 1, ui::Action("Row", [] {}));
    ui::MenuState st;

    const ui::Vec2 large{1280.0F, 720.0F};
    gui.Begin(large);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(large, 1.0F, {}));
    for (int i = 0; i < kLastRow; ++i)
    {
        (void)ui::Update(canvas, model, st, kD, {});
    }
    CHECK(TabFocus(st, kTabPlay) == kLastRow);
    CHECK(!ui::ComputeLayout(canvas, model, st).focused_rect.Empty());
    gui.End();

    // At this size the previous scroll offset falls between two row boundaries.
    const ui::Vec2 small{640.0F, 360.0F};
    gui.Begin(small);
    const ui::Canvas resized(gui.backend.get(), ui::MakeFrame(small, 1.0F, {}));
    (void)ui::Update(resized, model, st, 0U, {});
    const ui::Layout lay = ui::ComputeLayout(resized, model, st);
    CHECK(TabFocus(st, kTabPlay) == kLastRow);
    CHECK(!lay.focused_rect.Empty());
    CHECK(lay.focused_rect.Inside(lay.row_area));
    gui.End();
}

void TestTouchMenu()
{
    Gui gui;
    for (const auto size : std::array<ui::Vec2, 3>{{{844, 390}, {390, 844}, {1024, 768}}})
    {
        gui.Begin(size);
        const ui::Rect safe{30, 12, size.x - 24, size.y - 20};
        const ui::Canvas c(gui.backend.get(), ui::MakeFrame(size, 1, {}, safe));
        MenuFixture fx;
        fx.model.touch_first = true;
        auto& rows = fx.model[kTabPlay].rows;
        rows.assign(24, ui::Choice(
                            "Touch Movement Style", {"Off", "D-Pad", "Analog"},
                            [&] { return fx.choice; }, [&](int v) { fx.choice = v; }));
        ui::MenuState st;
        const auto initial = ui::ComputeLayout(c, fx.model, st);
        if (size.x < size.y)
        {
            fx.model.touch_first = false;
            const auto portrait = ui::ComputeLayout(c, fx.model, st);
            CHECK(!portrait.rows.empty());
            CHECK_FALSE(portrait.rows.front().label.Overlaps(portrait.rows.front().value));
            CHECK(portrait.tabs.front().y1 <= portrait.list.y0);
            fx.model.touch_first = true;
        }
        CHECK(initial.panel.Inside(safe));
        CHECK(initial.back.H() >= 48);
        CHECK(initial.tabs.back().Inside(initial.rail));
        CHECK(initial.tabs.front().H() >= 48);
        CHECK(!initial.rows.empty());
        const auto& row = initial.rows.front();
        CHECK_FALSE(row.label.Overlaps(row.value));
        CHECK(row.value.W() >= 96);
        CHECK(row.value.H() >= 48);
        const ui::Mouse tap{row.arrow_r.Centre(), true};
        CHECK(ui::Update(c, fx.model, st, 0, tap) == ui::Result::Changed);
        CHECK((fx.choice == 1 && !st.IsEditing()));
        const float part = row.row.H() / 4.0F;
        const ui::Mouse swipe{initial.back.Centre(), false, false, -1.0F, row.row.Centre(), -part};
        for (int i = 0; i < 5; ++i)
        {
            ui::Update(c, fx.model, st, 0, swipe);
        }
        const auto scrolled = ui::ComputeLayout(c, fx.model, st);
        CHECK(!scrolled.rows.empty());
        CHECK(scrolled.rows.front().index == 1);
        CHECK(scrolled.focused_rect.Inside(scrolled.row_area));
        CHECK(ui::Update(c, fx.model, st, 0, {initial.back.Centre(), true}) == ui::Result::Close);
        gui.End();
    }
}

void TestKeyboardAndWheelScrolling()
{
    constexpr int kLastRow = 40;
    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    Gui gui;
    gui.Begin(kSize);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}));
    ui::Model model;
    InitManualTabs(model);
    model[kTabPlay].rows.assign(kLastRow + 1, ui::Action("Row", [] {}));
    model[kTabPlay].rows.front() = ui::Header("Options");
    ui::MenuState st;

    const auto key = [&](SDL_Scancode code)
    {
        std::array<bool, SDL_SCANCODE_COUNT> keys{};
        keys[static_cast<std::size_t>(code)] = true;
        return ui::Update(canvas, model, st, ui::NavSampler{}.Sample({}, keys).Held(), {});
    };
    key(SDL_SCANCODE_END);
    CHECK((TabFocus(st, kTabPlay) == kLastRow && TabScroll(st, 0) > 0.0F));
    key(SDL_SCANCODE_HOME);
    CHECK((TabFocus(st, kTabPlay) == 1 && TabScroll(st, 0) == 0.0F));

    auto layout = ui::ComputeLayout(canvas, model, st);
    const ui::Vec2 pointer{layout.row_area.x0 + 1.0F, layout.row_area.y0 + 1.0F};
    (void)ui::Update(canvas, model, st, 0U, {pointer, false, false, -2.0F});
    layout = ui::ComputeLayout(canvas, model, st);
    CHECK((TabScroll(st, 0) > 0.0F && !layout.rows.empty() && layout.rows.front().index >= 6));
    CHECK(layout.focused_rect.Inside(layout.row_area));

    key(SDL_SCANCODE_E);
    key(SDL_SCANCODE_Q);
    CHECK((st.tab_id == "play" && TabFocus(st, kTabPlay) == 1 && TabScroll(st, 0) == 0.0F));
    gui.End();
}

std::string Describe(const ui::ProbeItem& it)
{
    return it.name + " [" + std::to_string(it.rect.x0) + "," + std::to_string(it.rect.y0) + " " +
           std::to_string(it.rect.x1) + "," + std::to_string(it.rect.y1) + "]";
}

void CheckProbe(const ui::Probe& probe, const ui::Rect& window, const std::string& tag,
                bool regions_disjoint)
{
    constexpr float kSlack = 0.5F;
    const ui::Rect win{window.x0 - kSlack, window.y0 - kSlack, window.x1 + kSlack,
                       window.y1 + kSlack};
    CHECK_MSG(!probe.items.empty(), tag + " drew nothing");
    for (std::size_t i = 0; i < probe.items.size(); ++i)
    {
        const ui::ProbeItem& a = probe.items[i];
        CHECK_MSG(a.rect.Inside(win), tag + " outside window: " + Describe(a));
        for (std::size_t j = i + 1U; j < probe.items.size(); ++j)
        {
            const ui::ProbeItem& b = probe.items[j];
            const bool leaves = a.kind != ui::ProbeKind::Region && b.kind != ui::ProbeKind::Region;
            const bool regions = a.kind == ui::ProbeKind::Region && b.kind == ui::ProbeKind::Region;
            if (((leaves) || (regions && regions_disjoint)) && a.rect.Overlaps(b.rect))
            {
                CHECK_MSG(false, tag + " overlap: " + Describe(a) + " vs " + Describe(b));
            }
        }
    }
}

void CheckMenuLayoutMatrix(ui::Vec2 win, const ui::UIFrame& frame, ui::Backend* backend,
                           const Keybindings& bindings, const std::string& size_tag)
{
    for (int tab = 0; tab < 4; ++tab)
    {
        for (int dialog = 0; dialog < 2; ++dialog)
        {
            backend->BeginFrame(win);
            ui::Probe probe;
            const ui::Canvas canvas(backend, frame, &probe);
            MenuFixture fx;
            ui::MenuState st;
            for (int t = 0; t < 6; ++t)
            {
                SetTabFocus(st, t, 1);
            }
            st.tab_id = kTabIds[static_cast<std::size_t>(tab)];
            st.dialog = dialog != 0;
            st.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
            ui::Draw(canvas, fx.model, st, ui::Device::PlayStation, bindings, 1.0F, "Menu");
            CheckProbe(probe, frame.Safe(),
                       size_tag + " menu tab " + std::to_string(tab) +
                           (dialog != 0 ? " dialog" : ""),
                       false);
            backend->EndFrame();
        }
    }
}

void CheckHUDLayoutMatrix(ui::Vec2 win, const ui::UIFrame& frame, ui::Backend* backend,
                          const RuntimeMetrics& metrics, const std::vector<OsdToast>& toasts,
                          const Keybindings& bindings, const std::string& size_tag)
{
    for (int level = 1; level <= 2; ++level)
    {
        for (int corner = 0; corner < 4; ++corner)
        {
            backend->BeginFrame(win);
            ui::Probe probe;
            const ui::Canvas canvas(backend, frame, &probe);
            RewindBarViewData rewind;
            rewind.frame_count = 50;
            rewind.cursor = 20;
            rewind.buffered_seconds = 12.0F;
            HUDScene scene;
            scene.metrics = &metrics;
            scene.level = level;
            scene.corner = corner;
            scene.banner = true;
            scene.input_display = true;
            scene.fast_forward = true;
            scene.toasts = toasts;
            scene.rewind = &rewind;
            scene.bindings = &bindings;
            DrawHUDScene(canvas, scene);
            CheckProbe(probe, frame.Safe(),
                       size_tag + " hud level " + std::to_string(level) + " corner " +
                           std::to_string(corner),
                       true);
            backend->EndFrame();
        }
    }
}

void TestLayoutMatrix()
{
    constexpr std::array<Size, 4> kSizes = {{
        {640.0F, 360.0F, 1.0F},
        {1280.0F, 720.0F, 2.0F},
        {2560.0F, 1080.0F, 1.0F},
        {720.0F, 1280.0F, 1.0F},
    }};
    Gui gui;
    const Keybindings bindings = DefaultKeybindings();
    std::vector<OsdToast> toasts;
    toasts.push_back({"Saved to slot 1", ui::kAccent, 2.0F, 3.0F});
    toasts.push_back(
        {"A rather long notification text that must be shortened to fit", ui::kAccent, 2.0F, 3.0F});
    RuntimeMetrics metrics;
    metrics.warn_audio = true;
    const auto check = [&](const Size& sz, const ui::Rect& safe)
    {
        const ui::Vec2 win(sz.w, sz.h);
        const float pw = sz.h * 4.0F / 3.0F;
        const ui::Rect game{std::max(0.0F, (sz.w - pw) * 0.5F), 0.0F,
                            std::min(sz.w, (sz.w + pw) * 0.5F), sz.h};
        const ui::UIFrame frame = ui::MakeFrame(win, sz.dpi, game, safe);
        const std::string size_tag = std::to_string(static_cast<int>(sz.w)) + "x" +
                                     std::to_string(static_cast<int>(sz.h)) + "@" +
                                     std::to_string(sz.dpi) + (safe.Empty() ? "" : " inset");
        CheckMenuLayoutMatrix(win, frame, gui.backend.get(), bindings, size_tag);
        CheckHUDLayoutMatrix(win, frame, gui.backend.get(), metrics, toasts, bindings, size_tag);
    };
    for (const Size& sz : kSizes)
    {
        check(sz, {});
    }
    check({915.0F, 412.0F, 1.0F}, {44.0F, 0.0F, 871.0F, 388.0F});
    check({412.0F, 915.0F, 1.0F}, {0.0F, 40.0F, 412.0F, 891.0F});
    check({1280.0F, 720.0F, 1.0F}, {64.0F, 36.0F, 1216.0F, 684.0F});
}

PadToken ExpectedNavButton(ui::NavKey key, ui::Device device)
{
    if (device == ui::Device::Switch)
    {
        switch (key)
        {
        case ui::NavKey::Confirm:
            return PadToken::East;
        case ui::NavKey::Back:
            return PadToken::South;
        default:
            break;
        }
    }
    return ui::kNavBindings[static_cast<std::size_t>(key)].pad;
}

template <std::size_t N>
void CheckHintTable(const std::array<ui::HintSpec, N>& table, const Keybindings& bindings,
                    ui::Device device, const std::string& tag)
{
    for (const ui::HintSpec& h : table)
    {
        const std::vector<ui::Chip> chips = ui::HintChips(h, bindings, device);
        CHECK_MSG(!chips.empty() || h.action != InputAction::Count || h.literal != nullptr,
                  tag + " no chips for " + h.label);
        for (const ui::Chip& c : chips)
        {
            CHECK_MSG(!c.text.empty(), tag + " empty chip text for " + h.label);
        }
        if (h.action != InputAction::Count)
        {
            const std::vector<ui::Chip> want = ui::BindingChips(bindings, h.action, device);
            CHECK_MSG(chips.size() == want.size(), tag + " hint not from binding: " + h.label);
            for (std::size_t i = 0; i < std::min(chips.size(), want.size()); ++i)
            {
                CHECK_MSG(chips[i].text == want[i].text,
                          tag + " hint text differs from binding: " + h.label);
            }
        }
        else if (h.nav[0] != ui::NavKey::Count && device != ui::Device::Keyboard)
        {
            const auto want = ui::PadChip(device, ExpectedNavButton(h.nav[0], device));
            CHECK_MSG(chips[0].text == want.text, tag + " hint not from nav table: " + h.label);
        }
    }
}

void TestHintsAndGlyphs()
{
    auto overrides = DefaultKeybindings();
    overrides.confirm_layout = ConfirmLayout::Japanese;
    CHECK(ui::HintChips(ui::kMenuHints.front(), overrides, ui::Device::Xbox).front().text ==
          ui::PadChip(ui::Device::Xbox, PadToken::East).text);
    overrides.confirm_layout = ConfirmLayout::Western;
    CHECK(ui::HintChips(ui::kMenuHints.front(), overrides, ui::Device::Switch).front().text ==
          ui::PadChip(ui::Device::Switch, PadToken::South).text);

    struct Family
    {
        ui::Device device;
        bool colored;
    };

    constexpr std::array<Family, 4> kFamilies = {{
        {ui::Device::Keyboard, false},
        {ui::Device::PlayStation, true},
        {ui::Device::Xbox, true},
        {ui::Device::Switch, false},
    }};
    const Keybindings bindings = DefaultKeybindings();
    Gui gui;
    gui.Begin({960, 720});
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame({960, 720}, 1, {}));
    std::array<std::string, 4> confirm;
    std::array<std::string, 4> back;
    std::size_t i = 0;
    for (const Family& fam : kFamilies)
    {
        const std::string tag = "device " + std::to_string(static_cast<int>(fam.device));
        const auto chips = ui::HintChips(ui::kMenuHints.front(), bindings, fam.device);
        const float drawn = ui::DrawChips(canvas, {10, 10}, 17.5F, chips);
        CHECK(std::abs(drawn - ui::ChipsWidth(canvas, chips, 17.5F)) < 0.01F);
        CheckHintTable(ui::kMenuHints, bindings, fam.device, tag);
        CheckHintTable(ui::kRewindHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPauseHints, bindings, fam.device, tag);
        CheckHintTable(ui::kRadialHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPickerHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPickerSuccessHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPickerPathHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPickerSheetHints, bindings, fam.device, tag);
        CheckHintTable(ui::kFatalHints, bindings, fam.device, tag);
        CheckHintTable(ui::kUpdateModalHints, bindings, fam.device, tag);
        if (fam.device != ui::Device::Keyboard)
        {
            const ui::Chip south = ui::PadChip(fam.device, PadToken::South);
            const ui::Chip east = ui::PadChip(fam.device, PadToken::East);
            const ui::Color32 neutral = ui::PadChip(fam.device, PadToken::LeftShoulder).color;
            CHECK_MSG(south.text != east.text, tag + " face labels");
            CHECK_MSG((south.color != neutral) == fam.colored, tag + " face colour family");
            confirm[i] = south.text;
            back[i] = east.text;
        }
        ++i;
    }
    auto theme = ui::MakeNeutralTheme();
    theme.ui_font = ui::UIFontMode::Pixel;
    constexpr std::string_view kLabel = "Boss Scaling Mode";
    const auto full = ui::MeasureUIText(canvas, kLabel, 24.0F, theme);
    CHECK(ui::FitLabelSize(canvas, kLabel, 24.0F, full.x, theme) == 24.0F);
    const auto compact = ui::FitLabelSize(canvas, kLabel, 24.0F, full.x * 0.6F, theme);
    CHECK(compact == 12.0F);
    CHECK(ui::FitUIText(canvas, kLabel, compact, full.x * 0.6F, theme) == kLabel);
    gui.End();
    CHECK(confirm[1] != confirm[2]);
    CHECK(confirm[3] != back[3]);
    CHECK(back[1] != back[2]);
}

constexpr std::uint32_t Act(InputAction a)
{
    return 1U << static_cast<unsigned>(a);
}

struct RadialFrame
{
    bool held;
    std::uint32_t trigger;
    bool close = false;
};

struct RadialCase
{
    const char* name;
    std::vector<RadialFrame> frames;
    std::string modes;
};

char ModeChar(OverlayMode mode)
{
    if (mode == OverlayMode::Radial)
    {
        return 'R';
    }
    if (mode == OverlayMode::MainMenu)
    {
        return 'M';
    }
    return 'H';
}

std::string RunRadialCase(OverlayController& controller, const OverlayConfig& config,
                          const RadialCase& tc)
{
    controller.Install(config);
    OverlayState& ov = controller.State();
    std::string modes;
    for (const RadialFrame& f : tc.frames)
    {
        if (f.close)
        {
            ui::detail::CloseAllMenus(ov);
        }
        RouterOutput router;
        router.radial_held = f.held;
        router.shell_triggers = f.trigger;
        router.shell_active = f.held ? Act(InputAction::Radial) : 0U;
        controller.AfterVBlank(router, false, FrameSample{});
        modes += ModeChar(ov.mode);
    }
    controller.Close();
    return modes;
}

void TestHeldFastForward()
{
    Settings settings;
    settings.fast_forward_speed = 8U;
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    controller.Install(config);
    InputRouter router;
    PadDeviceState pad;
    auto& left = pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)];
    const auto poll = [&](std::uint32_t keys = 0U)
    {
        controller.PollFastForward(router.Update(keys, pad));
        return controller.FastForwardSteps();
    };
    for (const bool toggle : {false, true})
    {
        settings.fast_forward_toggle = toggle;
        left = true;
        CHECK(poll() == 8U);
        CHECK(poll() == 8U);
        left = false;
        CHECK(poll() == 1U);
        CHECK(poll(Act(InputAction::FastForward)) == 8U);
        CHECK(poll() == (toggle ? 8U : 1U));
    }
    left = true;
    CHECK(poll() == 8U);
    left = false;
    CHECK(poll() == 8U);
    CHECK(poll(Act(InputAction::FastForward)) == 1U);

    // Hold mode: cancelling radial-toggled FF via FastForward must not immediately re-enable FF
    // while the key remains held, and must resume normal hold behavior after release.
    CHECK(poll(0U) == 1U);
    settings.fast_forward_toggle = true;
    CHECK(poll(Act(InputAction::FastForward)) == 8U);
    CHECK(poll(0U) == 8U);
    settings.fast_forward_toggle = false;
    CHECK(controller.FastForwardSteps() == 8U);
    CHECK(poll(Act(InputAction::FastForward)) == 1U);
    CHECK(poll(Act(InputAction::FastForward)) == 1U);
    CHECK(poll(0U) == 1U);
    CHECK(poll(Act(InputAction::FastForward)) == 8U);
    CHECK(poll(0U) == 1U);
    controller.Close();

    config.host.vanilla = true;
    controller.Install(config);
    left = true;
    CHECK(poll() == 1U);
    controller.Close();
}

void TestStickMenuPriority()
{
    Settings settings;
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    for (const PadToken first : {PadToken::LeftStick, PadToken::RightStick})
    {
        controller.Install(config);
        InputRouter router;
        PadDeviceState pad;
        pad.buttons[static_cast<std::size_t>(first)] = true;
        for (int i = 0; i < 6; ++i)
        {
            controller.AfterVBlank(router.Update(0U, pad), false, {});
        }
        CHECK(controller.State().mode ==
              (first == PadToken::RightStick ? OverlayMode::Radial : OverlayMode::Hidden));
        pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
        pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
        controller.AfterVBlank(router.Update(0U, pad), false, {});
        CHECK(controller.State().mode == OverlayMode::MainMenu);
        CHECK(!controller.State().fast_forward_active);
        controller.Close();
    }
}

void TestRadialSequence()
{
    constexpr std::uint32_t kMenu = 1U << static_cast<unsigned>(InputAction::Menu);
    const RadialFrame off{false, 0U};
    const RadialFrame on{true, 0U};
    const RadialFrame chord{true, kMenu};
    const RadialFrame menu{false, kMenu};
    const RadialFrame close{true, 0U, true};
    const std::array<RadialCase, 5> cases = {{
        {"tap opens and a second tap closes", {on, off, off, on, off}, "HRRHH"},
        {"hold opens once and stays open", {on, on, on, on, on, on, on, off, off}, "HHHHRRRRR"},
        {"menu chord never flickers into radial",
         {on, on, chord, on, on, on, on, on, on, on, off, off},
         "HHMMMMMMMMMM"},
        {"menu key alone", {off, menu, off, off}, "HMMM"},
        {"held through menu close stays hidden until re-press",
         {chord, on, on, close, on, on, on, on, on, on, off, on, on, on, on, on, on},
         "MMMHHHHHHHHHHHHRR"},
    }};
    Settings settings;
    FakeInputController input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.input = &input;
    for (const RadialCase& tc : cases)
    {
        const std::string modes = RunRadialCase(controller, config, tc);
        CHECK_MSG(modes == tc.modes, std::string(tc.name) + ": " + modes + " expected " + tc.modes);
    }
}

// F8 cycles the HUD through Off, which frees the tracker; the overlay must follow the live one.
void TestMetricsHUDCycleFollowsLiveTracker()
{
    Settings settings;
    settings.metrics_hud_mode = 1;
    HudController hud;
    hud.OnSettings(settings);
    FakeInputController input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.input = &input;
    config.host.metrics = [&hud]() -> MetricsTracker* { return hud.Metrics(); };
    config.host.on_settings_changed = [&hud, &settings]() { hud.OnSettings(settings); };
    controller.Install(config);
    RouterOutput press;
    press.shell_triggers = Act(InputAction::MetricsHUD);
    const RouterOutput idle;
    for (int i = 0; i < 3; ++i)
    {
        controller.AfterVBlank(press, true, FrameSample{});
        controller.AfterVBlank(idle, true, FrameSample{});
    }
    CHECK_MSG(settings.metrics_hud_mode == 1, "F8 x3 returns to Simple");
    CHECK_MSG(hud.Metrics() != nullptr && hud.Metrics()->Count() > 0U,
              "re-enabled HUD tracker receives samples");
    controller.Close();
}

void Shot(const std::string& dir, const std::string& name, ui::Backend* backend, ui::Vec2 size)
{
    backend->EndFrame();
    ui_test::Raster raster(static_cast<int>(size.x), static_cast<int>(size.y));
    raster.Draw(backend->CaptureDrawData());
    CHECK_MSG(raster.Save(std::format("{}/{}.png", dir, name)), "save " + name);
}

void TestTitleLabel()
{
    Gui gui;
    Settings settings;
    runtime::Game game;
    game.read_title_menu = []
    { return runtime::TitleMenu{.ready = true, .next_choice_y = 0.5F, .opacity = 1.0F}; };
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.offscreen = true;
    config.host.game = &game;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.boot_phase = BootPhase::Running;
    ov.backend_phase = ui::OverlayBackendPhase::Ready;
    const auto draw = [&]
    {
        ui::detail::DrawOverlayFrame(ov, 0.0F);
        return gui.backend->CaptureDrawData().vertices.size();
    };
    const auto title = game.read_title_menu;
    const auto original = draw();
    CHECK(original > 0);
    // Offscreen frames can leave the title before the first GPU upload.
    CHECK_FALSE(gui.backend->HasGPUDrawCommands());
    game.read_title_menu = [] { return runtime::TitleMenu{}; };
    CHECK(draw() == 0);

    game.read_title_menu = title;
    CHECK(ov.localization.LoadCatalog("version = 1\n[strings]\n'title.settings' = 'X'\n"));
    const auto translated = draw();
    CHECK((translated > 0 && translated < original));
    settings.title_settings_shortcut = false;
    CHECK(draw() == 0);

    ov.active_backend = nullptr;
    controller.Close();
}

void TestTitleSettingsArtSprite()
{
    Gui gui;
    Settings settings;
    runtime::Game game;
    game.read_title_menu = []
    { return runtime::TitleMenu{.ready = true, .next_choice_y = 0.5F, .opacity = 1.0F}; };
    game.read_title_settings_art = [](std::uint32_t* rgba, std::size_t count) noexcept
    {
        if (rgba == nullptr || count < static_cast<std::size_t>(runtime::kTitleSettingsArtW) *
                                           static_cast<std::size_t>(runtime::kTitleSettingsArtH))
        {
            return false;
        }
        std::ranges::fill(std::span<std::uint32_t>(rgba, count), 0xFF88CCFFU);
        return true;
    };
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.game = &game;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.boot_phase = BootPhase::Running;
    const ui::Vec2 size{640.0F, 480.0F};
    const auto frame = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, size.x, size.y});
    const auto draw = [&]
    {
        gui.backend->BeginFrame(size);
        ui::detail::DrawTitleSettings(ov, frame);
        gui.backend->EndFrame();
        return gui.backend->CaptureDrawData().vertices.size();
    };
    CHECK(draw() == 4U);
    CHECK(ov.title_settings.art_texture != ui::kInvalidTexture);
    settings.texture_scale = 2;
    CHECK(draw() == 4U);
    CHECK(ov.title_settings.art_scale == 2);
    ui::detail::ReleaseTitleSettingsTexture(ov);
    CHECK(ov.title_settings.art_texture == ui::kInvalidTexture);
    ov.active_backend = nullptr;
    controller.Close();
}

void CheckTitleSettingsWrapTransitions(OverlayController& controller, OverlayState& ov,
                                       runtime::TitleMenu& menu,
                                       std::vector<runtime::TitleMenuAction>& actions,
                                       runtime::TitleSettingsRow& last_row)
{
    CHECK((controller.FilterTitleSettingsPad(0U) == 0U &&
           last_row == runtime::TitleSettingsRow::Idle));
    CHECK((controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U &&
           ov.title_settings.selected && last_row == runtime::TitleSettingsRow::Lit &&
           actions.size() == 1U && actions.back() == runtime::TitleMenuAction::Move));
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);
    CHECK((controller.FilterTitleSettingsPad(psx::detail::kDown) == 0U &&
           !ov.title_settings.selected && actions.size() == 2U &&
           actions.back() == runtime::TitleMenuAction::SelectFirst));
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);

    menu.first_choice_selected = false;
    menu.last_choice_selected = true;
    CHECK((controller.FilterTitleSettingsPad(psx::detail::kDown) == 0U &&
           ov.title_settings.selected && actions.size() == 3U &&
           actions.back() == runtime::TitleMenuAction::Move));
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);
    CHECK((controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U &&
           !ov.title_settings.selected && actions.size() == 4U &&
           actions.back() == runtime::TitleMenuAction::SelectLast));
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);
}

void TestTitleSettingsNativeSpriteAndWrap()
{
    Gui gui;
    Settings settings;
    runtime::Game game;
    static runtime::TitleMenu s_menu;
    static std::vector<runtime::TitleMenuAction> s_actions;
    static runtime::TitleSettingsRow s_last_row;
    s_menu = runtime::TitleMenu{
        .ready = true,
        .first_choice_selected = true,
        .last_choice_selected = false,
        .native_sprite_active = true,
        .confirm_buttons = psx::detail::kCross,
        .cancel_buttons = psx::detail::kCircle,
        .next_choice_y = 0.633F,
        .opacity = 1.0F,
        .brightness = 0.5F,
    };
    s_actions.clear();
    s_last_row = runtime::TitleSettingsRow::Hidden;
    game.read_title_menu = [] { return s_menu; };
    game.title_menu_action = [](runtime::TitleMenuAction action) { s_actions.push_back(action); };
    game.show_title_settings = [](runtime::TitleSettingsRow row) { s_last_row = row; };

    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.game = &game;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.boot_phase = BootPhase::Running;

    const ui::Vec2 size{640.0F, 480.0F};
    const auto frame = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, size.x, size.y});
    gui.backend->BeginFrame(size);
    ui::detail::DrawTitleSettings(ov, frame);
    gui.backend->EndFrame();
    CHECK(gui.backend->CaptureDrawData().vertices.empty());
    CheckTitleSettingsWrapTransitions(controller, ov, s_menu, s_actions, s_last_row);
    CHECK(ov.localization.LoadCatalog("version = 1\n[strings]\n'title.settings' = 'Ajustes'\n"));
    CHECK((controller.FilterTitleSettingsPad(0U) == 0U &&
           s_last_row == runtime::TitleSettingsRow::IdleLocalized));
    ov.active_backend = nullptr;
    controller.Close();
}

void PopulateTestSkinAssets(runtime::BakedUISkin& s)
{
    s.ps_buttons.fill({0.0F, 0.75F, 0.125F, 0.9375F, 8, 12});
    for (runtime::SkinGlyph& g : s.font_ascii)
    {
        g = {{0.0F, 0.5F, 0.125F, 0.6875F, 8, 12}, 0, 6U, 5U};
    }
    s.font_symbols.fill({0.0F, 0.5F, 0.125F, 0.6875F, 8, 12});
    s.icons8.fill({0.0F, 0.0F, 0.125F, 0.125F, 8, 8});
    s.icons16.fill({0.0F, 0.0F, 0.25F, 0.25F, 16, 16});
    for (runtime::SkinSfxClip& clip : s.sfx)
    {
        clip.sample_rate = runtime::kSkinSfxSampleRate;
        clip.pcm.assign(64U, 1024);
    }
}

runtime::BakedUISkin MakeTestBakedSkin()
{
    runtime::BakedUISkin s;
    s.width = 64;
    s.height = 64;
    s.source_hash = 0x123456789ABCDEF0ULL;
    s.rgba.assign(static_cast<std::size_t>(s.width) * static_cast<std::size_t>(s.height) * 4U,
                  255U);
    s.panel_tile = {0.0F, 0.0F, 0.25F, 0.25F, 16, 16};
    s.panel_tiles.fill(s.panel_tile);
    s.frame = {0.0F,   0.0F,   0.625F, 0.625F, 0.25F, 0.25F,
               0.375F, 0.375F, 16.0F,  16.0F,  16.0F, 16.0F};
    const runtime::SkinUvRect corner{0.0F, 0.0F, 0.25F, 0.25F, 16, 16};
    const runtime::SkinUvRect edge{0.0F, 0.0F, 0.125F, 0.125F, 8, 8};
    s.window_frame = {corner, edge, corner, edge, edge, edge, corner, edge, corner};
    s.scrollbar_thumb = edge;
    s.cursor = {0.625F, 0.0F, 1.0F, 0.2F, 24, 12};
    s.cursor_alt = s.cursor;
    PopulateTestSkinAssets(s);
    return s;
}

class CDummyDisc final : public psx::IDiscSource
{
public:
    std::optional<psx::DiscFile> Find(std::string_view /*path*/) override { return std::nullopt; }

    bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

    [[nodiscard]] std::string Describe() const override { return "dummy"; }
};

struct FakeSkinProvider
{
    int bake_calls = 0;
    runtime::UISkinProviderApi api{
        .ctx = this,
        .source_hash = [](const void*, runtime::AbiDiscReader,
                          std::uint64_t* out_hash) noexcept -> bool
        {
            if (out_hash == nullptr)
            {
                return false;
            }
            *out_hash = 0x123456789ABCDEF0ULL;
            return true;
        },
        .bake = [](const void* ctx, runtime::AbiDiscReader,
                   runtime::AbiSkinSink out_skin) noexcept -> bool
        {
            auto* self = const_cast<FakeSkinProvider*>(static_cast<const FakeSkinProvider*>(ctx));
            if (self == nullptr)
            {
                return false;
            }
            ++self->bake_calls;
            return runtime::EmitBakedSkinToSink(MakeTestBakedSkin(), out_skin);
        },
    };
};

runtime::AbiDiscReader MakeDummyDiscReader(CDummyDisc& disc) noexcept
{
    return {
        .user = &disc,
        .read_file = [](void*, const char*, std::size_t, runtime::AbiBufferSink) noexcept -> bool
        { return false; },
    };
}

void CheckSkinEvictionCycle(OverlayState& ov, ui::Backend* backend, CDummyDisc& disc,
                            FakeSkinProvider& provider, const std::filesystem::path& cache_dir)
{
    const runtime::AbiDiscReader disc_reader = MakeDummyDiscReader(disc);
    CHECK(
        (ov.skin_atlas.TotalBytes() == 0U && !ov.skin_atlas.Loaded() && provider.bake_calls == 0));
    CHECK(ov.skin_atlas.EnsureLoaded(backend, disc_reader, &provider.api, cache_dir));
    CHECK((ov.skin_atlas.Loaded() && ov.skin_atlas.AtlasBytes() > 0U &&
           ov.skin_atlas.SfxBytes() > 0U));
    CHECK(ov.skin_atlas.TotalBytes() == ov.skin_atlas.AtlasBytes() + ov.skin_atlas.SfxBytes());
    CHECK(provider.bake_calls == 1);

    ov.mode = OverlayMode::Hidden;
    ui::detail::TickSkinIdleEviction(ov, 31.0F);
    CHECK((ov.skin_atlas.TotalBytes() == 0U && !ov.skin_atlas.Loaded()));

    CHECK(ov.skin_atlas.EnsureLoaded(backend, disc_reader, &provider.api, cache_dir));
    CHECK((ov.skin_atlas.Loaded() && ov.skin_atlas.SfxBytes() > 0U && provider.bake_calls == 1));
}

void CheckSkinCachePixels(const std::filesystem::path& path)
{
    auto skin = MakeTestBakedSkin();
    skin.rgba.front() = 0x11U;
    skin.rgba.back() = 0x22U;
    CHECK(ui::SaveSkinCache(path, skin));
    runtime::BakedUISkin loaded;
    CHECK(ui::LoadSkinCache(path, skin.source_hash, loaded));
    CHECK(loaded.rgba == skin.rgba);
    const auto size = std::filesystem::file_size(path);
    for (const auto invalid_size : {size + 1U, size - 1U})
    {
        std::filesystem::resize_file(path, invalid_size);
        CHECK(!ui::LoadSkinCache(path, skin.source_hash, loaded));
        CHECK(loaded.rgba == skin.rgba);
    }
}

void TestLazySkinAtlas()
{
    Gui native;
    Settings settings;
    CDummyDisc disc;
    FakeSkinProvider provider;
    runtime::Game game{};
    game.ui_skin = &provider.api;
    FakeInputController input;
    input.Install({});
    const std::filesystem::path tmp_dir =
        std::filesystem::temp_directory_path() / "bof3-ui2d-skin-cache-test";
    std::filesystem::remove_all(tmp_dir);

    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.game = &game;
    cfg.host.disc = &disc;
    cfg.host.settings = &settings;
    cfg.host.input = &input;
    cfg.host.data_dir = tmp_dir;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    CheckSkinEvictionCycle(ov, native.backend.get(), disc, provider, tmp_dir / "cache");
    CheckSkinCachePixels(tmp_dir / "pixels.raw");
    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    std::filesystem::remove_all(tmp_dir);
}

int CountBasicFocusableRows(const ui::Tab& tab)
{
    int count = 0;
    for (const ui::Row& r : tab.rows)
    {
        if (r.Focusable())
        {
            ++count;
        }
    }
    return count;
}

void StepMenuPad(const ui::Canvas& canvas, OverlayState& ov, ui::NavMask keys)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const ui::Result res =
        ui::Update(canvas, model, ov.menu, keys, ui::Mouse{}, ui::detail::ActiveTheme(ov));
    if (res == ui::Result::Changed)
    {
        ui::detail::ApplyMenuChanges(ov);
    }
    else if (res == ui::Result::Close)
    {
        ui::detail::CloseAllMenus(ov);
    }
}

void CheckMenuPadChanges(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    constexpr ui::NavMask kTabNext = ui::Bit(ui::NavKey::TabNext);
    constexpr int kSaveGridRow1Col1 = 6;
    constexpr int kSaveActionSave = 1;
    // Play tab: Open Save States sub-view, navigate 2x5 grid, cycle action, Back.
    if constexpr (core::kSaveStatesEnabled)
    {
        ov.slots.front().summary.occupied = true;
        FocusRowByPad(canvas, ov, kTabPlay, "Save States");
        StepMenuPad(canvas, ov, kOk);
        CHECK(OnPage(ov.menu, "play.save_states"));
        StepMenuPad(canvas, ov, kR);
        StepMenuPad(canvas, ov, kD);
        CHECK(ov.menu.FocusIndex() == kSaveGridRow1Col1);
        StepMenuPad(canvas, ov, kTabNext);
        CHECK(ov.menu.grid_action == kSaveActionSave);
        StepMenuPad(canvas, ov, kBack);
        CHECK(!ov.menu.HasSubPage());
    }

    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab_id == "gameplay");
    FocusRowByPad(canvas, ov, kTabGameplay, "Fast-Forward Speed");
    const unsigned ff_before = settings.fast_forward_speed;
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.fast_forward_speed != ff_before);
    CHECK(!ov.menu.in_tabs);

    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab_id == "display");
    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab_id == "audio");
    FocusRowByPad(canvas, ov, kTabSound, "Master Volume");
    const float vol_before = settings.volume;
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kL);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.volume < vol_before);
    FocusRowByPad(canvas, ov, kTabSound, "Mute");
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.muted);
    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab_id == "controls");
}

void CheckRadialSelection(OverlayState& ov)
{
    // A shoulder press only affects the hovered control. The hub, rewind,
    // fast story and menu must never change the selected save slot.
    ui::detail::SetMode(ov, OverlayMode::Radial);
    for (const int index : {-1, 2, 4, 5})
    {
        ov.radial.hovered = index;
        ov.nav_fired = ui::Bit(ui::NavKey::TabNext);
        ui::detail::DrawRadialMode(ov);
        CHECK(ov.active_slot == 1);
    }
    ov.nav_fired = ui::Bit(ui::NavKey::Down);
    ui::detail::DrawRadialMode(ov);
    CHECK(ov.radial.hovered == 3);
    ov.nav_fired = ui::Bit(ui::NavKey::Up);
    ui::detail::DrawRadialMode(ov);
    CHECK(ov.radial.hovered == 0);
    ov.radial.hovered = -1;
    ov.nav_fired = kBack;
    ui::detail::DrawRadialMode(ov);
    ui::detail::UpdateRadial(ov, {});
}

void CheckRadialPad(OverlayState& ov, Settings& settings)
{
    // 1-press Back closes menu and re-collapses Advanced.
    ov.menu.expanders["play:advanced"] = true;
    ui::detail::CloseAllMenus(ov);
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(!ov.menu.IsExpanderOpen("play:advanced"));

    if constexpr (!core::kSaveStatesEnabled)
    {
        ui::detail::SetMode(ov, OverlayMode::Radial);
        ov.radial.hovered = -1;
        ov.nav_fired = ui::Bit(ui::NavKey::Right);
        ui::detail::DrawRadialMode(ov);
        CHECK(ov.radial.hovered == 1);
        ov.cfg.host.open_card_save = [] { return true; };
    }
    CheckRadialSelection(ov);
    // Tap to open, then navigate and confirm without holding R3.
    RouterOutput r{};
    r.radial_held = true;
    ui::detail::UpdateRadial(ov, r);
    r.radial_held = false;
    ui::detail::UpdateRadial(ov, r);
    CHECK(ov.mode == OverlayMode::Radial);
    ov.nav_fired = ui::Bit(ui::NavKey::TabNext) | ui::Bit(ui::NavKey::Right);
    ui::detail::DrawRadialMode(ov);
    if constexpr (core::kSaveStatesEnabled)
    {
        CHECK(ov.active_slot == 2);
    }
    CHECK(ov.radial.hovered == 0);
    ov.nav_fired = ui::Bit(ui::NavKey::Right);
    ui::detail::DrawRadialMode(ov);
    CHECK(ov.radial.hovered == 1);
    if constexpr (!core::kSaveStatesEnabled)
    {
        ui::detail::DrawRadialMode(ov);
        CHECK(ov.radial.hovered == 2);
    }
    // With save states, the empty rewind timeline at position 2 is skipped.
    ui::detail::DrawRadialMode(ov);
    CHECK(ov.radial.hovered == 3);
    ov.nav_fired = kOk;
    ui::detail::DrawRadialMode(ov);
    ui::detail::UpdateRadial(ov, r);
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(ov.fast_forward_active);

    // Confirming Text Speed toggles Instant.
    r.radial_held = true;
    ui::detail::UpdateRadial(ov, r);
    r.radial_held = false;
    ui::detail::UpdateRadial(ov, r);
    CHECK(ov.mode == OverlayMode::Radial);
    ov.radial.hovered = 4;
    ov.nav_fired = kOk;
    ui::detail::DrawRadialMode(ov);
    ui::detail::UpdateRadial(ov, r);
    CHECK(settings.message_speed == kInstantMessageSpeed);
}

void CheckVanillaPad(OverlayState& ov, Settings& settings)
{
    ov.cfg.host.vanilla = true;
    ui::Model vm;
    InitManualTabs(vm);
    ui::detail::BuildMenuModel(ov, vm);
    CHECK(vm.vanilla);
    CHECK(CountBasicFocusableRows(vm[0]) < 6);
    settings.developer_mode = true;
    ui::detail::BuildMenuModel(ov, vm);
    CHECK(vm.tab_count == 6);
}

bool HasRowLabel(const ui::Tab& tab, std::string_view label)
{
    return std::ranges::any_of(tab.rows, [label](const ui::Row& r) { return r.label == label; });
}

int FindRowIndex(const ui::Tab& tab, std::string_view label)
{
    for (std::size_t i = 0; i < tab.rows.size(); ++i)
    {
        if (tab.rows[i].label == label)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void FocusRowByPad(const ui::Canvas& canvas, OverlayState& ov, int tab_idx, std::string_view label)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const int target = FindRowIndex(model[static_cast<std::size_t>(tab_idx)], label);
    CHECK_MSG(target >= 0, "missing row " + std::string(label));
    if (target < 0)
    {
        return;
    }
    ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab_idx)];
    ov.menu.in_tabs = false;
    RootPage(ov.menu);
    int guard = 0;
    while (TabFocus(ov.menu, tab_idx) != target && guard < 40)
    {
        const ui::NavMask dir = TabFocus(ov.menu, tab_idx) < target ? kD : kU;
        StepMenuPad(canvas, ov, dir);
        ++guard;
    }
    CHECK_MSG(TabFocus(ov.menu, tab_idx) == target, "failed to focus row " + std::string(label));
}

void FocusSubRowByPad(const ui::Canvas& canvas, OverlayState& ov, std::string_view prefix)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    int target = -1;
    for (std::size_t i = 0; i < model.sub_rows.size(); ++i)
    {
        if (model.sub_rows[i].kind != ui::Row::Kind::Header &&
            model.sub_rows[i].label.starts_with(prefix))
        {
            target = static_cast<int>(i);
            break;
        }
    }
    CHECK_MSG(target >= 0, "missing sub row " + std::string(prefix));
    if (target < 0)
    {
        return;
    }
    int guard = 0;
    while (ov.menu.FocusIndex() != target && guard < 40)
    {
        StepMenuPad(canvas, ov, ov.menu.FocusIndex() < target ? kD : kU);
        ++guard;
    }
    CHECK_MSG(ov.menu.FocusIndex() == target, "failed to focus sub row " + std::string(prefix));
}

void TestModsMenuNavigation()
{
    constexpr std::size_t kModCount = 24U;
    std::array<bool, kModCount> enabled{};
    bool allow_toggle = true;
    OverlayState ov;
    ov.cfg.mods.count = [&enabled] { return enabled.size(); };
    ov.cfg.mods.name = [](std::size_t i) { return "Test Mod " + std::to_string(i + 1U); };
    ov.cfg.mods.enabled = [&enabled](std::size_t i) { return enabled.at(i); };
    ov.cfg.mods.toggle = [&enabled, &allow_toggle](std::size_t i)
    {
        if (!allow_toggle)
        {
            return false;
        }
        enabled.at(i) = !enabled.at(i);
        return true;
    };

    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "system");
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    const int parent_focus = TabFocus(ov.menu, kTabSystem);
    const float parent_scroll = TabScroll(ov.menu, kTabSystem);
    StepMenuPad(canvas, ov, kOk);
    CHECK((OnPage(ov.menu, "system.mods") && ov.menu.FocusIndex() == 0));

    FocusSubRowByPad(canvas, ov, "Test Mod 1");
    StepMenuPad(canvas, ov, kOk);
    CHECK(enabled.front());
    FocusSubRowByPad(canvas, ov, "Test Mod 24");
    CHECK((ov.menu.CurrentFrame().focus_key == "mod.toggle.23" &&
           ov.menu.CurrentFrame().scroll > 0.0F));
    StepMenuPad(canvas, ov, kOk);
    CHECK((enabled.back() && enabled.front()));
    StepMenuPad(canvas, ov, kOk);
    CHECK((!enabled.back() && enabled.front()));
    allow_toggle = false;
    StepMenuPad(canvas, ov, kOk);
    CHECK(!enabled.back());
    CHECK((!ov.toasts.empty() && ov.toasts.back().text == "Could not enable Test Mod 24"));
    CHECK(ui::detail::DescribeMod(ov, kModCount - 1U).status == ui::PackStatusLabel::Error);
    StepMenuPad(canvas, ov, kBack);
    CHECK((!ov.menu.HasSubPage() && TabFocus(ov.menu, kTabSystem) == parent_focus));
    CHECK(TabScroll(ov.menu, kTabSystem) == parent_scroll);
    StepMenuPad(canvas, ov, kOk);
    CHECK((OnPage(ov.menu, "system.mods") && ov.menu.FocusIndex() == 0 &&
           ov.menu.CurrentFrame().scroll == 0.0F));
    gui.End();
}

#ifdef ENGINE_MOD_MANAGER
void InnSettings(modding::Manifest& info)
{
    CHECK(AppendSetting(info, R"(key="rules"
type="page"
label="Rules")"));
    CHECK(AppendSetting(info, R"(key="free"
parent="rules"
type="toggle"
label="Free rest"
default=false)"));
    CHECK(AppendSetting(info, R"(key="rest"
parent="rules"
type="action"
label="Rest"
visible_when={free=true})"));
}
#endif

void RunCoreOverlayTests()
{
    TestPageRegistryFoundation();
    TestDiscPickerValidation();
    TestDiscPickerRecents();
    TestDiscPickerAccessibilityAndInput();
    TestPickerUpdateResponsiveLayout();
    TestFastRunControls();
    TestSettingsSchemaCoverageAndDynamicVisibility();
    TestGlobalSearchAndNavigation();
    RunHUDAndFontTests();
    TestSaveThumbnailBackendLifetime();
    TestSaveRequestsWaitForSnapshotBoundary();
    TestRewindResetCancelAndLiveOffset();
    TestRewindUIScrubHUDAndRouting();
    TestSaveAlwaysSettleQueueAndCancel();
    TestNavigation();
    TestModsMenuNavigation();
#ifdef ENGINE_MOD_MANAGER
    TestModSettingsPage();
    TestModPlacementContributions();
#endif
    TestInternalsModDisclosure();
    TestModsMenuAvailability();
    TestEmptyPaneNavigation();
    TestModsRuntimeSettings();
    TestTitleLabel();
    TestTitleSettingsArtSprite();
    TestTitleSettingsNativeSpriteAndWrap();
    TestMixedMenuInput();
    TestDialogActionSurvivesMenuReset();
}

void RunInteractionAndThemeTests()
{
    TestPointerEvents();
    TestFocusAfterResize();
    TestKeyboardAndWheelScrolling();
    TestAtlasGrowthKeepsEarlierGlyphs();
    TestMouseHover();
    TestSelectBeforeChangeAndFooterLayout();
    TestLayoutMatrix();
    TestResponsiveTextAndResizeStress();
    TestHintsAndGlyphs();
    TestHeldFastForward();
    TestStickMenuPriority();
    TestRadialSequence();
    TestMetricsHUDCycleFollowsLiveTracker();
    TestLazySkinAtlas();
    TestSearchInput();
    TestSubviewBackRearmsHeldNavigation();
    TestPadOnlySimulation();
    TestRadialSettingsAndBounds();
    TestRadialCheatsWithoutToasts();
    TestGamerOverlayErgonomics();
    TestStructuralThemes();
    TestRebindKeys();
}

void RunInputAndTouchTests()
{
    TestTouchControlsDrawMatchesHitTest();
    TestTouchGamepadFeaturesAndScroll();
    TestTouchMenu();
    TestDevRoomHUDRendersProbes();
    TestDevModeConsoleTabAndOverlays();
    TestFontAtlasCacheFitAndDirtyRect();
    TestHardcoreAndVanillaLockout();
    TestPocketGuideCodexAndLocalReader();
    TestPocketGuideOverlayTransitionAndTitleMenu();
    TestNavigationRepeatAndCyclicTabs();
    TestNavigationStateMachines();
    TestZeroDuplicateOverlayEntries();
    TestConsoleReplAndScriptCommands();
}

} // namespace runtime::test

TEST_CASE("overlay_ui_test: core overlay, interaction, theme, input, and touch")
{
    runtime::test::RunCoreOverlayTests();
    runtime::test::RunInteractionAndThemeTests();
    runtime::test::RunInputAndTouchTests();
}

TEST_CASE("overlay_ui_test: software presenter renders Settings while paused and after resize")
{
    const auto previous = platform::PreferredRenderer();
    const bool headless = platform::IsHeadlessMode();
    platform::PreferOffscreenVideo();
    platform::SetHeadlessMode(false);
    platform::SetPreferredRenderer(platform::RendererMode::Software);
    const bool ready = platform::InitHostPlatform();
    CHECK(ready);
    if (ready)
    {
        runtime::Settings settings;
        ui::OverlayController controller;
        ui::OverlayConfig config;
        config.host.settings = &settings;
        platform::input::TouchInput touch(true);
        SDL_Event back{};
        back.type = SDL_EVENT_KEY_DOWN;
        back.key.key = SDLK_AC_BACK;
        touch.Events().OnEvent({.native = &back});
        CHECK(touch.TakeBack());
        CHECK_FALSE(platform::QuitRequested());
        config.host.open_menu = "settings";
        config.host.offscreen = true;
        controller.Install(config);
        auto* window = static_cast<SDL_Window*>(platform::HostWindowHandle().value);
        CHECK(window != nullptr);
        for (const int width : {960, 1280})
        {
            CHECK(SDL_SetWindowSize(window, width, 540));
            SDL_SyncWindow(window);
            platform::PollHostEvents();
            platform::gfx::HostVideo().Present(false);
            platform::gfx::PresentPausedFrame();
            CHECK(controller.State().mode == ui::OverlayMode::MainMenu);
            CHECK(controller.State().IsGpuReady());
            SDL_Surface* screen = SDL_GetWindowSurface(window);
            CHECK(screen != nullptr);
            if (screen)
            {
                Uint8 r = 0, g = 0, b = 0, a = 0;
                CHECK(SDL_ReadSurfacePixel(screen, width / 2, screen->h / 2, &r, &g, &b, &a));
                CHECK((r != 0 || g != 0 || b != 0));
            }
        }
        controller.Close();
    }
    platform::ShutdownPlatform();
    platform::SetPreferredRenderer(previous);
    platform::SetHeadlessMode(headless);
}
