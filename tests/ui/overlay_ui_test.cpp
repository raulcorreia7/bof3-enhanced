#include "console/cdrom/disc.h"
#include "console/gpu/video.h"
#include "console/pad_bits.h"
#include "console/psyq/libetc.h"

#include "../test_util.h"
#include "base/build_info.h"
#include "base/geometry.h"
#include "base/raii.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/metrics.h"
#include "engine/feature_flags.h"
#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/settings/video_settings.h"
#include "features/cheats/cheats.h"
#include "features/mods/script/manifest.h"
#include "features/registry.h"
#include "features/rewind/rewind.h"
#include "platform/input/touch_pad.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/dev_room.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "runtime/machine.h"
#include "runtime/ui_skin.h"
#include "ui/menu/mod_menu_contributor.h"
#include "ui/menu/setting_row.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/console.h"
#include "ui/screens/dev_hud.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/pocket_guide.h"
#include "ui/screens/settings_internal.h"
#include "ui/screens/views.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/font_atlas.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/skin_atlas.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include "ui_raster.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define CHECK(expr) ::runtime::test::CheckMsg((expr), #expr, __FILE__, __LINE__)
#define CHECK_MSG(expr, msg) ::runtime::test::CheckMsg((expr), (msg), __FILE__, __LINE__)

namespace runtime::test
{
namespace
{
int s_failures = 0;

void CheckMsg(bool ok, const std::string& what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what.c_str());
        ++s_failures;
    }
}

struct Gui
{
    Gui() : backend(std::make_unique<ui::Backend>()) { backend->InitHeadless(); }

    ~Gui()
    {
        if (backend)
        {
            backend->Shutdown();
        }
    }

    Gui(const Gui&) = delete;
    Gui& operator=(const Gui&) = delete;

    void Begin(ui::Vec2 size) const { backend->BeginFrame(size); }

    void End() const { backend->EndFrame(); }

    std::unique_ptr<ui::Backend> backend;
};

constexpr ui::NavMask kU = 1U << static_cast<unsigned>(ui::NavKey::Up);
constexpr ui::NavMask kD = 1U << static_cast<unsigned>(ui::NavKey::Down);
constexpr ui::NavMask kL = 1U << static_cast<unsigned>(ui::NavKey::Left);
constexpr ui::NavMask kR = 1U << static_cast<unsigned>(ui::NavKey::Right);
constexpr ui::NavMask kOk = 1U << static_cast<unsigned>(ui::NavKey::Confirm);
constexpr ui::NavMask kBack = 1U << static_cast<unsigned>(ui::NavKey::Back);
constexpr int kTabPlay = 0;
constexpr int kTabGameplay = 1;
constexpr int kTabDisplay = 2;
constexpr int kTabAudio = 3;
constexpr int kTabSound = kTabAudio;
constexpr int kTabControls = 4;
constexpr int kTabSystem = 5;
constexpr std::array<std::string_view, 6> kTabIds = {"play",  "gameplay", "display",
                                                     "audio", "controls", "system"};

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

struct MenuFixture
{
    bool flag = false;
    int slider = 50;
    int choice = 0;
    int ran = 0;
    ui::Model model;

    MenuFixture()
    {
        InitManualTabs(model);
        model[kTabPlay].name = "Game";
        model[kTabPlay].rows.push_back(ui::Header("Common"));
        model[kTabPlay].rows.push_back(ui::Action("Run", [this] { ++ran; }));
        model[kTabPlay].rows.push_back(ui::Toggle("Flag", flag));
        model[kTabPlay].rows.push_back(ui::Slider(
            "Level", 0, 100, 10, "%", [this] { return slider; }, [this](int v) { slider = v; }));
        model[kTabPlay].rows.push_back(ui::Header("Advanced"));
        model[kTabPlay].rows.push_back(ui::Choice(
            "Mode", {"A", "B", "C"}, [this] { return choice; }, [this](int v) { choice = v; }));
        model[kTabPlay].rows.push_back(ui::Action("Last", [this] { ran += 10; }));
        for (std::size_t t = 1; std::cmp_less(t, model.tab_count); ++t)
        {
            model[t].name = "Tab" + std::to_string(t);
            model[t].rows.push_back(ui::Action("Only", [] {}));
            model[t].rows.push_back(ui::Action("Second", [] {}));
        }
    }
};

struct NavStep
{
    ui::NavMask keys;
    int times;
    int tab;
    int row;
    bool in_tabs;
    int slider;
    int choice;
    bool flag;
    ui::Result result;
};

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

void TestRasterBlendsSharedEdgesOnce()
{
    constexpr int kW = 640;
    constexpr int kH = 360;
    constexpr int kInset = 8;
    constexpr std::size_t kRgba = 4U;
    constexpr ui::Color32 kHalfWhite = 0x80FFFFFFU;
    Gui gui;
    gui.Begin({static_cast<float>(kW), static_cast<float>(kH)});
    gui.backend->AddRectFilled({kInset, kInset, kW - kInset, kH - kInset}, kHalfWhite, 0.0F);
    gui.backend->EndFrame();
    ui_test::Raster raster(kW, kH);
    raster.Draw(gui.backend->CaptureDrawData());
    const auto px = raster.Pixels();
    const auto red = [&](int x, int y)
    { return px[((static_cast<std::size_t>(y) * kW) + static_cast<std::size_t>(x)) * kRgba]; };
    const auto inside = red(kInset, kInset);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            const bool in_rect = x >= kInset && x < kW - kInset && y >= kInset && y < kH - kInset;
            CHECK_MSG(in_rect ? red(x, y) == inside : red(x, y) == red(0, 0),
                      "a translucent quad covers its bounds once, diagonal included");
        }
    }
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
    CHECK(press(kFlagRow, ui::NavKey::Right) == ui::Result::None && !fx.flag);
    CHECK(press(kLevelRow, ui::NavKey::Right) == ui::Result::None && fx.slider == 50);
    CHECK(press(kModeRow, ui::NavKey::Right) == ui::Result::None && fx.choice == 0);
    CHECK(press(kFlagRow, ui::NavKey::Confirm) == ui::Result::Changed && fx.flag);
    CHECK(!st.IsEditing());
    CHECK(press(kLevelRow, ui::NavKey::Confirm) == ui::Result::None && st.IsEditingRow(kLevelRow));
    CHECK(press(kLevelRow, ui::NavKey::Down) == ui::Result::None &&
          TabFocus(st, kTabPlay) == kLevelRow);
    CHECK(press(kLevelRow, ui::NavKey::Right) == ui::Result::Changed && fx.slider == 60);
    CHECK(press(kLevelRow, ui::NavKey::Back) == ui::Result::Changed && fx.slider == 50);
    CHECK(!st.IsEditing());
    CHECK(press(kModeRow, ui::NavKey::Confirm) == ui::Result::None && st.IsEditingRow(kModeRow));
    CHECK(press(kModeRow, ui::NavKey::Right) == ui::Result::Changed && fx.choice == 1);
    CHECK(press(kModeRow, ui::NavKey::Confirm) == ui::Result::None && fx.choice == 1);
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
    CHECK(lay.panel.y1 <= safe.y1 + 0.5F && lay.footer.y1 <= safe.y1 + 0.5F &&
          lay.footer.y0 >= lay.panel.y0);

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
    CHECK(st.IsEditingRow(kLevelRow) && fx.slider == 50);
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
    CHECK(TabFocus(st, kTabPlay) == 2 && !fx.flag);
    step(kD, {center(layout.tabs[1])});
    CHECK(TabFocus(st, kTabPlay) == 3 && st.tab_id == "play");
    step(0, {center(layout.tabs[1])});
    CHECK(st.tab_id == "play");
    const auto& slider = layout.rows.at(3);
    step(0, {{slider.track.x1 - 1, slider.row.y0 + 1}, true});
    CHECK(st.IsEditingRow(3) && fx.slider == 50);
    step(0, {{slider.track.x1 - 1, slider.row.y0 + 1}, true});
    CHECK(fx.slider == 100);
    st.ClearEdit();
    st.dialog = true;
    st.dialog_run = [&] { ++fx.ran; };
    layout = ui::ComputeLayout(c, fx.model, st);
    step(0, {center(layout.dialog_btn[1])});
    CHECK(st.dialog_btn == 1 && fx.ran == 1);
    step(kOk, {{}, false, true});
    CHECK(!st.dialog && !st.dialog_run && fx.ran == 1);
    fx.model[kTabPlay].rows[3] = ui::LinkRow("Open", "display.filters");
    fx.model[kTabPlay].rows[3].run = [&]
    {
        fx.model.in_subpage = true;
        ShowTestPage(st, "display.filters");
    };
    CHECK(step(kR) == ui::Result::None && !st.HasSubPage());
    CHECK(step(kOk) == ui::Result::Changed);
    CHECK(OnPage(st, "display.filters"));
    layout = ui::ComputeLayout(c, fx.model, st);
    CHECK(!layout.back.Empty());
    step(0, {center(layout.back), true});
    CHECK(!st.HasSubPage() && TabFocus(st, kTabPlay) == 3);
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
    CHECK(observed.expired() && !st.dialog && !st.dialog_run);
    gui.End();
}

void TestPointerEvents()
{
    Gui gui;
    const ui::Canvas c(gui.backend.get(), ui::MakeFrame({1280, 720}, 1, {}));
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_WHEEL;
    e.wheel.mouse_x = 42;
    e.wheel.mouse_y = 70;
    e.wheel.y = 1;
    e.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
    gui.backend->ProcessEvent(e);
    gui.Begin({1280, 720});
    CHECK(c.Input().mouse_pos.x == 42 && c.Input().mouse_pos.y == 70 &&
          c.Input().mouse_wheel == -1);
    gui.End();
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_LEFT;
    gui.backend->ProcessEvent(e);
    e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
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
    CHECK(TabFocus(st, kTabPlay) == kLastRow && TabScroll(st, 0) > 0.0F);
    key(SDL_SCANCODE_HOME);
    CHECK(TabFocus(st, kTabPlay) == 1 && TabScroll(st, 0) == 0.0F);

    auto layout = ui::ComputeLayout(canvas, model, st);
    const ui::Vec2 pointer{layout.row_area.x0 + 1.0F, layout.row_area.y0 + 1.0F};
    (void)ui::Update(canvas, model, st, 0U, {pointer, false, false, -2.0F});
    layout = ui::ComputeLayout(canvas, model, st);
    CHECK(TabScroll(st, 0) > 0.0F && !layout.rows.empty() && layout.rows.front().index >= 6);
    CHECK(layout.focused_rect.Inside(layout.row_area));

    key(SDL_SCANCODE_E);
    key(SDL_SCANCODE_Q);
    CHECK(st.tab_id == "play" && TabFocus(st, kTabPlay) == 1 && TabScroll(st, 0) == 0.0F);
    gui.End();
}

struct Size
{
    float w;
    float h;
    float dpi;
};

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
    constexpr std::array<Size, 15> kSizes = {{
        {320.0F, 180.0F, 1.0F},
        {400.0F, 300.0F, 1.0F},
        {640.0F, 360.0F, 2.0F},
        {800.0F, 600.0F, 1.0F},
        {1280.0F, 720.0F, 2.0F},
        {1920.0F, 1080.0F, 1.5F},
        {720.0F, 1280.0F, 1.0F},
        {2560.0F, 1080.0F, 1.0F},
        {1280.0F, 720.0F, 1.0F},
        {3840.0F, 2160.0F, 1.0F},
        {3840.0F, 2160.0F, 2.0F},
        {640.0F, 360.0F, 1.0F},
        {480.0F, 270.0F, 1.0F},
        {900.0F, 300.0F, 1.0F},
        {420.0F, 760.0F, 1.0F},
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
            const ui::Chip want =
                ui::PadChip(device, ui::kNavBindings[static_cast<std::size_t>(h.nav[0])].pad);
            CHECK_MSG(chips[0].text == want.text, tag + " hint not from nav table: " + h.label);
        }
    }
}

void TestHintsAndGlyphs()
{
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
    std::array<std::string, 4> confirm;
    std::array<std::string, 4> back;
    std::size_t i = 0;
    for (const Family& fam : kFamilies)
    {
        const std::string tag = "device " + std::to_string(static_cast<int>(fam.device));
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
    config.settings = &settings;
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
    controller.Close();

    config.vanilla = true;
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
    config.settings = &settings;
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
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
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
    CHudFeature hud;
    hud.OnSettings(settings);
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
    config.metrics = [&hud]() -> MetricsTracker* { return hud.Metrics(); };
    config.on_settings_changed = [&hud, &settings]() { hud.OnSettings(settings); };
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
    CHECK_MSG(raster.Save(dir + "/" + name + ".png"), "save " + name);
}

void TakeMenuScreenshots(const std::string& dir, const std::string& tag, ui::Vec2 win,
                         OverlayState& ov, ui::Backend* backend)
{
    constexpr std::array<const char*, 6> kTabs = {"play",  "gameplay", "display",
                                                  "audio", "controls", "system"};
    const auto menu_shot = [&](const std::string& name)
    {
        backend->BeginFrame(win);
        ui::detail::DrawMainMenuShell(ov);
        Shot(dir, tag + "_menu_" + name, backend, win);
    };
    for (int t = 0; t < 6; ++t)
    {
        ui::detail::OpenMenuOnTab(ov, kTabs[static_cast<std::size_t>(t)]);
        ov.menu_alpha = 1.0F;
        menu_shot(kTabs[static_cast<std::size_t>(t)]);
    }
    const std::string shown_tab = ov.menu.tab_id;
    ov.menu.tab_id = "play";
    ui::detail::NavigateMenuPage(ov, "play.save_states");
    menu_shot("states");
    ov.menu.tab_id = shown_tab;
    ui::detail::NavigateMenuPage(ov, "ui.search");
    ov.menu.SearchQuery() = "output filter";
    menu_shot("search");
    ov.menu.search_typing = true;
    menu_shot("typing");
    ui::detail::CloseAllMenus(ov);
}

void TakeSizeScreenshots(const std::string& dir, const Size& sz, OverlayState& ov,
                         ui::Backend* backend, const RuntimeMetrics& metrics,
                         const Keybindings& bindings)
{
    const ui::Vec2 win(sz.w, sz.h);
    const std::string tag =
        std::to_string(static_cast<int>(sz.w)) + "x" + std::to_string(static_cast<int>(sz.h));
    TakeMenuScreenshots(dir, tag, win, ov, backend);
    ui::detail::SetMode(ov, OverlayMode::Radial);
    backend->BeginFrame(win);
    ui::detail::DrawRadialMode(ov);
    Shot(dir, tag + "_radial", backend, win);
    ui::detail::CloseAllMenus(ov);
    const ui::UIFrame frame = ui::MakeFrame(win, 1.0F, {});
    std::vector<OsdToast> toasts = {{"Saved to slot 1", ui::kAccent, 2.0F, 3.0F}};
    for (int level = 1; level <= 2; ++level)
    {
        backend->BeginFrame(win);
        const ui::Canvas canvas(backend, frame);
        HUDScene scene;
        scene.metrics = &metrics;
        scene.level = level;
        scene.corner = 1;
        scene.opacity = 60;
        scene.banner = level == 2;
        scene.toasts = toasts;
        scene.bindings = &bindings;
        DrawHUDScene(canvas, scene);
        Shot(dir, tag + "_hud" + std::to_string(level), backend, win);
    }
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
    config.settings = &settings;
    config.game = &game;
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
    const auto original = draw();
    CHECK(original > 0);
    CHECK(ov.localization.LoadCatalog("version = 1\n[strings]\n'title.settings' = 'X'\n"));
    const auto translated = draw();
    CHECK(translated > 0 && translated < original);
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
    game.read_title_settings_art = [](std::span<std::uint32_t> rgba)
    {
        if (rgba.size() < static_cast<std::size_t>(runtime::kTitleSettingsArtW) *
                              static_cast<std::size_t>(runtime::kTitleSettingsArtH))
        {
            return false;
        }
        std::ranges::fill(rgba, 0xFF88CCFFU);
        return true;
    };
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.game = &game;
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
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U &&
          last_row == runtime::TitleSettingsRow::Idle);
    CHECK(controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U && ov.title_settings.selected &&
          last_row == runtime::TitleSettingsRow::Lit && actions.size() == 1U &&
          actions.back() == runtime::TitleMenuAction::Move);
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);
    CHECK(controller.FilterTitleSettingsPad(psx::detail::kDown) == 0U &&
          !ov.title_settings.selected && actions.size() == 2U &&
          actions.back() == runtime::TitleMenuAction::SelectFirst);
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);

    menu.first_choice_selected = false;
    menu.last_choice_selected = true;
    CHECK(controller.FilterTitleSettingsPad(psx::detail::kDown) == 0U &&
          ov.title_settings.selected && actions.size() == 3U &&
          actions.back() == runtime::TitleMenuAction::Move);
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U);
    CHECK(controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U &&
          !ov.title_settings.selected && actions.size() == 4U &&
          actions.back() == runtime::TitleMenuAction::SelectLast);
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
    config.settings = &settings;
    config.game = &game;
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
    CHECK(controller.FilterTitleSettingsPad(0U) == 0U &&
          s_last_row == runtime::TitleSettingsRow::IdleLocalized);
    ov.active_backend = nullptr;
    controller.Close();
}

void TakeTouchHUDScreenshots(const std::string& dir, const OverlayState& ov, ui::Backend* backend)
{
    const ui::Vec2 phone{1280.0F, 720.0F};
    const ui::UIFrame phone_frame = ui::MakeFrame(phone, 1.0F, {});
    const ui::UITheme ui_theme = ui::detail::ActiveTheme(ov);
    for (const bool analog : {false, true})
    {
        platform::TouchPadController pad;
        pad.Configure(platform::TouchLayoutInput{
            .size = phone,
            .safe = {.left = 36.0F, .top = 0.0F, .right = 36.0F, .bottom = 16.0F},
            .units_per_point = 1.0F,
            .shortcuts = true,
            .scale = 1.0F,
            .layout_preset = 1,
        });
        pad.SetOpacity(0.72F);
        pad.SetStickMode(analog ? platform::TouchStickMode::Analog
                                : platform::TouchStickMode::DPad);
        const core::Rect dpad = pad.Layout().Rect(platform::TouchControl::DPad);
        const core::Rect cross = pad.Layout().Rect(platform::TouchControl::Cross);
        const core::Vec2 dpad_pt =
            analog ? core::Vec2{dpad.x1 - (dpad.W() * 0.16F), dpad.y0 + (dpad.H() * 0.24F)}
                   : core::Vec2{dpad.Centre().x, dpad.y0 + (dpad.H() * 0.16F)};
        (void)pad.FingerDown(1U, dpad_pt);
        (void)pad.FingerDown(2U, cross.Centre());
        pad.Latch();
        backend->BeginFrame(phone);
        const ui::Canvas canvas(backend, phone_frame);
        canvas.Fill(phone_frame.Window(), ui::Color(ui::Color4(0.11F, 0.15F, 0.21F, 1.0F)));
        HUDScene scene{};
        scene.fast_forward = analog;
        scene.ui_theme = &ui_theme;
        scene.touch_pad = &pad;
        DrawHUDScene(canvas, scene);
        Shot(dir, analog ? "touch_hud_analog" : "touch_hud", backend, phone);
    }
}

void TakeScreenshots(const std::string& dir)
{
    constexpr std::array<Size, 3> kSizes = {
        {{1280.0F, 720.0F, 1.0F}, {3840.0F, 2160.0F, 1.0F}, {640.0F, 360.0F, 1.0F}}};
    Gui gui;
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 59.9F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;
    metrics.internal_res = 2;
    for (const Size& sz : kSizes)
    {
        TakeSizeScreenshots(dir, sz, ov, gui.backend.get(), metrics, bindings);
    }
    TakeTouchHUDScreenshots(dir, ov, gui.backend.get());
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

class CFakeSkinProvider final : public runtime::IUISkinProvider
{
public:
    mutable int bake_calls = 0;

    [[nodiscard]] std::optional<std::uint64_t> SourceHash(psx::IDiscSource& /*disc*/) const override
    {
        return 0x123456789ABCDEF0ULL;
    }

    [[nodiscard]] bool Bake(psx::IDiscSource& /*disc*/, runtime::BakedUISkin& out) const override
    {
        ++bake_calls;
        out = MakeTestBakedSkin();
        return true;
    }
};

void CheckSkinEvictionCycle(OverlayState& ov, ui::Backend* backend, CDummyDisc& disc,
                            CFakeSkinProvider& provider, const std::filesystem::path& cache_dir)
{
    CHECK(ov.skin_atlas.TotalBytes() == 0U && !ov.skin_atlas.Loaded() && provider.bake_calls == 0);
    CHECK(ov.skin_atlas.EnsureLoaded(backend, &disc, &provider, cache_dir));
    CHECK(ov.skin_atlas.Loaded() && ov.skin_atlas.AtlasBytes() > 0U &&
          ov.skin_atlas.SfxBytes() > 0U);
    CHECK(ov.skin_atlas.TotalBytes() == ov.skin_atlas.AtlasBytes() + ov.skin_atlas.SfxBytes());
    CHECK(provider.bake_calls == 1);

    ov.mode = OverlayMode::Hidden;
    ui::detail::TickSkinIdleEviction(ov, 31.0F);
    CHECK(ov.skin_atlas.TotalBytes() == 0U && !ov.skin_atlas.Loaded());

    CHECK(ov.skin_atlas.EnsureLoaded(backend, &disc, &provider, cache_dir));
    CHECK(ov.skin_atlas.Loaded() && ov.skin_atlas.SfxBytes() > 0U && provider.bake_calls == 1);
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
    CFakeSkinProvider provider;
    runtime::Game game{};
    game.ui_skin = &provider;
    CFakeInput input;
    input.Install({});
    const std::filesystem::path tmp_dir =
        std::filesystem::temp_directory_path() / "bof3-ui2d-skin-cache-test";
    std::filesystem::remove_all(tmp_dir);

    OverlayController controller;
    OverlayConfig cfg;
    cfg.game = &game;
    cfg.disc = &disc;
    cfg.settings = &settings;
    cfg.input = &input;
    cfg.data_dir = tmp_dir;
    cfg.offscreen = true;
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

void FocusRowByPad(const ui::Canvas& canvas, OverlayState& ov, int tab_idx, std::string_view label);

void CheckMenuPadChanges(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    constexpr ui::NavMask kTabNext = ui::Bit(ui::NavKey::TabNext);
    constexpr int kSaveGridRow1Col1 = 6;
    constexpr int kSaveActionSave = 1;
    // Play tab: Open Save States sub-view, navigate 2x5 grid, cycle action, Back.
    if constexpr (runtime::kSaveStatesEnabled)
    {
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
    const float vol_before = settings.volume;
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kL);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.volume < vol_before);
    StepMenuPad(canvas, ov, kD);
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
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(ov.active_slot == 2);
    }
    CHECK(ov.radial.hovered == 0);
    ov.nav_fired = ui::Bit(ui::NavKey::Right);
    ui::detail::DrawRadialMode(ov);
    ui::detail::DrawRadialMode(ov);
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
    ov.cfg.vanilla = true;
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
        if (model.sub_rows[i].label.starts_with(prefix))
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
    constexpr int kLastMod = static_cast<int>(kModCount) - 1;
    std::array<bool, kModCount> enabled{};
    bool allow_toggle = true;
    OverlayState ov;
    ov.cfg.mod_count = [&enabled] { return enabled.size(); };
    ov.cfg.mod_name = [](std::size_t i) { return "Test Mod " + std::to_string(i + 1U); };
    ov.cfg.mod_enabled = [&enabled](std::size_t i) { return enabled.at(i); };
    ov.cfg.toggle_mod = [&enabled, &allow_toggle](std::size_t i)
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
    CHECK(OnPage(ov.menu, "system.mods") && ov.menu.FocusIndex() == 0);

    StepMenuPad(canvas, ov, kOk);
    CHECK(enabled.front());
    FocusSubRowByPad(canvas, ov, "Test Mod 24");
    CHECK(ov.menu.FocusIndex() == kLastMod && ov.menu.CurrentFrame().scroll > 0.0F);
    StepMenuPad(canvas, ov, kOk);
    CHECK(enabled.back() && enabled.front());
    StepMenuPad(canvas, ov, kOk);
    CHECK(!enabled.back() && enabled.front());
    allow_toggle = false;
    StepMenuPad(canvas, ov, kOk);
    CHECK(!enabled.back());
    CHECK(!ov.toasts.empty() && ov.toasts.back().text == "Could not enable Test Mod 24");
    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.HasSubPage() && TabFocus(ov.menu, kTabSystem) == parent_focus);
    CHECK(TabScroll(ov.menu, kTabSystem) == parent_scroll);
    StepMenuPad(canvas, ov, kOk);
    CHECK(OnPage(ov.menu, "system.mods") && ov.menu.FocusIndex() == 0 &&
          ov.menu.CurrentFrame().scroll == 0.0F);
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

void TestModSettingsPage()
{
    modding::Manifest info;
    InnSettings(info);
    int value = 0;
    bool rest = false;
    OverlayState ov;
    ov.cfg.mod_count = [] { return std::size_t{1}; };
    ov.cfg.mod_name = [](std::size_t) { return std::string("Inn"); };
    ov.cfg.mod_info = [&](std::size_t) { return &info; };
    ov.cfg.mod_enabled = [](std::size_t) { return true; };
    ov.cfg.toggle_mod = [](std::size_t) { return false; };
    ov.cfg.mod_setting = [&](std::size_t, std::size_t) { return value; };
    ov.cfg.set_mod_setting = [&](std::size_t, std::size_t, int v)
    {
        value = v;
        return true;
    };
    ov.cfg.mod_action = [&](std::size_t, std::size_t s) { rest = s == 2; };
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "gameplay");
    ui::detail::NavigateMenuPage(ov, "system.mods");
    StepMenuPad(canvas, ov, kOk);
    FocusSubRowByPad(canvas, ov, "Rules");
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kR);
    CHECK(value == 0);
    StepMenuPad(canvas, ov, kOk);
    CHECK(value == 1);
    FocusSubRowByPad(canvas, ov, "Rest");
    StepMenuPad(canvas, ov, kOk);
    CHECK(rest);
    gui.End();
}

struct ModContributorFixture
{
    OverlayState ov;
    Settings settings;
    modding::Manifest alpha;
    modding::Manifest beta;
    std::array<bool, 2> enabled{true, true};
    std::array<std::array<int, 8>, 2> values{};
    std::size_t count = 2U;
    std::array<const modding::Manifest*, 2> infos{&alpha, &beta};
};

void AddModSetting(modding::Manifest& manifest, std::string_view text)
{
    CHECK(modding::AppendSetting(manifest, text));
}

void ConfigureModContributorToggle(ModContributorFixture& fx)
{
    fx.ov.cfg.mod_enabled = [&fx](std::size_t i) { return i < 2U && fx.enabled[i]; };
    fx.ov.cfg.toggle_mod = [&fx](std::size_t i)
    {
        if (i >= 2U)
        {
            return false;
        }
        fx.enabled[i] = !fx.enabled[i];
        return true;
    };
}

void ConfigureModContributorValues(ModContributorFixture& fx)
{
    fx.ov.cfg.mod_setting = [&fx](std::size_t i, std::size_t s)
    { return i < 2U && s < 8U ? fx.values[i][s] : 0; };
    fx.ov.cfg.set_mod_setting = [&fx](std::size_t i, std::size_t s, int value)
    {
        if (i >= 2U || s >= 8U)
        {
            return false;
        }
        fx.values[i][s] = value;
        return true;
    };
    fx.ov.cfg.reset_mod_settings = [](std::size_t) {};
    fx.ov.cfg.mod_action = [](std::size_t, std::size_t) {};
}

void ConfigureModContributor(ModContributorFixture& fx)
{
    fx.ov.cfg.settings = &fx.settings;
    fx.ov.cfg.mod_count = [&fx] { return fx.count; };
    fx.ov.cfg.mod_name = [](std::size_t i) { return i == 0U ? "Alpha Mod" : "Beta Mod"; };
    fx.ov.cfg.mod_help = [](std::size_t i) { return i == 0U ? "Alpha help" : "Beta help"; };
    fx.ov.cfg.mod_info = [&fx](std::size_t i) { return i < 2U ? fx.infos[i] : nullptr; };
    ConfigureModContributorToggle(fx);
    ConfigureModContributorValues(fx);
}

void FillAlphaBaseSettings(ModContributorFixture& fx)
{
    AddModSetting(fx.alpha, R"(key="local"
type="toggle"
label="Alpha Local"
default=false)");
    AddModSetting(fx.alpha, R"(key="audio_toggle"
type="toggle"
label="Alpha Audio Row"
default=false
placement="page:audio"
section="Mod Extras"
order=5
help="Alpha audio help")");
    AddModSetting(fx.alpha, R"(key="page_tools"
type="page"
label="Alpha Tools"
help="Alpha tools help"
placement="tab:audio"
section="Mod Extras"
order=10)");
}

void FillAlphaToolSettings(ModContributorFixture& fx)
{
    AddModSetting(fx.alpha, R"(key="child_row"
type="toggle"
label="Arcane Child"
default=false
parent="page_tools"
order=1)");
    AddModSetting(fx.alpha, R"(key="hidden_row"
type="toggle"
label="Hidden Row"
default=false
parent="page_tools"
visible_when={local=true}
order=2)");
    AddModSetting(fx.alpha, R"(key="disabled_row"
type="toggle"
label="Disabled Row"
default=false
placement="page:audio"
enabled_when={audio_toggle=true}
section="Mod Extras"
order=2)");
}

void FillAlphaAdvancedSettings(ModContributorFixture& fx)
{
    AddModSetting(fx.alpha, R"(key="privileged"
type="toggle"
label="Privileged Row"
default=false
placement="page:system.updates"
order=1)");
    AddModSetting(fx.alpha, R"(key="subpage"
type="page"
label="Alpha Subpage"
help="Alpha subpage help"
parent="page_tools"
order=20)");
}

void FillAlphaContributorManifest(ModContributorFixture& fx)
{
    FillAlphaBaseSettings(fx);
    FillAlphaToolSettings(fx);
    FillAlphaAdvancedSettings(fx);
}

void FillBetaContributorManifest(ModContributorFixture& fx)
{
    AddModSetting(fx.beta, R"(key="local"
type="toggle"
label="Beta Local"
default=false)");
    AddModSetting(fx.beta, R"(key="audio_toggle"
type="toggle"
label="Beta Audio Row"
default=false
placement="menu_group:audio"
section="Mod Extras"
order=5
help="Beta audio help")");
    AddModSetting(fx.beta, R"(key="page_tools"
type="page"
label="Beta Tools"
help="Beta tools help"
placement="page:display"
order=2)");
    AddModSetting(fx.beta, R"(key="beta_child"
type="toggle"
label="Beta Child"
default=false
parent="page_tools"
order=1)");
}

void FillModContributorManifests(ModContributorFixture& fx)
{
    FillAlphaContributorManifest(fx);
    FillBetaContributorManifest(fx);
}

ui::MenuContext ModContributorContext(ModContributorFixture& fx)
{
    ui::MenuContext ctx;
    ctx.settings = &fx.settings;
    ctx.localization = &fx.ov.localization;
    ctx.choices = &fx.ov.dynamic_choices;
    ctx.overlay = &fx.ov;
    ctx.conditions.mods_manageable = true;
    return ctx;
}

std::optional<std::size_t> FindRowByID(const std::vector<ui::Row>& rows, std::string_view id)
{
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        if (rows[i].id == id)
        {
            return i;
        }
    }
    return std::nullopt;
}

const ui::Row* FindRow(const std::vector<ui::Row>& rows, std::string_view id)
{
    const auto index = FindRowByID(rows, id);
    return index ? &rows[*index] : nullptr;
}

void CheckPlacedAudioAndCollision(const ui::PageRegistry& registry, ui::MenuContext& ctx)
{
    const ui::BuiltPage audio = registry.BuildPage("audio", ctx);
    const auto index_of = [&](std::string_view id)
    {
        const auto index = FindRowByID(audio.rows, id);
        CHECK(index.has_value());
        return index.value_or(audio.rows.size());
    };
    const std::size_t disabled = index_of("mod.setting.0.5.disabled");
    const std::size_t alpha_row = index_of("mod.setting.0.1");
    const std::size_t alpha_page = index_of("link:mod.0.page.page_tools");
    const std::size_t beta_row = index_of("mod.setting.1.1");
    const std::size_t header_alpha = index_of("mod.section.0.0.group");
    const std::size_t header_beta = index_of("mod.section.1.0.group");
    CHECK(header_alpha < disabled && disabled < alpha_row && alpha_row < alpha_page &&
          alpha_page < header_beta && header_beta < beta_row);
    CHECK(!FindRowByID(audio.rows, "mod.setting.0.4"));
    CHECK(FindRow(audio.rows, "mod.setting.0.5.disabled")->label == "Disabled Row (disabled)");
    CHECK(FindRow(audio.rows, "mod.setting.0.1")->help == "Alpha audio help");
    CHECK(FindRow(audio.rows, "link:mod.0.page.page_tools")->help == "Alpha tools help");
    const ui::PageSpec* alpha_tools = registry.FindPage("mod.0.page.page_tools");
    const ui::PageSpec* beta_tools = registry.FindPage("mod.1.page.page_tools");
    const ui::PageSpec* alpha_sub = registry.FindPage("mod.0.page.subpage");
    CHECK(alpha_tools && alpha_tools->parent_id == "audio" && alpha_tools->tab_id == "audio");
    CHECK(beta_tools && beta_tools->parent_id == "display" && beta_tools->tab_id == "display");
    CHECK(alpha_sub && alpha_sub->parent_id == "mod.0.page.page_tools" &&
          alpha_sub->tab_id == "audio");
    const ui::BuiltPage tools = registry.BuildPage("mod.0.page.page_tools", ctx);
    CHECK(FindRow(tools.rows, "mod.setting.0.3") != nullptr);
    CHECK(FindRow(tools.rows, "mod.setting.0.4") == nullptr);
    CHECK(FindRow(tools.rows, "link:mod.0.page.subpage") != nullptr);
    const ui::BuiltPage updates = registry.BuildPage("system.updates", ctx);
    CHECK(FindRow(updates.rows, "mod.setting.0.6") == nullptr);
    const ui::Row* version_row = FindRow(updates.rows, "updates.version");
    CHECK(version_row != nullptr);
    if (version_row != nullptr)
    {
        CHECK(version_row->label.find(runtime::GetBuildInfo().version) != std::string::npos);
    }
    const ui::BuiltPage root = registry.BuildPage("mod.0", ctx);
    CHECK(FindRow(root.rows, "mod.toggle.0") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.0") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.6") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.1") == nullptr);
}

void CheckModVisibilityDisableAndRemoval(ModContributorFixture& fx)
{
    ui::MenuContext ctx = ModContributorContext(fx);
    fx.values[0][0] = 1;
    fx.values[0][1] = 1;
    ui::PageRegistry visible = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    const ui::BuiltPage tools = visible.BuildPage("mod.0.page.page_tools", ctx);
    CHECK(FindRow(tools.rows, "mod.setting.0.4") != nullptr);
    const ui::BuiltPage audio = visible.BuildPage("audio", ctx);
    CHECK(FindRow(audio.rows, "mod.setting.0.5.disabled") == nullptr);
    CHECK(FindRow(audio.rows, "mod.setting.0.5") != nullptr);
    fx.values[0][0] = 0;
    fx.values[0][1] = 0;

    fx.enabled[0] = false;
    ui::PageRegistry disabled = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    const ui::BuiltPage muted_audio = disabled.BuildPage("audio", ctx);
    CHECK(FindRow(muted_audio.rows, "mod.setting.0.1") == nullptr);
    CHECK(FindRow(muted_audio.rows, "link:mod.0.page.page_tools") == nullptr);
    const ui::BuiltPage root = disabled.BuildPage("mod.0", ctx);
    CHECK(FindRow(root.rows, "mod.toggle.0") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.0") == nullptr);
    CHECK(!disabled.IsPageVisible(*disabled.FindPage("mod.0.page.page_tools"), ctx));
    CHECK(disabled.FindPage("mod.1.page.page_tools") != nullptr);
    fx.enabled[0] = true;

    fx.count = 1U;
    ui::PageRegistry removed = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    CHECK(removed.FindPage("mod.1") == nullptr);
    CHECK(removed.FindPage("mod.1.page.page_tools") == nullptr);
    const ui::BuiltPage mods = removed.BuildPage("system.mods", ctx);
    CHECK(FindRow(mods.rows, "link:mod.0") != nullptr);
    CHECK(FindRow(mods.rows, "link:mod.1") == nullptr);
    const ui::BuiltPage display = removed.BuildPage("display", ctx);
    CHECK(FindRow(display.rows, "link:mod.1.page.page_tools") == nullptr);
}

void TestModPlacementContributions()
{
    ModContributorFixture fx;
    ConfigureModContributor(fx);
    FillModContributorManifests(fx);
    ui::MenuContext ctx = ModContributorContext(fx);
    ui::ModMenuContributor contributor(fx.ov);
    CHECK(contributor.ID() == "mods");
    ui::PageRegistry registry = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    CheckPlacedAudioAndCollision(registry, ctx);
    const std::vector<ui::SearchHit> hits = registry.Search("Alpha audio help", ctx);
    CHECK(std::ranges::any_of(hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "audio" && hit.title == "Alpha Mod"; }));
    CheckModVisibilityDisableAndRemoval(fx);
    fx.count = 2U;
    CheckPlacedAudioAndCollision(ui::detail::BuildOverlayPageRegistry(fx.ov, ctx), ctx);
}

#endif

void TestInternalsModDisclosure()
{
    bool enabled = false;
    bool accepted = false;
    modding::Manifest info;
    info.internals = {"party.gold"};
    OverlayState ov;
    ov.cfg.mod_count = [] { return std::size_t{1}; };
    ov.cfg.mod_name = [](std::size_t) { return std::string("Internals Mod"); };
    ov.cfg.mod_enabled = [&](std::size_t) { return enabled; };
    ov.cfg.toggle_mod = [&](std::size_t) { return accepted && (enabled = !enabled, true); };
    ov.cfg.mod_info = [&](std::size_t) { return &info; };
    ov.cfg.mod_needs_consent = [&](std::size_t) { return !accepted; };
    ov.cfg.consent_mod = [&](std::size_t) { return accepted = true; };

    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "system");
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog && !accepted && !enabled);
    CHECK(ov.menu.dialog_text.find("internal data") != std::string::npos);
    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.dialog && !accepted && !enabled);
    StepMenuPad(canvas, ov, kOk);
    ov.menu.dialog_btn = 1;
    StepMenuPad(canvas, ov, kOk);
    CHECK(accepted && enabled);
    gui.End();
}

void TestModsMenuAvailability()
{
    OverlayState ov;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabGameplay], "Mods") &&
          !HasRowLabel(model[kTabSystem], "Mods"));

    ov.cfg.mod_count = [] { return std::size_t{0}; };
    ov.cfg.mod_name = [](std::size_t /*index*/) { return std::string{}; };
    ov.cfg.mod_enabled = [](std::size_t /*index*/) { return false; };
    ov.cfg.toggle_mod = [](std::size_t /*index*/) { return false; };
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "system");
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Mods" && model.sub_rows.size() == 1U);
    if (!model.sub_rows.empty())
    {
        const ui::Row& empty = model.sub_rows.front();
        CHECK(empty.label == "No mods installed" && !empty.Focusable());
        CHECK(empty.help.find(".pk4") != std::string::npos);
    }

    ov.cfg.vanilla = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabGameplay], "Mods"));
    CHECK(!ov.menu.HasSubPage() && model.sub_rows.empty());
    gui.End();
}

void TestEmptyPaneNavigation()
{
    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    Gui gui;
    gui.Begin(kSize);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}), &probe);
    const auto bindings = DefaultKeybindings();
    MenuFixture fx;
    fx.model.sub_rows.push_back(ui::Header("No mods installed"));
    ui::MenuState st;
    SetTabFocus(st, kTabPlay, 2);

    constexpr std::array kCases = {
        std::pair<std::string_view, ui::Device>{"system.mods", ui::Device::Keyboard},
        std::pair<std::string_view, ui::Device>{"display.filters", ui::Device::PlayStation},
    };
    fx.model.in_subpage = true;
    for (const auto& [pane, device] : kCases)
    {
        ShowTestPage(st, pane);
        const auto layout = ui::ComputeLayout(canvas, fx.model, st);
        CHECK(!layout.back.Empty() && layout.focused_rect.Empty());
        probe.items.clear();
        ui::Draw(canvas, fx.model, st, device, bindings, 1.0F, "Menu");
        CHECK(std::ranges::count(probe.items, "hint-label", &ui::ProbeItem::name) == 1);

        CHECK(ui::Update(canvas, fx.model, st, kD, {}) == ui::Result::None);
        CHECK(ui::Update(canvas, fx.model, st, kOk, {}) == ui::Result::None);
        CHECK(OnPage(st, pane) && st.FocusIndex() == 0);
        CHECK(ui::Update(canvas, fx.model, st, kL, {}) == ui::Result::None);
        CHECK(!st.HasSubPage() && TabFocus(st, kTabPlay) == 2);

        ShowTestPage(st, pane);
        CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::None);
        CHECK(!st.HasSubPage() && TabFocus(st, kTabPlay) == 2);

        ShowTestPage(st, pane);
        const ui::Mouse back{.pos = {layout.back.x0 + 1.0F, layout.back.y0 + 1.0F},
                             .clicked = true};
        CHECK(ui::Update(canvas, fx.model, st, 0U, back) == ui::Result::None);
        CHECK(!st.HasSubPage() && TabFocus(st, kTabPlay) == 2);
        fx.model.sub_rows.clear();
    }
    gui.End();
}

void ConfigureTestMod(OverlayConfig& cfg, Settings& settings, bool& enabled, int& applied)
{
    cfg.mod_count = [] { return std::size_t{1}; };
    cfg.mod_name = [](std::size_t) { return std::string("Test Profile"); };
    cfg.mod_help = [](std::size_t) { return std::string("Changes video settings."); };
    cfg.mod_enabled = [&](std::size_t) { return enabled; };
    cfg.toggle_mod = [&](std::size_t)
    {
        enabled = !enabled;
        settings.motion_interpolation = enabled ? 1 : 0;
        return true;
    };
    cfg.on_settings_changed = [&] { ++applied; };
}

void TestModsRuntimeSettings()
{
    const auto temp = test_util::MakeTempDir("bof3-mod-runtime");
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.settings_file = temp / "bof3.toml";
    cfg.offscreen = true;
    bool enabled = false;
    int applied = 0;
    ConfigureTestMod(cfg, settings, enabled, applied);
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;
    ui::detail::OpenMenuOnTab(ov, "system");

    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}));
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin(kSize);
        ov.nav_fired = nav;
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };

    const int startup_applies = applied;
    step(kOk);
    CHECK(OnPage(ov.menu, "system.mods") && applied == startup_applies);
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!model.sub_rows.empty() && model.sub_rows.front().help == "Changes video settings.");
    step(kOk);
    CHECK(enabled && applied == startup_applies + 1);
    CHECK(platform::MotionInterpolationEnabled());
    step(kOk);
    CHECK(!enabled && applied == startup_applies + 2 && !ov.settings_save_dirty);
    CHECK(!platform::MotionInterpolationEnabled());
    ov.active_backend = nullptr;
    controller.Close();
    CHECK(!std::filesystem::exists(cfg.settings_file));
    std::filesystem::remove_all(temp);
}

void CheckPresets(const ui::Row& preset)
{
    CHECK(preset.get() == 0);
    for (int i = 1; i <= preset.max; ++i)
    {
        preset.set(i);
        CHECK(preset.get() == i);
    }
}

void TestAtmosphereDisplay()
{
    OverlayState ov;
    Settings settings;
    ov.cfg.settings = &settings;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto& rows = model[kTabDisplay].rows;
    CHECK(std::ranges::find(rows, "Atmosphere", &ui::Row::label) != rows.end());
    ui::detail::NavigateMenuPage(ov, "display.atmosphere");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Atmosphere");
    const auto slider = std::ranges::find(model.sub_rows, "Light Intensity", &ui::Row::label);
    CHECK(slider != model.sub_rows.end());
    if (slider == model.sub_rows.end() || model.sub_rows.size() < 2U)
    {
        return;
    }
    const auto& preset = model.sub_rows.front();
    CheckPresets(preset);
    preset.set(2);
    CHECK(settings.radiance_cascades == 1 && settings.soft_shadows == 1);
    CHECK(!settings.light_shafts && !settings.rim_lighting && settings.ambient_occlusion);
    CHECK(!settings.ambient_particles && settings.environment_light && !settings.water_effects &&
          !settings.footstep_particles && settings.color_grade == 0);
    preset.set(3);
    CHECK(settings.radiance_cascades == 2 && settings.soft_shadows == 2);
    CHECK(!settings.light_shafts && !settings.rim_lighting && settings.ambient_occlusion);
    CHECK(!settings.ambient_particles && settings.environment_light && !settings.water_effects &&
          !settings.footstep_particles && settings.color_grade == 0);
    slider->set(145);
    CHECK(preset.get() > preset.max);
    preset.set(0);
    CHECK(settings.radiance_cascades == 0 && settings.soft_shadows == 0);
    CHECK(!settings.light_shafts && !settings.rim_lighting && !settings.ambient_occlusion);
    CHECK(!settings.ambient_particles && !settings.environment_light && !settings.water_effects &&
          !settings.footstep_particles);
    CHECK(settings.light_intensity == 145);
    const auto group = std::ranges::find(model.sub_rows, "Time & Weather", &ui::Row::label);
    CHECK(group != model.sub_rows.end());
    if (group != model.sub_rows.end())
    {
        group->run();
        ui::detail::BuildMenuModel(ov, model);
        CHECK(std::ranges::find(model.sub_rows, "Day / Night Cycle", &ui::Row::label) !=
              model.sub_rows.end());
    }
    ov.cfg.vanilla = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_rows.empty());
}

void TestLocalizedSubmenus()
{
    OverlayState ov;
    Settings settings;
    ov.cfg.settings = &settings;
    ov.cfg.mod_count = [] { return 1UZ; };
    ov.cfg.mod_name = [](std::size_t) { return std::string("Screen Filters"); };
    ov.cfg.mod_enabled = [](std::size_t) { return false; };
    ov.cfg.toggle_mod = [](std::size_t) { return true; };
    CHECK(ov.localization.LoadCatalog(R"(version = 1
[strings]
"submenu.display_filters.label" = "Filtros de imagem"
"submenu.display_filters.help" = "Ajuda dos filtros"
"submenu.mods.label" = "Modificações"
"action.reset_display.label" = "Repor imagem"
"action.reset_display.confirm" = "Repor?"
)"));
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.localization == &ov.localization);
    const auto& rows = model[kTabDisplay].rows;
    const auto filters = std::ranges::find(rows, "Filtros de imagem", &ui::Row::label);
    CHECK(filters != rows.end() && filters->help == "Ajuda dos filtros");
    const auto reset = std::ranges::find(rows, "Repor imagem", &ui::Row::label);
    CHECK(reset != rows.end() && reset->confirm == "Repor?");
    ui::detail::NavigateMenuPage(ov, "display.filters");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Filtros de imagem");
    ui::detail::NavigateMenuPage(ov, "system.mods");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Modificações");
    CHECK(model.sub_rows.front().label == "Screen Filters");
}

void StepEditMenuShell(OverlayState& ov, ui::NavMask dir)
{
    for (const ui::NavMask k : {kOk, dir, kOk})
    {
        ov.nav_fired = k;
        ui::detail::DrawMainMenuShell(ov);
    }
}

void TestLanguageRow()
{
    Gui gui;
    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    gui.Begin(kSize);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}));
    OverlayState ov;
    Settings settings;
    ov.active_backend = gui.backend.get();
    ov.cfg.settings = &settings;
    ov.cfg.languages = {"Auto", "English", "Português (Brasil)"};
    int language = 1;
    ov.cfg.language_index = [&] { return language; };
    ov.cfg.select_language = [&](int index)
    {
        ov.localization = {};
        language = index;
        return index != 2 || ov.localization.LoadCatalog(
                                 "version = 1\n[strings]\n"
                                 "\"tab.game.label\" = \"Jogo\"\n"
                                 "\"action.language.label\" = \"Idioma\"\n"
                                 "\"action.language.help\" = \"Mude o idioma dos menus.\"\n");
    };
    ui::detail::OpenMenuOnTab(ov, "gameplay");
    ov.menu_alpha = 1.0F;
    FocusRowByPad(canvas, ov, kTabGameplay, "Language");
    const int focus = TabFocus(ov.menu, kTabGameplay);
    StepEditMenuShell(ov, kR);
    CHECK(language == 2 && TabFocus(ov.menu, kTabGameplay) == focus && !ov.settings_save_dirty);
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto row =
        std::ranges::find(model[kTabGameplay].rows, "Language / Idioma", &ui::Row::label);
    CHECK(model[kTabGameplay].name == "Jogo" && row != model[kTabGameplay].rows.end() &&
          row->help == "Mude o idioma dos menus." &&
          row->ValueText(row->get()) == "Português (Brasil)");
    StepEditMenuShell(ov, kL);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(language == 1 && model[kTabGameplay].name == "Gameplay" &&
          HasRowLabel(model[kTabGameplay], "Language"));
    ov.cfg.vanilla = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!HasRowLabel(model[kTabGameplay], "Language"));
    gui.End();
}

void CheckGameplaySchemaSubpage(OverlayState& ov, ui::Model& model, std::string_view page,
                                std::string_view title, std::string_view label)
{
    ui::detail::NavigateMenuPage(ov, page);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == title);
    CHECK(std::ranges::find(model.sub_rows, label, &ui::Row::label) != model.sub_rows.end());
}

void CheckGameFixesSubpage(OverlayState& ov, Settings& settings, ui::Model& model)
{
    ui::detail::NavigateMenuPage(ov, "gameplay.fixes");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Game Fixes");
    const auto fix =
        std::ranges::find(model.sub_rows, "fixes.fix_desert_notes", &ui::Row::setting_id);
    CHECK(fix != model.sub_rows.end());
    CHECK(std::ranges::find(model.sub_rows, "cheats.rng_mode", &ui::Row::setting_id) ==
          model.sub_rows.end());
    if (fix != model.sub_rows.end())
    {
        CHECK(!settings.fix_desert_notes);
        fix->set(1);
        CHECK(settings.fix_desert_notes);
    }
}

void CheckCheatsGrouping(OverlayState& ov, ui::Model& model)
{
    ui::detail::NavigateMenuPage(ov, "gameplay.cheats");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Cheats & Assists");
    const auto battle_sub = std::ranges::find(model.sub_rows, "Combat & Survival", &ui::Row::label);
    CHECK(battle_sub != model.sub_rows.end() && battle_sub->kind == ui::Row::Kind::Link);
    if (battle_sub != model.sub_rows.end())
    {
        battle_sub->run();
    }
    ui::detail::BuildMenuModel(ov, model);
    CHECK(OnPage(ov.menu, "cheats.battle"));
    CHECK(model.sub_title == "Combat & Survival");
    CHECK(model.sub_breadcrumb == "Gameplay > Cheats & Assists");
    CHECK(std::ranges::find(model.sub_rows, "Rewards & EXP", &ui::Row::label) ==
          model.sub_rows.end());
    CHECK(std::ranges::find(model.sub_rows, "cheats.rng_mode", &ui::Row::setting_id) !=
          model.sub_rows.end());
    CHECK(std::ranges::find(model.sub_rows, "qol.fast_run", &ui::Row::setting_id) ==
          model.sub_rows.end());
}

void TestGameFixes()
{
    OverlayState ov;
    Settings settings;
    ov.cfg.settings = &settings;
    ui::Model model;
    InitManualTabs(model);
    CheckGameFixesSubpage(ov, settings, model);
    CheckGameplaySchemaSubpage(ov, model, "gameplay.qol", "Quality of Life", "Fast Run");
    CheckGameplaySchemaSubpage(ov, model, "gameplay.speed", "Speed & Loading", "Fast CD Loading");
    CheckCheatsGrouping(ov, model);
    ui::detail::NavigateMenuPage(ov, "gameplay.fixes");
    ov.cfg.vanilla = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_rows.empty());
}

void TestVibrationControl()
{
    OverlayState ov;
    Settings settings;
    ov.cfg.settings = &settings;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto& rows = model[kTabControls].rows;
    const auto vibration =
        std::ranges::find(rows, "gameplay.vibration_strength", &ui::Row::setting_id);
    CHECK(vibration != rows.end());
    if (vibration != rows.end())
    {
        CHECK(vibration->slider && vibration->min == 0 && vibration->max == 100);
        vibration->set(75);
        CHECK(settings.vibration_strength == 75 && vibration->get() == 75);
    }
    ov.cfg.vanilla = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(std::ranges::find(model[kTabControls].rows, "gameplay.vibration_strength",
                            &ui::Row::setting_id) == model[kTabControls].rows.end());
}

std::vector<DynamicChoice> MockAudioDevices()
{
    return {
        {"", "Default"},
        {"Headphones", "Headphones"},
        {"Speakers", "Speakers"},
    };
}

std::vector<DynamicChoice> MockDefaultAudioDeviceOnly()
{
    return {{"", "Default"}};
}

void CheckFilterChoices()
{
    const auto* looks = FindSetting("video.look_preset");
    CHECK(looks != nullptr);
    if (looks != nullptr)
    {
        Settings profile;
        const auto row = ui::MakeSettingRow(*looks, profile);
        CHECK(row.options.back() == "Custom");
        CHECK(row.max + 2 == static_cast<int>(looks->choices.size()));
        for (int i = row.min; i <= row.max; ++i)
        {
            row.set(i);
            CHECK(row.get() == i);
        }
        profile.internal_res = 7U;
        CHECK(row.ValueText(row.get()) == "Custom");
    }
    // Every option is reachable and maps to the original config IDs.
    const auto* post = FindSetting("video.post_aa");
    CHECK(post != nullptr);
    if (post != nullptr)
    {
        Settings profile;
        const auto simple = ui::MakeSettingRow(*post, profile);
        CHECK(simple.options.size() == 4U && simple.options[1] == "FXAA" &&
              simple.options[2] == "SMAA" && simple.options.back() == "CMAA2");
        simple.set(1);
        CHECK(profile.post_aa_mode == 1);
        profile.post_aa_mode = 1;
        const auto legacy = ui::MakeSettingRow(*post, profile);
        CHECK(legacy.ValueText(legacy.get()) == "FXAA");
        profile.post_aa_mode = 2;
        const auto smaa = ui::MakeSettingRow(*post, profile);
        CHECK(smaa.ValueText(smaa.get()) == "SMAA");
        profile.post_aa_mode = 3;
        const auto cmaa2 = ui::MakeSettingRow(*post, profile);
        CHECK(cmaa2.ValueText(cmaa2.get()) == "CMAA2");
    }
}

void CheckSoundTabPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    ui::Model model;
    InitManualTabs(model);
    // Sound tab (tab 3) is flat: Output Device, Latency Target, and Low-Pass Filter live directly
    // on it.
    ov.dynamic_choices.Register("audio.device", &MockDefaultAudioDeviceOnly);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!HasRowLabel(model[kTabSound], "Output Device"));
    CHECK(HasRowLabel(model[kTabSound], "Low-Pass Filter"));
    CHECK(HasRowLabel(model[kTabSound], "Sound Character"));
    CHECK(!HasRowLabel(model[kTabSound], "Pause When Unfocused"));
    CHECK(HasRowLabel(model[kTabGameplay], "Pause When Unfocused"));
    ov.dynamic_choices.Register("audio.device", &MockAudioDevices);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(HasRowLabel(model[kTabSound], "Output Device"));
    FocusRowByPad(canvas, ov, kTabSound, "Output Device");
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.audio_device == "Headphones");
    settings.audio_device = "Old USB DAC";
    ui::detail::BuildMenuModel(ov, model);
    const auto dev = std::ranges::find_if(model[kTabSound].rows, [](const ui::Row& r)
                                          { return r.label == "Output Device"; });
    CHECK(dev != model[kTabSound].rows.end() && dev->options.size() == 4U);
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kL);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.audio_device == "Speakers");
}

void CheckChoiceRowFullScroll(const ui::Canvas& canvas, OverlayState& ov, std::string_view label,
                              std::size_t expected_count)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    FocusSubRowByPad(canvas, ov, label);
    ui::detail::BuildMenuModel(ov, model);
    const auto it = std::ranges::find_if(model.sub_rows,
                                         [label](const ui::Row& r) { return r.label == label; });
    CHECK(it != model.sub_rows.end());
    if (it == model.sub_rows.end())
    {
        return;
    }
    const auto count = it->options.size();
    CHECK(count == expected_count && count >= 3U);
    CHECK(it->min == 0 && it->max == static_cast<int>(count) - 1);
    const int initial = it->get();
    StepMenuPad(canvas, ov, kOk);
    for (std::size_t i = 0U; i < count; ++i)
    {
        StepMenuPad(canvas, ov, kL);
    }
    CHECK(it->get() == it->min);
    for (int expected = it->min + 1; expected <= it->max; ++expected)
    {
        StepMenuPad(canvas, ov, kR);
        CHECK(it->get() == expected);
    }
    StepMenuPad(canvas, ov, kR);
    CHECK(it->get() == it->max);
    for (int expected = it->max - 1; expected >= it->min; --expected)
    {
        StepMenuPad(canvas, ov, kL);
        CHECK(it->get() == expected);
    }
    StepMenuPad(canvas, ov, kOk);
    it->set(initial);
}

void CheckRenderingChoicesScroll(const ui::Canvas& canvas, OverlayState& ov)
{
    CheckChoiceRowFullScroll(canvas, ov, "Texture Filter", 4U);
    CheckChoiceRowFullScroll(canvas, ov, "Texture Scaling", 5U);
    CheckChoiceRowFullScroll(canvas, ov, "Texture Policy", 4U);
    CheckChoiceRowFullScroll(canvas, ov, "Anti-Aliasing", 4U);
    CheckChoiceRowFullScroll(canvas, ov, "Motion Smoothing", 4U);
}

void CheckDisplayAndAudioDevicePad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(HasRowLabel(model[kTabDisplay], "Look Preset"));
    CHECK(HasRowLabel(model[kTabDisplay], "Aspect Ratio"));
    CHECK(HasRowLabel(model[kTabDisplay], "Widescreen"));
    CHECK(HasRowLabel(model[kTabDisplay], "Color"));
    CHECK(HasRowLabel(model[kTabDisplay], "VSync"));
    CHECK(HasRowLabel(model[kTabDisplay], "Screen Filters"));
    CHECK(HasRowLabel(model[kTabDisplay], "Rendering & Textures"));
    CHECK(HasRowLabel(model[kTabDisplay], "HUD & Accessibility"));
    FocusRowByPad(canvas, ov, kTabDisplay, "Screen Filters");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    const auto has_sub = [&model](std::string_view label)
    {
        return std::ranges::any_of(model.sub_rows,
                                   [label](const ui::Row& r) { return r.label == label; });
    };
    CHECK(HasRowLabel(model[kTabDisplay], "VSync"));
    CHECK(HasRowLabel(model[kTabDisplay], "Frame Limit"));
    CHECK(has_sub("Output Filter"));
    CHECK(has_sub("Post AA"));
    CHECK(has_sub("Display Effect"));
    CheckChoiceRowFullScroll(canvas, ov, "Output Filter", 8U);
    StepMenuPad(canvas, ov, kBack);
    settings.texture_scale = 2;
    FocusRowByPad(canvas, ov, kTabDisplay, "Rendering & Textures");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Texture Filter") && has_sub("Texture Policy") && has_sub("Precise Geometry"));
    ov.menu.expanders["display.rendering:advanced"] = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Motion Smoothing"));
    CheckRenderingChoicesScroll(canvas, ov);
    settings.texture_scale = 0;
    StepMenuPad(canvas, ov, kBack);
    FocusRowByPad(canvas, ov, kTabDisplay, "Atmosphere");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Scene Preset") && has_sub("Light Intensity"));
    StepMenuPad(canvas, ov, kBack);
    CheckSoundTabPad(canvas, ov, settings);
}

void CheckMemoryCardsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    const std::filesystem::path mc_dir =
        std::filesystem::temp_directory_path() / "bof3-ui-memcards-pad-test";
    std::filesystem::remove_all(mc_dir);
    std::filesystem::create_directories(mc_dir);
    ov.cfg.save_dir = mc_dir;
    FocusRowByPad(canvas, ov, kTabPlay, "Memory Cards");
    StepMenuPad(canvas, ov, kOk);
    CHECK(OnPage(ov.menu, "play.memory_cards"));

    FocusSubRowByPad(canvas, ov, "Create New Card");
    StepMenuPad(canvas, ov, kOk);
    CHECK(std::filesystem::exists(mc_dir / "card3.mcr"));

    FocusSubRowByPad(canvas, ov, "Slot 1 Card");
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.memcard_slot1 == "card2.mcr");

    FocusSubRowByPad(canvas, ov, "Copy Slot 1");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(!ov.menu.dialog);
    CHECK(std::filesystem::exists(mc_dir / "card2_copy1.mcr"));

    FocusSubRowByPad(canvas, ov, "Delete card2_copy1.mcr");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(!ov.menu.dialog);
    CHECK(!std::filesystem::exists(mc_dir / "card2_copy1.mcr"));

    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.HasSubPage());
    ov.menu.expanders.erase("play:advanced");
    ov.cfg.save_dir.clear();
    std::filesystem::remove_all(mc_dir);
}

void CheckRadialSlotsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    FocusRowByPad(canvas, ov, kTabControls, "Quick Wheel");
    StepMenuPad(canvas, ov, kOk);
    CHECK(OnPage(ov.menu, "controls.radial"));
    const std::string slot0_before = settings.radial_slots[0];
    StepMenuPad(canvas, ov, kOk);
    while (settings.radial_slots[0] != "no_encounters")
    {
        const std::string prev = settings.radial_slots[0];
        StepMenuPad(canvas, ov, kR);
        if (settings.radial_slots[0] == prev)
        {
            break;
        }
    }
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.radial_slots[0] == "no_encounters");
    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.HasSubPage());
    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden);

    RouterOutput r{};
    r.radial_held = true;
    ui::detail::UpdateRadial(ov, r);
    r.radial_held = false;
    ui::detail::UpdateRadial(ov, r);
    CHECK(ov.mode == OverlayMode::Radial);
    ov.radial.hovered = 0;
    ov.nav_fired = kOk;
    ui::detail::DrawRadialMode(ov);
    ui::detail::UpdateRadial(ov, r);
    CHECK(settings.cheats.no_random_encounters);

    ui::ExecuteConsoleCommand(ov.console, "no_encounters", ov);
    CHECK(!settings.cheats.no_random_encounters);

    const ui::detail::OverlayCommandInfo* fast_run_info =
        ui::detail::FindOverlayCommand("fast_run");
    CHECK(fast_run_info != nullptr && fast_run_info->radial_assignable &&
          fast_run_info->vanilla_disabled);
    ui::ExecuteConsoleCommand(ov.console, "fast_run", ov);
    CHECK(settings.cheats.fast_run);
    ui::ExecuteConsoleCommand(ov.console, "fast_run", ov);
    CHECK(!settings.cheats.fast_run);
    settings.radial_slots[0] = slot0_before;
}

void CheckCheatMultiplierCommands(OverlayState& ov, Settings& settings)
{
    for (const std::string_view name : {"cycle_leveling_speed", "cycle_zenny_multiplier",
                                        "cycle_drop_rate_multiplier", "cycle_item_multiplier"})
    {
        const ui::detail::OverlayCommandInfo* info = ui::detail::FindOverlayCommand(name);
        CHECK(info != nullptr && info->radial_assignable && info->vanilla_disabled);
    }
    ui::ExecuteConsoleCommand(ov.console, "cycle_leveling_speed", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_zenny_multiplier", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_drop_rate_multiplier", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_item_multiplier", ov);
    CHECK(settings.cheats.leveling_speed == 175 && settings.cheats.zenny_multiplier == 2 &&
          settings.cheats.drop_rate_multiplier == 2 && settings.cheats.item_multiplier == 2);
    settings.cheats.leveling_speed = 150;
    settings.cheats.zenny_multiplier = 1;
    settings.cheats.drop_rate_multiplier = 1;
    settings.cheats.item_multiplier = 1;
}

void CheckNewViewsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    CheckFilterChoices();
    CheckDisplayAndAudioDevicePad(canvas, ov, settings);
    CheckMemoryCardsPad(canvas, ov, settings);
    CheckRadialSlotsPad(canvas, ov, settings);
    CheckCheatMultiplierCommands(ov, settings);
}

void CheckPadSearch(const Gui& gui, OverlayState& ov, const auto& step)
{
    ov.last_input_gamepad = true;
    step(kOk);
    step(kOk);
    CHECK(!ov.menu.search_typing && ov.menu.FocusIndex() == 2);
    step(kU);
    step(kU);
    step(kOk);
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "zzz";
    gui.backend->ProcessEvent(text);
    step(kOk);
    CHECK(!ov.menu.search_typing && ov.menu.FocusIndex() == 0);
    CHECK(ov.menu.SearchQuery() == "Output filterzzz");
    step(kOk);
    step(kBack);
    CHECK(!ov.menu.search_typing && ov.menu.FocusIndex() == 0);
    CHECK(ov.menu.SearchQuery() == "Output filterzzz");
}

void CheckSearchInput(const Gui& gui, OverlayState& ov)
{
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin({1280.0F, 720.0F});
        ov.nav_fired = nav;
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };
    step(ui::Bit(ui::NavKey::Search));
    CHECK(OnPage(ov.menu, "ui.search"));
    CHECK(ov.menu.search_typing);

    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "Output filter";
    gui.backend->ProcessEvent(text);
    step(kD);
    CHECK(ov.menu.SearchQuery() == "Output filter");
    CHECK(ov.menu.search_typing && ov.menu.FocusIndex() == 0);

    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_RETURN;
    gui.backend->ProcessEvent(key);
    step(kOk);
    CHECK(!ov.menu.search_typing);
    CHECK(ov.menu.FocusIndex() == 2);
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(std::ranges::any_of(model.sub_rows,
                              [](const ui::Row& r) { return r.label == "Output Filter"; }));
    CHECK(!std::ranges::any_of(model.sub_rows,
                               [](const ui::Row& r) { return r.label == "Master Volume"; }));

    step(kU);
    step(kU);
    step(kOk);
    CHECK(ov.menu.search_typing);
    key.key.key = SDLK_ESCAPE;
    gui.backend->ProcessEvent(key);
    step(kBack);
    CHECK(!ov.menu.search_typing && OnPage(ov.menu, "ui.search"));
    CHECK(ov.menu.SearchQuery() == "Output filter");
    CHECK(ov.menu.FocusIndex() == 0);

    CheckPadSearch(gui, ov, step);
    step(kBack);
    CHECK(!ov.menu.HasSubPage() && ov.mode == OverlayMode::MainMenu);
}

void TestSearchInput()
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ui::detail::OpenMenuOnTab(ov, "play");
    ov.menu_alpha = 1.0F;

    const auto filter = settings.present_shader;
    CheckSearchInput(gui, ov);
    CHECK(settings.present_shader == filter);
    ov.active_backend = nullptr;
    controller.Close();
}

void TestSubviewBackRearmsHeldNavigation()
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.offscreen = true;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ui::detail::OpenMenuOnTab(ov, "display");
    ov.menu_alpha = 1.0F;
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    FocusRowByPad(canvas, ov, kTabDisplay, "Screen Filters");
    ov.nav.Rearm(0);

    const auto step = [&](ui::NavMask held)
    {
        gui.Begin({1280.0F, 720.0F});
        ov.nav_fired = ov.nav.Update(ui::NavSample{.digital = held}, 0.1F);
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };

    step(kOk);
    CHECK(OnPage(ov.menu, "display.filters"));
    const int parent_focus = TabFocus(ov.menu, kTabDisplay);
    step(kD);
    step(kD | kBack);
    CHECK(!ov.menu.HasSubPage());
    step(kD);
    step(kD);
    CHECK(TabFocus(ov.menu, kTabDisplay) == parent_focus);
    step(0);
    step(kD);
    CHECK(TabFocus(ov.menu, kTabDisplay) == parent_focus + 1);

    ov.active_backend = nullptr;
    controller.Close();
}

void WalkSubView(const ui::Canvas& canvas, OverlayState& ov, int tab, int row_idx)
{
    ui::Model model;
    InitManualTabs(model);
    ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab)];
    ov.menu.in_tabs = false;
    RootPage(ov.menu);
    SetTabFocus(ov.menu, tab, row_idx);
    ui::detail::BuildMenuModel(ov, model);
    (void)ui::Update(canvas, model, ov.menu, kOk, ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(ov.menu.HasSubPage());
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!model.sub_title.empty());
    if (!OnPage(ov.menu, "play.save_states"))
    {
        int focusable = 0;
        for (const ui::Row& r : model.sub_rows)
        {
            focusable += r.Focusable() ? 1 : 0;
        }
        std::set<int> seen;
        for (int step = 0; step < focusable + 1; ++step)
        {
            ui::detail::BuildMenuModel(ov, model);
            (void)ui::Update(canvas, model, ov.menu, kD, ui::Mouse{}, ui::detail::ActiveTheme(ov));
            seen.insert(ov.menu.FocusIndex());
        }
        CHECK(std::cmp_equal(seen.size(), focusable));
    }
    ui::detail::BuildMenuModel(ov, model);
    (void)ui::Update(canvas, model, ov.menu, kBack, ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(!ov.menu.HasSubPage() && ov.menu.tab_id == kTabIds[static_cast<std::size_t>(tab)] &&
          TabFocus(ov.menu, tab) == row_idx);
}

void CheckWholeTreeWalk(const ui::Canvas& canvas, OverlayState& ov)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    for (int tab = 0; tab < model.tab_count; ++tab)
    {
        const auto& rows = model[static_cast<std::size_t>(tab)].rows;
        for (std::size_t i = 0U; i < rows.size(); ++i)
        {
            if (rows[i].kind == ui::Row::Kind::Link)
            {
                WalkSubView(canvas, ov, tab, static_cast<int>(i));
            }
        }
    }
    ui::detail::OpenMenuOnTab(ov, "play");
}

void CheckPadOnlyTabRows(OverlayState& ov)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(ui::detail::FindOverlayCommand("return_to_title") != nullptr);
    CHECK(ui::detail::FindOverlayCommand("prompt_reset")->radial_assignable);
    CHECK(ui::detail::FindOverlayCommand("prompt_title")->radial_assignable);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(HasRowLabel(model[kTabPlay], "Quick Save"));
        CHECK(HasRowLabel(model[kTabPlay], "Quick Load"));
    }
    CHECK(HasRowLabel(model[kTabPlay], "Soft Reset"));
    CHECK(HasRowLabel(model[kTabPlay], "Return to Title"));
    CHECK(!HasRowLabel(model[kTabPlay], "Reset All Settings"));
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(HasRowLabel(model[kTabGameplay], "Saves & Recovery"));
    }
    CHECK(HasRowLabel(model[kTabGameplay], "Fast-Forward Speed"));
    CHECK(HasRowLabel(model[kTabGameplay], "Message Speed"));
    CHECK(HasRowLabel(model[kTabGameplay], "Reset All Settings"));
    CHECK(HasRowLabel(model[kTabDisplay], "Aspect Ratio"));
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.tab_count == 6);
    for (int t = 0; t < model.tab_count; ++t)
    {
        constexpr int kMaxBasicTabRows = 15;
        CHECK_MSG(CountBasicFocusableRows(model[static_cast<std::size_t>(t)]) <= kMaxBasicTabRows,
                  "tab " + std::to_string(t) + " basic row budget");
    }
}

void RunPadOnlySimulation()
{
    Gui native;
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.input = &input;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(native.backend.get(), MakeTestBakedSkin()));

    const ui::Vec2 win(1280.0F, 720.0F);
    native.Begin(win);
    const ui::Canvas canvas(native.backend.get(), ui::MakeFrame(win, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "play");
    ov.menu_alpha = 1.0F;

    CheckPadOnlyTabRows(ov);
    CheckWholeTreeWalk(canvas, ov);
    CheckMenuPadChanges(canvas, ov, settings);
    CheckNewViewsPad(canvas, ov, settings);
    CheckRadialPad(ov, settings);
    CheckVanillaPad(ov, settings);
    native.End();

    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
}

void TestPadOnlySimulation()
{
    RunPadOnlySimulation();
}

void DrawRadialStep(const Gui& gui, OverlayState& ov, ui::NavMask nav)
{
    gui.Begin({640, 360});
    ov.nav_fired = nav;
    ui::detail::DrawRadialMode(ov);
    gui.End();
}

void CheckRadialAdjustment(const Gui& gui, OverlayState& ov, const Settings& settings,
                           const int& changed)
{
    constexpr auto kNext = ui::Bit(ui::NavKey::TabNext);
    constexpr auto kPrev = ui::Bit(ui::NavKey::TabPrev);
    constexpr std::array<std::pair<ui::NavMask, int>, 8> kSteps{{
        {kNext, 2},
        {kNext, 4},
        {kNext, kInstantMessageSpeed},
        {kPrev, 4},
        {kNext, kInstantMessageSpeed},
        {kNext, 1},
        {kPrev, kInstantMessageSpeed},
        {kPrev, 4},
    }};
    const int initial_changes = changed;
    for (const auto& [nav, speed] : kSteps)
    {
        DrawRadialStep(gui, ov, nav);
        CHECK(settings.message_speed == speed);
    }
    CHECK(changed == initial_changes + 8);
    DrawRadialStep(gui, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden && settings.message_speed == 4 &&
          changed == initial_changes + 8);

    // Confirming Text Speed twice should recover the speed selected with the shoulders.
    for (const int expected : {kInstantMessageSpeed, 4})
    {
        ui::detail::SetMode(ov, OverlayMode::Radial);
        ov.radial.hovered = 4;
        DrawRadialStep(gui, ov, kOk);
        CHECK(ov.mode == OverlayMode::Hidden && settings.message_speed == expected);
    }
    CHECK(changed == initial_changes + 10);

    // Adjust the default text wedge. Confirm keeps the chosen speed.
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 4;
    DrawRadialStep(gui, ov, kPrev);
    DrawRadialStep(gui, ov, kOk);
    CHECK(ov.mode == OverlayMode::Hidden && settings.message_speed == 2);
    CHECK(changed == initial_changes + 11);
}

void CheckRadialFastForward(const Gui& gui, OverlayState& ov, Settings& settings,
                            const int& changed)
{
    const int initial_changes = changed;
    const int slot = ov.active_slot;
    settings.fast_forward_speed = 2U;
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 3;
    PadDeviceState pad{};
    pad.buttons[static_cast<std::size_t>(PadToken::LeftShoulder)] = true;
    DrawRadialStep(gui, ov, ui::NavSampler{}.Sample(pad).Held());
    CHECK(settings.fast_forward_speed == kUncappedFastForwardSpeed);
    CHECK(!ov.fast_forward_active && ov.active_slot == slot);
    CHECK(ov.mode == OverlayMode::Radial && ov.radial.hovered == 3);

    ov.last_input_gamepad = false;
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_E] = true;
    DrawRadialStep(gui, ov, ui::NavSampler{}.Sample({}, keys).Held());
    CHECK(settings.fast_forward_speed == 2U && changed == initial_changes + 2);
    CHECK(!ov.fast_forward_active && ov.active_slot == slot);
    DrawRadialStep(gui, ov, kOk);
    CHECK(ov.mode == OverlayMode::Hidden && ov.fast_forward_active);

    std::swap(settings.radial_slots[3], settings.radial_slots[5]);
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 5;
    keys[SDL_SCANCODE_E] = false;
    keys[SDL_SCANCODE_Q] = true;
    DrawRadialStep(gui, ov, ui::NavSampler{}.Sample({}, keys).Held());
    CHECK(settings.fast_forward_speed == kUncappedFastForwardSpeed);
    CHECK(ov.fast_forward_active && ov.active_slot == slot);
    ov.last_input_gamepad = true;
    pad = {};
    pad.buttons[static_cast<std::size_t>(PadToken::RightShoulder)] = true;
    const auto next = ui::NavSampler{}.Sample(pad).Held();
    DrawRadialStep(gui, ov, next);
    DrawRadialStep(gui, ov, next);
    CHECK(settings.fast_forward_speed == 3U && changed == initial_changes + 5);
    DrawRadialStep(gui, ov, kOk);
    CHECK(ov.mode == OverlayMode::Hidden && !ov.fast_forward_active);
    std::swap(settings.radial_slots[3], settings.radial_slots[5]);

    ov.cfg.vanilla = true;
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 3;
    DrawRadialStep(gui, ov, next);
    DrawRadialStep(gui, ov, kOk);
    CHECK(settings.fast_forward_speed == 3U && changed == initial_changes + 5);
    CHECK(!ov.fast_forward_active && ov.active_slot == slot);
    ov.cfg.vanilla = false;
}

void CheckRadialSettingBounds(const Gui& gui, OverlayState& ov, Settings& settings)
{
    constexpr auto kNext = ui::Bit(ui::NavKey::TabNext);
    constexpr auto kPrev = ui::Bit(ui::NavKey::TabPrev);
    settings.radial_slots[1] = "setting:audio.muted";
    ov.radial.hovered = 1;
    DrawRadialStep(gui, ov, kNext);
    CHECK(settings.muted);
    DrawRadialStep(gui, ov, kPrev);
    CHECK(!settings.muted);
    DrawRadialStep(gui, ov, kNext);
    CHECK(settings.muted);

    settings.radial_slots[2] = "setting:audio.volume";
    settings.volume = 1.0F;
    ov.radial.hovered = 2;
    DrawRadialStep(gui, ov, kNext);
    CHECK(std::fabs(settings.volume - 1.0F) < 0.01F);
    DrawRadialStep(gui, ov, kPrev);
    CHECK(std::fabs(settings.volume - 0.95F) < 0.01F);
    settings.volume = 0.02F;
    DrawRadialStep(gui, ov, kPrev);
    CHECK(std::fabs(settings.volume) < 0.01F);

    const SettingSpec* spec = FindSetting("gameplay.crash_backup_minutes");
    if (spec != nullptr && ui::detail::IsRadialSetting(*spec))
    {
        const int hard_max = static_cast<int>(SettingHardIntMax(*spec));
        settings.radial_slots[3] = "setting:gameplay.crash_backup_minutes";
        settings.crash_backup_minutes = spec->int_max;
        ov.radial.hovered = 3;
        DrawRadialStep(gui, ov, kNext);
        CHECK(settings.crash_backup_minutes == spec->int_max + 1);
        settings.crash_backup_minutes = hard_max;
        DrawRadialStep(gui, ov, kNext);
        CHECK(settings.crash_backup_minutes == hard_max);
        DrawRadialStep(gui, ov, kPrev);
        CHECK(settings.crash_backup_minutes == hard_max - 1);
    }
    DrawRadialStep(gui, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden);
}

void CheckRadialBackCancels(const Gui& gui, OverlayState& ov)
{
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 5;
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::Back));
    ui::detail::UpdateRadial(ov, {});
    CHECK(ov.mode == OverlayMode::Hidden);
    ov.nav_fired = 0;
}

void CheckRadialPointer(const Gui& gui, OverlayState& ov, Settings& settings)
{
    ui::detail::SetMode(ov, OverlayMode::Radial);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = 320.0F;
    event.motion.y = 280.0F;
    gui.backend->ProcessEvent(event);
    DrawRadialStep(gui, ov, 0);
    gui.backend->ProcessEvent(event);
    DrawRadialStep(gui, ov, 0);
    // A real click/wheel targets the pointer even if it has not moved since opening.
    settings.radial_slots[3] = "fast_forward";
    settings.fast_forward_speed = 2U;
    event.type = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.mouse_x = 320.0F;
    event.wheel.mouse_y = 280.0F;
    event.wheel.y = 1.0F;
    event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    gui.backend->ProcessEvent(event);
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.radial.hovered == 3 && settings.fast_forward_speed == 3U);
    CHECK(ov.mode == OverlayMode::Radial);
    DrawRadialStep(gui, ov, kR);
    CHECK(ov.radial.hovered == 4);
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.radial.hovered == 4); // Stationary mouse does not undo keyboard selection.
    // A neutral stick must keep the selection until the player confirms.
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.radial.hovered == 4);
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = 320.0F;
    event.button.y = 180.0F;
    gui.backend->ProcessEvent(event);
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    gui.backend->ProcessEvent(event);
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.mode == OverlayMode::Hidden);
    ui::detail::UpdateRadial(ov, {});
}

void CheckRadialClick(const Gui& gui, OverlayState& ov)
{
    const auto click_at = [&](float x, float y)
    {
        SDL_Event ev{};
        ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.x = x;
        ev.button.y = y;
        gui.backend->ProcessEvent(ev);
        ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
        gui.backend->ProcessEvent(ev);
        DrawRadialStep(gui, ov, 0);
    };
    ui::detail::SetMode(ov, OverlayMode::Radial);
    const bool before = ov.fast_forward_active;
    click_at(320.0F, 280.0F);
    CHECK(ov.mode == OverlayMode::Hidden && ov.fast_forward_active != before);
    ui::detail::SetMode(ov, OverlayMode::Radial);
    const bool after = ov.fast_forward_active;
    click_at(5.0F, 5.0F);
    CHECK(ov.mode == OverlayMode::Hidden && ov.fast_forward_active == after);
    ui::detail::UpdateRadial(ov, {});
}

void CheckRadialConfirm(const Gui& gui, OverlayState& ov, Settings& settings)
{
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 0;
    settings.message_speed = 1;
    DrawRadialStep(gui, ov, kOk);
    CHECK(settings.message_speed == 2 && ov.mode == OverlayMode::Radial);
    ov.radial.hovered = 3;
    const bool before = ov.fast_forward_active;
    DrawRadialStep(gui, ov, kOk);
    CHECK(ov.mode == OverlayMode::Hidden && ov.fast_forward_active != before);
    RouterOutput held;
    held.radial_held = true;
    for (int i = 0; i < 6; ++i)
    {
        ui::detail::UpdateRadial(ov, held);
    }
    CHECK(ov.mode == OverlayMode::Hidden); // Confirm does not reopen while R3 is still held.
    ui::detail::UpdateRadial(ov, {});
}

void TestRadialCheatsWithoutToasts()
{
    using ui::detail::OverlayCommand;
    Settings settings;
    CCheats cheats;
    OverlayState ov;
    ov.cfg.settings = &settings;
    ov.cfg.cheats = &cheats;
    static runtime::CheatFrame s_applied;
    cheats.BindApply([](const runtime::CheatFrame& frame) { s_applied = frame; });

    for (const auto command :
         {OverlayCommand::ToggleNoEncounters, OverlayCommand::ToggleFastRun,
          OverlayCommand::RestoreParty, OverlayCommand::GrantMaxZenny,
          OverlayCommand::CycleLevelingSpeed, OverlayCommand::CycleZennyMultiplier,
          OverlayCommand::CycleDropRateMultiplier, OverlayCommand::CycleItemMultiplier})
    {
        ui::detail::DispatchCommand(ov, command);
    }
    cheats.BeforeFrame();

    CHECK(s_applied.no_random_encounters && s_applied.fast_run && s_applied.restore_party &&
          s_applied.max_currency);
    CHECK(s_applied.leveling_speed == 175 && s_applied.currency_multiplier == 2 &&
          s_applied.drop_rate_multiplier == 2 && s_applied.item_multiplier == 2);
    CHECK_MSG(ov.toasts.empty(), std::to_string(ov.toasts.size()) + " cheat toasts");
}

void TestFastRunControls()
{
    Gui gui;
    Settings settings{};
    CCheats cheats;
    cheats.BindApply([](const runtime::CheatFrame&) {});
    const auto temp = test_util::MakeTempDir("bof3-fast-run");
    CFakeInput input;
    input.Install({});
    OverlayConfig config;
    config.settings = &settings;
    config.cheats = &cheats;
    config.input = &input;
    config.settings_file = temp / "bof3.toml";
    config.offscreen = true;
    OverlayController controller;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));

    settings.cheats.fast_run = true;
    settings.cheats.fast_run_speed = 150;
    settings.radial_slots[4] = "fast_run";
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 4;
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::TabNext));
    CHECK(settings.cheats.fast_run_speed == 155);
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::TabPrev));
    CHECK(settings.cheats.fast_run_speed == 150);
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::TabNext));
    CHECK(settings.cheats.fast_run_speed == 155);
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::Confirm));
    CHECK(ov.mode == OverlayMode::Hidden && settings.cheats.fast_run);

    ov.skin_atlas.Release(gui.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    std::filesystem::remove_all(temp);
}

void TestRadialSettingsAndBounds()
{
    Gui gui;
    Settings settings;
    settings.radial_slots[0] = "setting:qol.message_speed";
    int changed = 0;
    const auto temp = test_util::MakeTempDir("bof3-radial-settings");
    CFakeInput input;
    input.Install({});
    OverlayConfig cfg;
    cfg.settings_file = temp / "bof3.toml";
    cfg.settings = &settings;
    cfg.input = &input;
    cfg.offscreen = true;
    cfg.on_settings_changed = [&] { ++changed; };
    OverlayController controller;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    const SettingSpec* slot_spec = FindSetting("radial.slot_1");
    CHECK(slot_spec != nullptr);
    if (slot_spec != nullptr)
    {
        const auto choices = ov.dynamic_choices.Resolve(*slot_spec);
        CHECK(std::ranges::any_of(choices, [](const DynamicChoice& c)
                                  { return c.config_name == "setting:qol.message_speed"; }));
        const bool has_save = std::ranges::any_of(choices, [](const DynamicChoice& c)
                                                  { return c.config_name == "save"; });
        CHECK(has_save == runtime::kSaveStatesEnabled);
    }
    ov.active_backend = gui.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 0;
    CheckRadialAdjustment(gui, ov, settings, changed);
    CheckRadialFastForward(gui, ov, settings, changed);
    ui::detail::SetMode(ov, OverlayMode::Radial);
    CheckRadialSettingBounds(gui, ov, settings);
    CheckRadialBackCancels(gui, ov);
    CheckRadialPointer(gui, ov, settings);
    CheckRadialClick(gui, ov);
    CheckRadialConfirm(gui, ov, settings);
    ov.skin_atlas.Release(gui.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    CHECK(ReadSettings(cfg.settings_file).message_speed == 2);
    CHECK(ReadSettings(cfg.settings_file).fast_forward_speed == 3U);
    std::filesystem::remove_all(temp);
}

void VerifyStructuralProbe(ui::Backend* backend, int w, int h, const ui::Probe& probe,
                           bool expect_focus, const std::string& tag)
{
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), tag + " empty draw data");
    CheckProbe(probe, ui::Rect{0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)}, tag,
               false);
    bool has_focus = false;
    bool has_text = false;
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.name == "focus" && !item.rect.Empty())
        {
            has_focus = true;
        }
        if (item.kind == ui::ProbeKind::Label || item.kind == ui::ProbeKind::Value)
        {
            has_text = true;
        }
    }
    CHECK_MSG(has_text, tag + " missing text");
    if (expect_focus)
    {
        CHECK_MSG(has_focus, tag + " missing focus rect");
    }
}

void CheckProbeContained(const ui::Probe& probe, std::string_view region_name,
                         const std::string& tag)
{
    const auto container = std::ranges::find(probe.items, region_name, &ui::ProbeItem::name);
    CHECK_MSG(container != probe.items.end(),
              tag + " missing container " + std::string(region_name));
    if (container == probe.items.end())
    {
        return;
    }
    constexpr float kSlack = 1.0F;
    const ui::Rect& card = container->rect;
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.rect.Empty())
        {
            continue;
        }
        const bool inside = item.rect.x0 >= card.x0 - kSlack && item.rect.y0 >= card.y0 - kSlack &&
                            item.rect.x1 <= card.x1 + kSlack && item.rect.y1 <= card.y1 + kSlack;
        CHECK_MSG(inside, tag + " outside " + std::string(region_name) + ": " + Describe(item));
    }
}

ui::Rect ProbeRegion(const ui::Probe& probe, std::string_view name)
{
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name == name)
        {
            return item.rect;
        }
    }
    return {};
}

void CheckHUDStructural(ui::Backend* backend, const RuntimeMetrics& metrics,
                        const Keybindings& bindings, const ui::UIFrame& frame, int w, int h,
                        int level, bool banner, const std::string& tag, const ui::UITheme& ui_theme)
{
    backend->BeginFrame({static_cast<float>(w), static_cast<float>(h)});
    ui::Probe probe;
    const ui::Canvas canvas(backend, frame, &probe);
    const std::vector<OsdToast> toasts = {{"Saved Slot 1", ui_theme.accent, 2.0F, 2.55F}};
    HUDScene scene;
    scene.metrics = &metrics;
    scene.level = level;
    scene.banner = banner;
    scene.input_display = true;
    scene.toasts = toasts;
    scene.bindings = &bindings;
    scene.ui_theme = &ui_theme;
    runtime::InfoPanel panel{.line_count = 2U, .lines = {"Encounter 3/40", "Water 120/240"}};
    scene.info_panel = &panel;
    DrawHUDScene(canvas, scene);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, false, tag);
    CHECK_MSG(std::ranges::count(probe.items, "Water 120/240", &ui::ProbeItem::name) == 1,
              tag + " missing info panel");
    if (level > kMetricsHUDSimple)
    {
        const auto shown = [&probe](std::string_view label)
        { return std::ranges::count(probe.items, label, &ui::ProbeItem::name) > 0; };
        CHECK_MSG(shown("1% low") == (metrics.summary.one_pct_low_fps > 0.0F),
                  tag + " 1% low without samples");
        CHECK_MSG(shown("Audio delay") == (metrics.audio.total_latency_ms > 0.0F),
                  tag + " audio delay without samples");
    }
}

void CheckStructuralSubview(ui::Backend* backend, OverlayState& ov, const Keybindings& bindings,
                            const ui::UIFrame& frame, int w, int h, const std::string& tag,
                            const ui::UITheme& ui_theme, std::string_view page)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ui::Probe probe;
    const ui::Canvas c(backend, frame, &probe);
    ui::detail::OpenMenuOnTab(ov, "play");
    ui::detail::NavigateMenuPage(ov, page);
    ov.menu.dialog = false;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, true, tag);
}

void CheckStepExtraStructuralSurfaces(ui::Backend* backend, OverlayState& ov,
                                      const RuntimeMetrics& metrics, const Keybindings& bindings,
                                      const ui::UIFrame& frame, int w, int h,
                                      const std::string& pfx, const ui::UITheme& ui_theme)
{
    RootPage(ov.menu);
    CheckHUDStructural(backend, metrics, bindings, frame, w, h, 1, false, pfx + "hud_simple_toast",
                       ui_theme);
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ov.radial.hovered = 0;
    ui::detail::DrawRadialMode(ov);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "radial");
}

void CheckBootCardSurfaces(ui::Backend* backend, OverlayState& ov, int w, int h,
                           const std::string& pfx)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ov.boot.editing_path = false;
    ov.boot.focused_btn = 2;
    ui::detail::DrawBootCardFrame(ov, "Breath of Fire III", "USA (SLUS-00422)",
                                  "Drop disc image here.", false);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "boot");

    backend->BeginFrame(win);
    ov.boot.editing_path = true;
    ov.boot.path_input = "/games/bof3/Breath of Fire III (USA).cue";
    ui::detail::DrawBootCardFrame(ov, "Breath of Fire III", "USA (SLUS-00422)",
                                  "Drop disc image here.", false);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "boot_path_input");
    ov.boot.editing_path = false;
    ov.boot.path_input.clear();
}

void CheckDiscPickerStateDraw(ui::Backend* backend, OverlayState& ov, int w, int h,
                              const std::string& tag, const ui::UITheme& ui_theme)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ui::Probe probe;
    const ui::Canvas canvas(backend, ui::MakeFrame(win, 1.0F, {}), &probe);
    ui::detail::DrawDiscPickerFrame(ov, canvas, &ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, true, tag);
    CheckProbeContained(probe, "boot-card", tag);
}

void PopulateStressPickerRecents(OverlayState& ov)
{
    ov.boot.recent_discs = {
        {.path = "/games/bof3/game.cue",
         .label = "Remembered disc",
         .detail = "/games/bof3/Breath of Fire III (USA).cue",
         .exists = true},
        {.path = "/games/old/game.cue",
         .label = "Next to executable",
         .detail = "/games/old/game.cue",
         .exists = false},
        {.path = "/games/backup/game.cue",
         .label = "Current folder",
         .detail = "/games/backup/Breath of Fire III (USA).cue",
         .exists = true},
        {.path = "/media/usb/discs/game.cue",
         .label = "Detected location",
         .detail = "/media/usb/discs/game.cue",
         .exists = true},
    };
}

void CheckDiscPickerStates(ui::Backend* backend, OverlayState& ov, int w, int h,
                           const std::string& pfx, const ui::UITheme& ui_theme)
{
    const BootPhase prev_phase = ov.boot_phase;
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    PopulateStressPickerRecents(ov);
    ov.boot.validation = BootValidationKind::Warning;
    ov.boot.validation_heading = "Disc needed";
    ov.boot.validation_detail = "No Breath of Fire III disc was found.";
    ov.boot.attempted_path = "/games/old/game.cue";
    ov.boot.drag_over = false;
    ov.boot.editing_path = false;
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_default", ui_theme);
    ov.boot.drag_over = true;
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_drag", ui_theme);
    ov.boot.drag_over = false;
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail = "This disc is not the supported USA release (SLUS-00422).";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_error", ui_theme);
    ov.boot.editing_path = true;
    ov.boot.path_input =
        "/games/backups/Breath of Fire III (USA)/Breath of Fire III (USA) - long path.cue";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_error_path", ui_theme);
    ov.boot.editing_path = false;
    ov.boot.path_input.clear();
    ov.boot.validation = BootValidationKind::Success;
    ov.boot.validated_path = "/games/bof3/game.cue";
    ov.boot.validation_heading = "Disc verified";
    ov.boot.validation_detail = "Breath of Fire III (USA, SLUS-00422)";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_success", ui_theme);
    ov.boot.editing_path = true;
    ov.boot.path_input = "/games/bof3/game.cue";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_path", ui_theme);
    ov.boot.editing_path = false;
    ov.boot.path_input.clear();
    ov.boot.recent_discs.clear();
    ov.boot.validation = BootValidationKind::None;
    ov.boot.validation_heading.clear();
    ov.boot.validation_detail.clear();
    ov.boot.validated_path.clear();
    ov.boot.attempted_path.clear();
    ov.boot_phase = prev_phase;
}

void CheckExtraStructuralSurfaces(ui::Backend* backend, OverlayState& ov,
                                  const RuntimeMetrics& metrics, const Keybindings& bindings,
                                  const ui::UIFrame& frame, int w, int h, const std::string& pfx,
                                  const ui::UITheme& ui_theme)
{
    const std::array<std::string_view, 4> subs = {
        runtime::kSaveStatesEnabled ? "play.save_states" : "play",
        "gameplay.cheats",
        "play.memory_cards",
        "controls.radial",
    };
    const std::array<const char*, 4> sub_names = {"saves", "boosters", "memcards", "radial_slots"};
    for (std::size_t i = 0; i < subs.size(); ++i)
    {
        CheckStructuralSubview(backend, ov, bindings, frame, w, h, pfx + sub_names[i], ui_theme,
                               subs[i]);
    }
    CheckStepExtraStructuralSurfaces(backend, ov, metrics, bindings, frame, w, h, pfx, ui_theme);
    CheckBootCardSurfaces(backend, ov, w, h, pfx);
    CheckDiscPickerStates(backend, ov, w, h, pfx, ui_theme);
}

void CheckStructuralCase(ui::Backend* backend, OverlayState& ov, const RuntimeMetrics& metrics,
                         const Keybindings& bindings, Size sz, bool game_theme)
{
    const ui::Vec2 win(sz.w, sz.h);
    const int w = static_cast<int>(sz.w);
    const int h = static_cast<int>(sz.h);
    const std::string pfx =
        std::to_string(w) + "x" + std::to_string(h) + (game_theme ? "_game_" : "_neutral_");
    const ui::UITheme ui_theme =
        game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
    const ui::UIFrame frame = ui::MakeFrame(win, 1.0F, {});

    for (int tab = 0; tab < 6; ++tab)
    {
        backend->BeginFrame(win);
        ui::Probe probe;
        const ui::Canvas c(backend, frame, &probe);
        ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab)];
        RootPage(ov.menu);
        ov.menu.expanders["play:advanced"] = (tab == 0);
        ui::Model model;
        InitManualTabs(model);
        ui::detail::BuildMenuModel(ov, model);
        ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
        backend->EndFrame();
        VerifyStructuralProbe(backend, w, h, probe, true, pfx + "tab" + std::to_string(tab));
    }
    ov.menu.expanders.clear();

    backend->BeginFrame(win);
    ui::Probe cprobe;
    const ui::Canvas cc(backend, frame, &cprobe);
    ui::DrawConsole(cc, ov.console, ui::Device::PlayStation, bindings, ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, cprobe, true, pfx + "console");

    CheckHUDStructural(backend, metrics, bindings, frame, w, h, 2, true, pfx + "hud", ui_theme);
    CheckExtraStructuralSurfaces(backend, ov, metrics, bindings, frame, w, h, pfx, ui_theme);
}

void CheckCompactMenuTabs(const Gui& gui, OverlayState& ov, const ui::UITheme& ui_theme)
{
    const ui::Vec2 size{480.0F, 180.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    ui::MenuState st;
    const ui::Layout lay = ui::ComputeLayout(canvas, model, st, ui_theme);
    for (std::size_t i = 0; i < lay.tabs.size(); ++i)
    {
        const ui::Rect tab = lay.tabs[i];
        CHECK(tab.H() >= lay.font);
        CHECK(tab.Inside(lay.rail));
        CHECK(i == 0U || tab.y0 >= lay.tabs[i - 1U].y1);
    }

    const ui::Rect last = lay.tabs.back();
    const ui::Mouse click{{(last.x0 + last.x1) * 0.5F, last.y1 - 1.0F}, true};
    CHECK(ui::Update(canvas, model, st, 0U, click, ui_theme) == ui::Result::None);
    CHECK(st.tab_id == model.tabs.back().id);
    gui.End();
}

ui::Rect MenuFrameFor(const Gui& gui, const ui::UIFrame& frame, OverlayState& ov,
                      const ui::UITheme& ui_theme, const std::string& tag)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    ui::Draw(canvas, model, ov.menu, ui::Device::PlayStation, DefaultKeybindings(), 1.0F, "BOF III",
             ui_theme);
    const auto it = std::ranges::find(probe.items, "menu", &ui::ProbeItem::name);
    CHECK_MSG(it != probe.items.end(), tag + " drew no menu frame");
    const ui::Rect panel = it == probe.items.end() ? ui::Rect{} : it->rect;
    const auto dialog = std::ranges::find(probe.items, "dialog", &ui::ProbeItem::name);
    if (dialog != probe.items.end())
    {
        const ui::Rect& d = dialog->rect;
        CHECK_MSG(d.Inside(panel), tag + " dialog outside the frame");
        CHECK_MSG(std::abs((d.x0 + d.x1) - (panel.x0 + panel.x1)) <= 1.0F &&
                      std::abs((d.y0 + d.y1) - (panel.y0 + panel.y1)) <= 1.0F,
                  tag + " dialog not centred on the frame");
    }
    return panel;
}

void CheckStableMenuFrame(const Gui& gui, OverlayState& ov, ui::Vec2 size,
                          const ui::UITheme& ui_theme)
{
    const std::string pfx = std::to_string(static_cast<int>(size.x)) + "x" +
                            std::to_string(static_cast<int>(size.y)) + " stable frame ";
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    gui.Begin(size);
    ov.menu.ResetTransientOnClose();
    ov.menu.tab_id = "play";
    RootPage(ov.menu);
    const ui::Rect want = MenuFrameFor(gui, frame, ov, ui_theme, pfx + "tab 0");
    CHECK_MSG(!want.Empty() && want.Inside(frame.Window()), pfx + "frame outside the window");
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto same = [&](const std::string& tag)
    {
        const ui::Rect got = MenuFrameFor(gui, frame, ov, ui_theme, pfx + tag);
        CHECK_MSG(got.x0 == want.x0 && got.y0 == want.y0 && got.x1 == want.x1 && got.y1 == want.y1,
                  pfx + tag + " moved: " + Describe({ui::ProbeKind::Region, "got", got}) + " vs " +
                      Describe({ui::ProbeKind::Region, "tab 0", want}));
    };
    for (int tab = 0; tab < model.tab_count; ++tab)
    {
        ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab)];
        same("tab " + std::to_string(tab));
        ov.menu.dialog = true;
        ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
        same("tab " + std::to_string(tab) + " dialog");
        ov.menu.dialog = false;
    }
    ov.menu.tab_id = "play";
    constexpr std::array<std::string_view, 8> kSubPages = {
        "play.memory_cards", "gameplay.speed",  "gameplay.fixes", "gameplay.qol",
        "display.rendering", "display.filters", "display.color",  "display.hud",
    };
    for (const std::string_view page : kSubPages)
    {
        ui::detail::NavigateMenuPage(ov, page);
        same("sub view " + std::string(page));
    }
    RootPage(ov.menu);
    ov.menu.tab_id = "play";
    gui.End();
}

void TestStructuralThemes()
{
    constexpr std::array<Size, 2> kSizes = {{
        {640.0F, 360.0F, 1.0F},
        {1280.0F, 720.0F, 1.0F},
    }};
    Gui native;
    Settings settings;
    settings.developer_mode = true;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.input = &input;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    CHECK(ov.skin_atlas.LoadFromBaked(native.backend.get(), MakeTestBakedSkin()));
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 60.0F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;

    CheckCompactMenuTabs(native, ov, ui::MakeNeutralTheme());
    CheckCompactMenuTabs(native, ov, ui::MakeGameTheme(&ov.skin_atlas));
    for (const ui::Vec2 size : {ui::Vec2{480.0F, 270.0F}, ui::Vec2{1280.0F, 720.0F}})
    {
        CheckStableMenuFrame(native, ov, size, ui::MakeGameTheme(&ov.skin_atlas));
        CheckStableMenuFrame(native, ov, size, ui::MakeNeutralTheme());
    }
    for (const Size& sz : kSizes)
    {
        CheckStructuralCase(native.backend.get(), ov, metrics, bindings, sz, false);
        CheckStructuralCase(native.backend.get(), ov, metrics, bindings, sz, true);
    }
    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
}

void TestSaveThumbnailBackendLifetime()
{
    OverlayState ov;
    Settings settings{};
    ov.cfg.settings = &settings;
    ov.slots.front().summary = {
        .slot = 1, .occupied = true, .thumb_w = 1U, .thumb_h = 1U, .thumb_rgb = {12U, 34U, 56U}};
    ov.slot_dirty.front() = true;

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        ui::detail::RefreshDirtyThumbnails(ov);
        CHECK(ov.slot_dirty.front());

        Gui gui;
        ov.active_backend = gui.backend.get();
        ui::detail::RefreshDirtyThumbnails(ov);
        CHECK(!ov.slot_dirty.front());
        ui::MenuContext ctx;
        ctx.settings = &settings;
        ctx.overlay = &ov;
        ctx.conditions.save_states = true;
        ui::PageBuilder builder(ctx, ui::PageLayoutKind::Grid);
        ui::detail::BuildSaveStatesPage(builder, ctx);
        const auto thumbnail = builder.Grid().cards.front().thumbnail;
        CHECK(thumbnail != ui::kInvalidTexture);

        const ui::UIFrame frame;
        gui.Begin(frame.size);
        ui::Canvas(ov.active_backend, frame).Image(thumbnail, frame.Window());
        gui.End();
        const auto draw = gui.backend->CaptureDrawData();
        CHECK(draw.textures.size() == 2U);
        if (draw.textures.size() == 2U)
        {
            constexpr std::array<std::uint8_t, 4> kExpected = {12U, 34U, 56U, 255U};
            CHECK(std::ranges::equal(kExpected,
                                     std::span(draw.textures.back().pixels, kExpected.size())));
        }

        ui::detail::ReleaseSlotTextures(ov);
        CHECK(ov.slots.front().texture == ui::kInvalidTexture);
        CHECK(gui.backend->CaptureDrawData().textures.size() == 1U);
        ov.active_backend = nullptr;
    }
}

void CheckDeferredSlotCancellation(OverlayState& ov)
{
    CHECK(ov.cfg.machine->RunVBlank({}).running);
    CHECK(ov.cfg.machine->RunVBlank({}).running && !ov.cfg.machine->CanSnapshot());
    ui::detail::DoLoadSlot(ov, 1);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 5U));
    CHECK(ov.slot_operation.has_value());
    if (ov.slot_operation)
    {
        CHECK(!ui::detail::ProcessPendingSlot(ov, ov.slot_operation->deadline_ns));
        CHECK(!ov.slot_operation && ov.toasts.back().text.find("timed out") != std::string::npos);
    }
    ui::detail::DoSaveSlot(ov, 2);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 6U));
    ui::detail::SetMode(ov, OverlayMode::MainMenu);
    CHECK(!ov.slot_operation && ov.toasts.back().text == "Save Slot 2 canceled");
}

void CheckCrossSessionSlotLoad(runtime::Machine& machine, const std::filesystem::path& folder,
                               OverlayState& ov)
{
    // Cross-session load: a snapshot carrying legacy/different rules still loads cleanly in an
    // interactive session with empty snapshot rules, and updates active_slot + reapplies settings.
    constexpr int kCrossSessionSlot = 3;
    constexpr int kInitialActiveSlot = 1;
    constexpr std::uint64_t kCrossSaveNowNs = 10U;
    constexpr std::uint64_t kCrossLoadNowNs = 11U;
    machine.SetSnapshotRules("vanilla=false fast_cd=false text=1 leveling=100");
    if (!machine.CanSnapshot())
    {
        CHECK(machine.RunVBlank({}).running && machine.CanSnapshot());
    }
    const auto cross_vsync = machine.VSync();
    ui::detail::DoSaveSlot(ov, kCrossSessionSlot);
    CHECK(!ui::detail::ProcessPendingSlot(ov, kCrossSaveNowNs));
    CHECK(!ov.slot_operation && std::filesystem::exists(SaveStatePath(folder, kCrossSessionSlot)));

    Settings session_settings;
    int reapplied = 0;
    ov.cfg.settings = &session_settings;
    ov.cfg.on_settings_changed = [&] { ++reapplied; };
    machine.SetSnapshotRules({});
    CHECK(machine.RunVBlank({}).running);
    if (!machine.CanSnapshot())
    {
        CHECK(machine.RunVBlank({}).running && machine.CanSnapshot());
    }
    ov.active_slot = kInitialActiveSlot;
    ui::detail::DoLoadSlot(ov, kCrossSessionSlot);
    CHECK(ui::detail::ProcessPendingSlot(ov, kCrossLoadNowNs));
    CHECK(!ov.slot_operation && machine.VSync() == cross_vsync &&
          ov.active_slot == kCrossSessionSlot && reapplied == 1);
    ov.cfg.settings = nullptr;
    ov.cfg.on_settings_changed = {};
}

void CheckDeferredSlotSaveAndLoad(runtime::Machine& machine, const std::filesystem::path& folder)
{
    const auto path = SaveStatePath(folder, 1);
    OverlayState ov;
    ov.cfg.machine = &machine;
    ov.cfg.data_dir = folder;
    ov.mode = OverlayMode::MainMenu;

    CHECK(machine.RunVBlank({}).running && !machine.CanSnapshot());
    ui::detail::DoSaveSlot(ov, 1);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 1U));
    CHECK(ov.slot_operation && ov.slot_operation->deadline_ns != 0U);
    CHECK(ov.mode == OverlayMode::Hidden && !std::filesystem::exists(path));
    CHECK(machine.RunVBlank({}).running && machine.CanSnapshot());
    const auto saved_vsync = machine.VSync();
    CHECK(!ui::detail::ProcessPendingSlot(ov, 2U));
    CHECK_MSG(!ov.slot_operation && std::filesystem::exists(path), ov.toasts.back().text);

    CHECK(machine.RunVBlank({}).running);
    CHECK(machine.RunVBlank({}).running && !machine.CanSnapshot());
    ui::detail::DoLoadSlot(ov, 1);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 3U));
    CHECK(ov.slot_operation && ov.slot_operation->deadline_ns != 0U);
    CHECK(machine.RunVBlank({}).running && machine.CanSnapshot());
    CHECK(ui::detail::ProcessPendingSlot(ov, 4U));
    CHECK(!ov.slot_operation && machine.VSync() == saved_vsync);

    CheckDeferredSlotCancellation(ov);
    CheckCrossSessionSlotLoad(machine, folder, ov);
}

void TestSaveRequestsWaitForSnapshotBoundary()
{
    class CEmptyDisc final : public psx::IDiscSource
    {
    public:
        std::optional<psx::DiscFile> Find(std::string_view /*path*/) override
        {
            return std::nullopt;
        }

        bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

        [[nodiscard]] std::string Describe() const override { return {}; }
    };

    CEmptyDisc disc;
    const bool was_headless = platform::IsHeadlessMode();
    platform::SetHeadlessMode(true);
    const auto restore_video = core::MakeScopeExit(
        [was_headless]()
        {
            platform::ShutdownPlatform();
            platform::SetHeadlessMode(was_headless);
        });
    if (!platform::InitHostPlatform())
    {
        std::puts("deferred save-state test skipped (no GPU)");
        return;
    }
    runtime::Game game{};
    game.main = []()
    {
        while (true)
        {
            (void)VSync(0);
            (void)VSync(2);
        }
    };
    const auto machine = runtime::Machine::Create(
        disc, game, psx::ActiveVideo() != nullptr ? *psx::ActiveVideo() : platform::DefaultVideo());
    CHECK(machine != nullptr);
    if (!machine)
    {
        return;
    }

    const auto folder = test_util::MakeTempDir("bof3-deferred-save");
    CheckDeferredSlotSaveAndLoad(*machine, folder);
    std::filesystem::remove_all(folder);
}

void TestFrameTargetFollowsRegion()
{
    RuntimeMetrics metrics;
    CHECK(std::fabs(metrics.TargetFrameMs() - (1000.0F / 59.94F)) < 0.01F);
    metrics.is_pal = true;
    CHECK(std::fabs(metrics.TargetFrameMs() - 20.0F) < 0.01F);
    CHECK(metrics.VBlankHz() == 50.0F);
}

void TestRewindSecondsReadLiveBuffer()
{
    Settings settings;
    settings.metrics_hud_mode = 0;
    std::unique_ptr<core::RewindBuffer> buffer;
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    const OverlayState& ov = controller.State();
    CHECK(ui::detail::ActiveRewind(ov) == nullptr);
    CHECK(ui::detail::RewindFrameCount(ov) == 0U);
    CHECK(ui::detail::RewindBufferedSeconds(ov) == 0.0F);
    buffer = std::make_unique<core::RewindBuffer>();
    CHECK(ui::detail::ActiveRewind(ov) == buffer.get());
    const std::vector<std::uint8_t> snap(4096U, 0x5AU);
    for (std::uint64_t vsync : {600U, 780U, 960U})
    {
        CHECK(buffer->Push(vsync, snap));
    }
    CHECK(ui::detail::RewindFrameCount(ov) == 3U);
    CHECK(std::fabs(ui::detail::RewindBufferedSeconds(ov) - (360.0F / 59.94F)) < 0.01F);
    CHECK(ui::detail::VBlankSpanSeconds(960U, 600U) == 0.0F);
    CHECK(std::fabs(ui::detail::VBlankSpanSeconds(0U, 5994U) - 100.0F) < 0.01F);
    controller.Close();
    buffer.reset();
}

void CheckSaveAlwaysDeferredFlows(OverlayController& controller, OverlayState& ov,
                                  runtime::CardSaveReadiness& readiness, int& open_calls,
                                  int& suspend_calls)
{
    readiness = runtime::CardSaveReadiness::DeferredBattle;
    ui::detail::RequestCardSave(ov);
    CHECK(ov.card_save.phase == CardSavePhase::Queued && suspend_calls == 1 &&
          ov.card_save.status_label == "Card save queued");
    controller.StepPendingCardSave();
    CHECK(open_calls == 3 && ov.card_save.phase == CardSavePhase::Queued);
    readiness = runtime::CardSaveReadiness::Ready;
    controller.StepPendingCardSave();
    CHECK(open_calls == 4 && ov.card_save.phase == CardSavePhase::Idle &&
          ov.card_save.status_label.empty());

    readiness = runtime::CardSaveReadiness::DeferredWorldMap;
    ui::detail::RequestCardSave(ov);
    CHECK(ov.card_save.phase == CardSavePhase::Queued && suspend_calls == 2);
    ui::detail::RequestCardSave(ov);
    CHECK(ov.card_save.phase == CardSavePhase::Idle && ov.card_save.status_label.empty());
}

void TestSaveAlwaysSettleQueueAndCancel()
{
    static runtime::CardSaveReadiness s_readiness = runtime::CardSaveReadiness::Ready;
    runtime::Game game{};
    game.card_save_readiness = []() { return s_readiness; };

    Settings settings;
    int open_calls = 0;
    int suspend_calls = 0;
    OverlayController controller;
    OverlayConfig config;
    config.game = &game;
    config.settings = &settings;
    config.open_card_save = [&open_calls]()
    {
        ++open_calls;
        return s_readiness == runtime::CardSaveReadiness::Ready;
    };
    config.save_suspend = [&suspend_calls]()
    {
        ++suspend_calls;
        return true;
    };
    controller.Install(config);
    OverlayState& ov = controller.State();

    s_readiness = runtime::CardSaveReadiness::Ready;
    ui::detail::RequestCardSave(ov);
    CHECK(open_calls == 1 && ov.card_save.phase == CardSavePhase::Idle);

    s_readiness = runtime::CardSaveReadiness::SettleNeutral;
    ui::detail::RequestCardSave(ov);
    CHECK(ov.card_save.phase == CardSavePhase::Settling && !ov.card_save.close_field_menu);
    std::uint16_t pad = psx::detail::kUp | psx::detail::kCross;
    CHECK(controller.ApplyCardSavePadOverride(pad) && pad == 0U);
    s_readiness = runtime::CardSaveReadiness::Ready;
    controller.StepPendingCardSave();
    CHECK(open_calls == 2 && ov.card_save.phase == CardSavePhase::Idle);

    s_readiness = runtime::CardSaveReadiness::CloseFieldMenu;
    ui::detail::RequestCardSave(ov);
    CHECK(ov.card_save.phase == CardSavePhase::Settling && ov.card_save.close_field_menu);
    pad = psx::detail::kUp;
    CHECK(controller.ApplyCardSavePadOverride(pad) && pad == psx::detail::kCircle);
    s_readiness = runtime::CardSaveReadiness::Ready;
    controller.StepPendingCardSave();
    CHECK(open_calls == 3 && ov.card_save.phase == CardSavePhase::Idle);

    CheckSaveAlwaysDeferredFlows(controller, ov, s_readiness, open_calls, suspend_calls);
    controller.Close();
}

void TestRewindResetCancelAndLiveOffset()
{
    Settings settings;
    settings.rewind_enabled = true;
    auto buffer = std::make_unique<core::RewindBuffer>();
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    OverlayState& ov = controller.State();
    const std::vector<std::uint8_t> snap(4096U, 0x5AU);
    CHECK(buffer->Push(180U, snap));
    CHECK(buffer->Push(360U, snap));
    ov.last_rewind_vsync = 360U;
    controller.ResetRewindHistory(2242U);
    CHECK(buffer->Size() == 0U && ov.last_rewind_vsync == 2242U);

    CHECK(buffer->Push(2422U, snap));
    ov.mode = OverlayMode::RewindBar;
    ov.rewind_cursor = 0U;
    ov.rewind_cancel_vsync = 2542U;
    ov.rewind_has_cancel = true;
    ov.rewind_cancel_snap = {1U, 2U, 3U};
    const RewindBarViewData view = ui::detail::RewindView(ov);
    CHECK(view.frame_count == 1U);
    CHECK(std::fabs(view.offset_seconds - (120.0F / 59.94F)) < 0.02F);
    CHECK(std::fabs(view.buffered_seconds - (120.0F / 59.94F)) < 0.02F);

    ui::detail::CancelRewindBar(ov);
    CHECK(ov.mode == OverlayMode::Hidden && !ov.rewind_has_cancel && ov.rewind_cancel_snap.empty());
    controller.Close();
}

void CheckRewindMenuEntries(OverlayState& ov)
{
    if constexpr (!runtime::kSaveStatesEnabled)
    {
        return;
    }
    // 1. Single-frame buffer reports "<1s" instead of "Empty" in Play menu.
    {
        ui::Model model;
        InitManualTabs(model);
        ui::detail::BuildMenuModel(ov, model);
        bool found_rewind = false;
        for (const ui::Row& row : model.tabs[0].rows)
        {
            if (row.label == "Rewind Timeline" && row.detail != nullptr)
            {
                found_rewind = true;
                CHECK(row.detail() == "<1s");
            }
        }
        CHECK(found_rewind);
    }

    // 2. gameplay.async_rewind is grouped in Autosave & Rewind (RecoverySettings).
    ui::detail::NavigateMenuPage(ov, "gameplay.recovery");
    ov.menu.expanders["gameplay.recovery:advanced"] = true;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    bool has_enabled = false;
    bool has_mem = false;
    bool has_async = false;
    for (const ui::Row& row : model.sub_rows)
    {
        has_enabled = has_enabled || row.label == "Rewind History";
        has_mem = has_mem || row.label == "Rewind Memory";
        has_async = has_async || row.label == "Async Rewind Compression";
    }
    CHECK(has_enabled && has_mem && has_async);
    RootPage(ov.menu);
}

void CheckRewindBarRouting(OverlayState& ov, core::RewindBuffer& buffer,
                           std::span<const std::uint8_t> snap)
{
    if constexpr (!runtime::kSaveStatesEnabled)
    {
        return;
    }
    // 3. SetMode(RewindBar) clears stale nav_fired Confirm so opening from Menu/Radial
    // does not immediately confirm and close the rewind bar on the same frame.
    CHECK(buffer.Push(360U, snap));
    ov.nav_fired = ui::Bit(ui::NavKey::Confirm);
    ui::detail::SetMode(ov, OverlayMode::RewindBar);
    CHECK(ov.nav_fired == 0U && ov.mode == OverlayMode::RewindBar);

    // 4. Out-of-range cursor is clamped to valid bounds in RewindView.
    ov.rewind_cursor = 99U;
    ov.rewind_cancel_vsync = 540U;
    const RewindBarViewData clamped = ui::detail::RewindView(ov);
    CHECK(ov.mode == OverlayMode::RewindBar && clamped.frame_count == 2U && clamped.cursor == 1U);

    // 5. Hotkeys are restricted while RewindBar is open: Pause/QuickSave are blocked,
    // while Rewind/Menu cleanly cancel the rewind bar.
    RouterOutput router{};
    router.shell_triggers = ActionBit(InputAction::Pause) | ActionBit(InputAction::QuickSave);
    ui::detail::HandleHotkeys(ov, router);
    CHECK(ov.mode == OverlayMode::RewindBar && !ov.slot_operation.has_value());

    router.shell_triggers = ActionBit(InputAction::Rewind);
    ui::detail::HandleHotkeys(ov, router);
    CHECK(ov.mode == OverlayMode::Hidden);

    // 6. Empty buffer auto-cancels RewindBar in RewindView.
    ui::detail::SetMode(ov, OverlayMode::RewindBar);
    buffer.Clear();
    (void)ui::detail::RewindView(ov);
    CHECK(ov.mode == OverlayMode::Hidden);
}

ui::Rect ProbeRewindHUDRect(Gui& gui, const ui::UIFrame& frame, const Keybindings& bindings)
{
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 60.0F;
    metrics.summary.avg_ms = 16.6F;
    metrics.rewind_budget_mb = 32.0F;
    metrics.rewind_used_mb = 12.5F;
    metrics.rewind_seconds = 18.0F;
    metrics.rewind_frames = 6U;

    ui::Rect rewind_rect{};
    bool found_hud_rewind = false;
    gui.Begin({1280.0F, 720.0F});
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    RewindBarViewData rewind;
    rewind.frame_count = 20U;
    rewind.cursor = 10U;
    rewind.buffered_seconds = 20.0F;
    rewind.offset_seconds = 10.0F;
    HUDScene scene;
    scene.metrics = &metrics;
    scene.level = 2;
    scene.rewind = &rewind;
    scene.bindings = &bindings;
    DrawHUDScene(canvas, scene);
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name == "rewind")
        {
            rewind_rect = item.rect;
        }
        found_hud_rewind =
            found_hud_rewind || (item.kind == ui::ProbeKind::Label && item.name == "Rewind");
    }
    gui.End();
    CHECK(!rewind_rect.Empty() && found_hud_rewind);
    return rewind_rect;
}

RewindBarViewData DrawRewindPass(Gui& gui, const ui::UIFrame& frame, const Keybindings& bindings,
                                 bool accept_input)
{
    gui.Begin({1280.0F, 720.0F});
    RewindBarViewData data;
    data.frame_count = 20U;
    data.cursor = 10U;
    data.accept_input = accept_input;
    HUDScene scene;
    scene.rewind = &data;
    scene.bindings = &bindings;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame), scene);
    gui.End();
    return data;
}

void CheckRewindBarPointerInput()
{
    // 7. DrawRewindBar: accept_input=false suppresses clicks, mouse drag scrubs track,
    // mouse wheel steps cursor, and Detailed Metrics HUD displays Rewind row.
    Gui gui;
    const ui::UIFrame frame = ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {});
    const Keybindings bindings = DefaultKeybindings();
    const ui::Rect rewind_rect = ProbeRewindHUDRect(gui, frame, bindings);

    // Track is near y0 + pad + 1.8*f; test left-side drag with mouse_left_down (no UP yet).
    const float track_y = rewind_rect.y0 + 10.5F + (15.0F * 2.15F);
    const float track_left_x = rewind_rect.x0 + 30.0F;
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = track_left_x;
    down.button.y = track_y;
    gui.backend->ProcessEvent(down);

    const RewindBarViewData suppressed = DrawRewindPass(gui, frame, bindings, false);
    CHECK(!suppressed.changed && suppressed.cursor == 10U);
    const RewindBarViewData dragged = DrawRewindPass(gui, frame, bindings, true);
    CHECK(dragged.changed && dragged.cursor < 5U);

    SDL_Event up{};
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.button = SDL_BUTTON_LEFT;
    up.button.x = track_left_x;
    up.button.y = track_y;
    gui.backend->ProcessEvent(up);
    gui.Begin({1280.0F, 720.0F});
    gui.End();

    // Mouse wheel steps cursor backward (wheel.y < 0) and forward (wheel.y > 0).
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.mouse_x = rewind_rect.x0 + 40.0F;
    wheel.wheel.mouse_y = rewind_rect.y0 + 10.0F;
    wheel.wheel.y = -1.0F;
    gui.backend->ProcessEvent(wheel);
    const RewindBarViewData back = DrawRewindPass(gui, frame, bindings, true);
    CHECK(back.changed && back.cursor == 9U);

    wheel.wheel.y = 1.0F;
    gui.backend->ProcessEvent(wheel);
    const RewindBarViewData fwd = DrawRewindPass(gui, frame, bindings, true);
    CHECK(fwd.changed && fwd.cursor == 11U);
}

void TestRewindUIScrubHUDAndRouting()
{
    Settings settings;
    settings.rewind_enabled = true;
    auto buffer = std::make_unique<core::RewindBuffer>();
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    OverlayState& ov = controller.State();

    const std::vector<std::uint8_t> snap(4096U, 0x3CU);
    CHECK(buffer->Push(180U, snap));
    CheckRewindMenuEntries(ov);
    CheckRewindBarRouting(ov, *buffer, snap);
    CheckRewindBarPointerInput();
    controller.Close();
}

struct FakePartyEditorRoster
{
    std::array<runtime::CharacterSnapshot, 2> chars{};
    std::uint32_t currency = 500U;
    int set_level_calls = 0;
    int reset_all_calls = 0;
    int reset_defaults_calls = 0;
    int reset_all_defaults_calls = 0;
    int reset_defaults_rc = 1;
    int last_set_level_idx = -1;
    int last_set_level_val = -1;
    int stash_calls = 0;
    int write_calls = 0;
};

FakePartyEditorRoster s_fake_party_roster{};

void SeedFakeHero()
{
    s_fake_party_roster.chars[0] = {
        .valid = true,
        .joined = true,
        .name = "Hero",
        .level = 16,
        .exp = 5505U,
        .hp = 82,
        .max_hp = 82,
        .ap = 56,
        .max_ap = 56,
        .base_hp = 82,
        .base_ap = 56,
        .base_power = 44,
        .base_defense = 39,
        .base_agility = 21,
        .base_intelligence = 54,
        .live_power = 50,
        .live_defense = 48,
        .live_agility = 16,
        .live_intelligence = 54,
        .mentor_id = -1,
        .skill_count = 2,
    };
}

void SeedFakeAlly()
{
    s_fake_party_roster.chars[1] = {
        .valid = true,
        .joined = true,
        .name = "Ally",
        .level = 15,
        .exp = 4373U,
        .hp = 84,
        .max_hp = 84,
        .ap = 40,
        .max_ap = 40,
        .base_hp = 84,
        .base_ap = 40,
        .base_power = 38,
        .base_defense = 30,
        .base_agility = 25,
        .base_intelligence = 45,
        .live_power = 42,
        .live_defense = 34,
        .live_agility = 23,
        .live_intelligence = 45,
        .mentor_id = 0,
        .skill_count = 0,
    };
}

runtime::CharacterSnapshot* FakeCharacter(int idx)
{
    return idx >= 0 && idx < 2 ? &s_fake_party_roster.chars[static_cast<std::size_t>(idx)]
                               : nullptr;
}

bool FakeReadCharacter(int idx, runtime::CharacterSnapshot& out)
{
    const runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return false;
    }
    out = *c;
    return out.valid;
}

bool FakeWriteCharacter(int idx, const runtime::CharacterEdit& edit)
{
    runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return false;
    }
    c->base_hp = edit.base_hp;
    c->base_ap = edit.base_ap;
    c->base_power = edit.base_power;
    c->base_defense = edit.base_defense;
    c->base_agility = edit.base_agility;
    c->base_intelligence = edit.base_intelligence;
    c->mentor_id = edit.mentor_id;
    c->mentor_level = edit.mentor_level;
    ++s_fake_party_roster.write_calls;
    return true;
}

bool FakeSetLevel(int idx, int level)
{
    runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return false;
    }
    c->level = level;
    ++s_fake_party_roster.set_level_calls;
    s_fake_party_roster.last_set_level_idx = idx;
    s_fake_party_roster.last_set_level_val = level;
    return true;
}

int FakeResetAll()
{
    for (auto& c : s_fake_party_roster.chars)
    {
        c.level = 1;
    }
    ++s_fake_party_roster.reset_all_calls;
    return static_cast<int>(s_fake_party_roster.chars.size());
}

int FakeStashSkills(int idx)
{
    runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return 0;
    }
    ++s_fake_party_roster.stash_calls;
    return std::exchange(c->skill_count, 0);
}

std::string_view FakeMentorName(int id)
{
    static constexpr std::array<std::string_view, 2> kMentors = {"Mentor A", "Mentor B"};
    return id >= 0 && std::cmp_less(id, kMentors.size()) ? kMentors[static_cast<std::size_t>(id)]
                                                         : std::string_view{};
}

int FakeResetDefaults(int idx)
{
    ++s_fake_party_roster.reset_defaults_calls;
    if (s_fake_party_roster.reset_defaults_rc < 0)
    {
        return -1;
    }
    if (runtime::CharacterSnapshot* c = FakeCharacter(idx); c != nullptr)
    {
        c->level = 1;
        c->skill_count = 0;
        return 1;
    }
    return 0;
}

int FakeResetAllDefaults()
{
    ++s_fake_party_roster.reset_all_defaults_calls;
    if (s_fake_party_roster.reset_defaults_rc < 0)
    {
        return -1;
    }
    return static_cast<int>(s_fake_party_roster.chars.size());
}

runtime::PartyEditor MakeFakePartyEditor()
{
    s_fake_party_roster = FakePartyEditorRoster{};
    SeedFakeHero();
    SeedFakeAlly();
    return {
        .character_count = []() { return 2; },
        .read_character = &FakeReadCharacter,
        .write_character = &FakeWriteCharacter,
        .set_character_level = &FakeSetLevel,
        .reset_all_to_level_1 = &FakeResetAll,
        .reset_character_to_defaults = &FakeResetDefaults,
        .reset_all_to_defaults = &FakeResetAllDefaults,
        .stash_character_skills = &FakeStashSkills,
        .mentor_count = []() { return 2; },
        .mentor_name = &FakeMentorName,
        .read_currency = []() { return s_fake_party_roster.currency; },
        .write_currency = [](std::uint32_t v) { s_fake_party_roster.currency = v; },
    };
}

const ui::Row* FindSubRowByLabel(const ui::Model& model, std::string_view label)
{
    const auto it =
        std::ranges::find_if(model.sub_rows, [&](const ui::Row& r) { return r.label == label; });
    return it == model.sub_rows.end() ? nullptr : &*it;
}

void CheckPartyLevelRows(const ui::Model& model)
{
    CHECK(FindSubRowByLabel(model, "Reset to Level 1") == nullptr);
    CHECK(FindSubRowByLabel(model, "Reset All Characters to Level 1") == nullptr);

    const ui::Row* stash_row = FindSubRowByLabel(model, "Move Skills to Skill Note");
    CHECK(stash_row != nullptr && stash_row->detail() == "2 equipped");
    stash_row->run();
    CHECK(s_fake_party_roster.stash_calls == 1 && s_fake_party_roster.chars[0].skill_count == 0);

    const ui::Row* reset_def_row = FindSubRowByLabel(model, "Reset to Defaults");
    CHECK(reset_def_row != nullptr && !reset_def_row->confirm.empty());
    s_fake_party_roster.reset_defaults_rc = -1;
    reset_def_row->run();
    s_fake_party_roster.reset_defaults_rc = 1;
    reset_def_row->run();
    CHECK(s_fake_party_roster.reset_defaults_calls == 2);
}

void CheckPartyStatRows(const ui::Model& model)
{
    const ui::Row* master_row = FindSubRowByLabel(model, "Current Master");
    CHECK(master_row != nullptr && master_row->options.size() == 3U && master_row->get() == 0);
    master_row->set(2);
    CHECK(s_fake_party_roster.chars[0].mentor_id == 1 && s_fake_party_roster.write_calls == 1);

    const ui::Row* power_row = FindSubRowByLabel(model, "Base Power");
    CHECK(power_row != nullptr && power_row->get() == 44);
    power_row->set(99);
    CHECK(s_fake_party_roster.chars[0].base_power == 99);

    const ui::Row* reset_all_def_row = FindSubRowByLabel(model, "Reset All Characters to Defaults");
    CHECK(reset_all_def_row != nullptr && !reset_all_def_row->confirm.empty());
    reset_all_def_row->run();
    CHECK(s_fake_party_roster.reset_all_defaults_calls == 1);
}

void CheckPartyEditorBack(OverlayState& ov)
{
    ui::Model model{};
    InitManualTabs(model);
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ov.menu.tab_id = "gameplay";
    RootPage(ov.menu);
    ui::detail::BuildMenuModel(ov, model);
    const auto pe_it = std::ranges::find(model[kTabGameplay].rows, "Party Editor", &ui::Row::label);
    CHECK(pe_it != model[kTabGameplay].rows.end());
    const int pe_idx = static_cast<int>(pe_it - model[kTabGameplay].rows.begin());
    SetTabFocus(ov.menu, kTabGameplay, pe_idx);
    pe_it->run();
    CHECK(OnPage(ov.menu, "gameplay.party_editor") && ov.menu.FocusIndex() == 0);
    ui::detail::BuildMenuModel(ov, model);
    ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Back), ui::Mouse{});
    CHECK(!ov.menu.HasSubPage() && TabFocus(ov.menu, kTabGameplay) == pe_idx);
    gui.End();
}

void CheckPartyEditorLayoutNoTruncate(const ui::Model& model, const ui::MenuState& menu)
{
    Gui gui;
    const ui::Vec2 size{1024.0F, 768.0F};
    gui.Begin(size);
    const auto frame = ui::MakeFrame(size, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame);
    const ui::Layout lay = ui::ComputeLayout(canvas, model, menu);
    CHECK(!lay.rows.empty() && lay.footer.y1 <= frame.Safe().y1);
    const ui::RowBox& char_box = lay.rows.front();
    const float inner_w = char_box.arrow_r.x0 - char_box.arrow_l.x1;
    CHECK(ui::FitUIText(canvas, "Garr (Lv.13)", lay.font, inner_w, ui::MakeNeutralTheme(), true) ==
          "Garr (Lv.13)");
    gui.End();
}

void CheckLevelLockAllSubView(OverlayState& ov, Settings& settings, ui::Model& model)
{
    const ui::Row* lock_sub = FindSubRowByLabel(model, "Per-Character Level Lock");
    CHECK(lock_sub != nullptr && lock_sub->kind == ui::Row::Kind::Link);
    lock_sub->run();
    ui::detail::BuildMenuModel(ov, model);
    CHECK(OnPage(ov.menu, "cheats.level_lock"));
    const ui::Row* lock_all_row = FindSubRowByLabel(model, "Level Lock (All)");
    CHECK(lock_all_row != nullptr && lock_all_row->get() == 0);
    lock_all_row->set(1);
    CHECK(settings.cheats.level_lock == 0xFF);
    lock_all_row->set(0);
    CHECK(settings.cheats.level_lock == 0);
    ov.menu.PopPage();
    ui::detail::BuildMenuModel(ov, model);
}

void TestPartyEditorSubView()
{
    runtime::Game game{};
    game.gameplay.party_editor = MakeFakePartyEditor();

    Settings settings{};
    OverlayState ov{};
    ov.cfg.game = &game;
    ov.cfg.settings = &settings;
    ui::detail::NavigateMenuPage(ov, "gameplay.cheats");

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CheckLevelLockAllSubView(ov, settings, model);
    CHECK(FindSubRowByLabel(model, "Party Editor") == nullptr);
    RootPage(ov.menu);
    ov.menu.tab_id = "gameplay";
    ui::detail::BuildMenuModel(ov, model);
    const auto pe_it = std::ranges::find(model[kTabGameplay].rows, "Party Editor", &ui::Row::label);
    CHECK(pe_it != model[kTabGameplay].rows.end() && pe_it->kind == ui::Row::Kind::Link);
    pe_it->run();
    CHECK(OnPage(ov.menu, "gameplay.party_editor"));

    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Party Editor");
    const ui::Row* lock_char_row = FindSubRowByLabel(model, "Lock Level (0 EXP)");
    CHECK(lock_char_row != nullptr && lock_char_row->get() == 0);
    lock_char_row->set(1);
    CHECK(settings.cheats.level_lock == 1);
    lock_char_row->set(0);
    CHECK(settings.cheats.level_lock == 0);

    CheckPartyLevelRows(model);
    CheckPartyStatRows(model);
    CheckPartyEditorLayoutNoTruncate(model, ov.menu);
    CheckPartyEditorBack(ov);
}

[[maybe_unused]] void CheckSaveGridErgonomics(const ui::Canvas& canvas, OverlayState& ov)
{
    constexpr int kActiveSlot = 2;
    constexpr int kFirstSlotIndex = 0;
    constexpr int kEmptySlotIndex = 1;
    constexpr int kLoadAction = 0;
    constexpr int kSaveAction = 1;
    constexpr std::int64_t kSampleTimestampSec = 1000;

    // 1. Save States grid: empty slot load is a safe no-op; occupied slot Save opens overwrite
    // confirmation; active quick slot is marked.
    ov.active_slot = kActiveSlot;
    ov.slots[kFirstSlotIndex].summary.occupied = true;
    ov.slots[kFirstSlotIndex].summary.timestamp_sec = kSampleTimestampSec;
    ov.slots[kEmptySlotIndex].summary.occupied = false;
    ui::detail::NavigateMenuPage(ov, "play.save_states");
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!model.grid.cards[kFirstSlotIndex].active && model.grid.cards[kEmptySlotIndex].active);
    int ran_slot = 0;
    int ran_action = -1;
    model.grid.run = [&](int s, int a)
    {
        ran_slot = s;
        ran_action = a;
    };
    SetFocus(ov.menu, kEmptySlotIndex);
    ov.menu.grid_action = kLoadAction;
    CHECK(ui::Update(canvas, model, ov.menu, kOk, {}) == ui::Result::None);
    CHECK(ran_slot == 0 && !ov.menu.dialog);
    // Secondary (West, the Delete key) removes, never saves; Search saves after confirming.
    SetFocus(ov.menu, kFirstSlotIndex);
    CHECK(ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Secondary), {}) ==
          ui::Result::None);
    CHECK(ov.menu.dialog && ov.menu.dialog_text.find("Delete") != std::string::npos);
    CHECK(ui::Update(canvas, model, ov.menu, kBack, {}) != ui::Result::Changed);
    CHECK(ran_slot == 0 && !ov.menu.dialog);
    CHECK(ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Search), {}) == ui::Result::None);
    CHECK(ov.menu.dialog && ov.menu.dialog_text.find("Overwrite") != std::string::npos);
    CHECK(ui::Update(canvas, model, ov.menu, kR, {}) == ui::Result::None);
    CHECK(ui::Update(canvas, model, ov.menu, kOk, {}) == ui::Result::Changed);
    CHECK(ran_slot == kFirstSlotIndex && ran_action == kSaveAction && !ov.menu.dialog);
}

void CheckBindingsErgonomics(const ui::Canvas& canvas, OverlayState& ov)
{
    constexpr int kFirstBindingRow = 1;

    // 2. Bindings subview: grouped headers + Secondary unbinds.
    ui::detail::NavigateMenuPage(ov, "controls.keyboard");
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_rows.front().kind == ui::Row::Kind::Header &&
          model.sub_rows.front().label == "PS1 Controller");
    CHECK(std::ranges::any_of(
        model.sub_rows, [](const ui::Row& r)
        { return r.kind == ui::Row::Kind::Header && r.label == "Overlay & Shortcuts"; }));
    constexpr auto kFirstPadActionIndex = static_cast<std::size_t>(InputAction::Up);
    SetFocus(ov.menu, kFirstBindingRow);
    CHECK(!ov.bindings.keys[kFirstPadActionIndex].empty());
    CHECK(ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Secondary), {}) ==
          ui::Result::Changed);
    CHECK(ov.bindings.keys[kFirstPadActionIndex].empty());

    ui::detail::NavigateMenuPage(ov, "controls.gamepad");
    ui::Model pad_model;
    InitManualTabs(pad_model);
    ui::detail::BuildMenuModel(ov, pad_model);
    const auto up_row = std::ranges::find_if(pad_model.sub_rows, [](const ui::Row& r)
                                             { return r.id == "binding:pad:up"; });
    CHECK(up_row != pad_model.sub_rows.end() && up_row->detail);
    if (up_row != pad_model.sub_rows.end() && up_row->detail)
    {
        const std::string value = up_row->detail();
        CHECK(value.find(ui::PadChip(ov.pad_device, PadToken::DpadUp).text) != std::string::npos);
        CHECK(value.find(ui::PadChip(ov.pad_device, PadToken::LeftStickUp).text) !=
              std::string::npos);
        CHECK(value.find("dpad_up") == std::string::npos);
    }
}

void TestGamerOverlayErgonomics()
{
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));

    Settings settings;
    OverlayState ov;
    ov.cfg.settings = &settings;
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;

    if constexpr (runtime::kSaveStatesEnabled)
    {
        CheckSaveGridErgonomics(canvas, ov);
    }
    CheckBindingsErgonomics(canvas, ov);

    if constexpr (runtime::kSaveStatesEnabled)
    {
        constexpr int kPlayTabIndex = kTabPlay;
        settings.rewind_enabled = false;
        ui::detail::OpenMenuOnTab(ov, "play");
        FocusRowByPad(canvas, ov, kPlayTabIndex, "Rewind Timeline");
        StepMenuPad(canvas, ov, kOk);
        CHECK(ov.mode == OverlayMode::MainMenu && ov.menu.dialog);
        StepMenuPad(canvas, ov, kR);
        StepMenuPad(canvas, ov, kOk);
        CHECK(settings.rewind_enabled && !ov.menu.dialog);
    }

    // 4. Radial-assignable Soft Reset & Return to Title open safe confirmation dialogs.
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::PromptReturnToTitle);
    CHECK(ov.mode == OverlayMode::MainMenu && ov.menu.dialog &&
          ov.menu.dialog_text.find("title") != std::string::npos);
    ui::detail::CloseAllMenus(ov);
    gui.End();
}

void TestRebindKeys()
{
    const auto press =
        [](SDL_Scancode scancode, SDL_Keymod mod = SDL_KMOD_NONE, bool repeat = false)
    {
        SDL_KeyboardEvent key{};
        key.scancode = scancode;
        key.mod = mod;
        key.repeat = repeat;
        return ui::detail::ToRebindKey(key);
    };
    const auto index = static_cast<std::size_t>(InputAction::Count) - 1;
    Keybindings bindings;
    RebindState rebind;
    rebind.Begin(static_cast<InputAction>(index), false);
    CHECK(!rebind.HandleKeyDown(press(SDL_SCANCODE_A, SDL_KMOD_NONE, true), bindings));
    CHECK(!rebind.HandleKeyDown(press(SDL_SCANCODE_LCTRL, SDL_KMOD_LCTRL), bindings));
    CHECK(rebind.active);
    CHECK(rebind.HandleKeyDown(press(SDL_SCANCODE_A, SDL_KMOD_LCTRL), bindings));
    CHECK(bindings.keys[index] == std::vector<std::string>{"Ctrl+A"});
    CHECK(!rebind.active);
    rebind.Begin(static_cast<InputAction>(index), false);
    CHECK(!rebind.HandleKeyDown(press(SDL_SCANCODE_ESCAPE), bindings));
    CHECK(!rebind.active);
    CHECK(bindings.keys[index] == std::vector<std::string>{"Ctrl+A"});
    rebind.Begin(static_cast<InputAction>(index), false);
    CHECK(rebind.HandleKeyDown(press(SDL_SCANCODE_BACKSPACE), bindings));
    CHECK(bindings.keys[index].empty());
}

void TestPrintableAsciiFallbackAndTabularDigits()
{
    Gui gui;
    gui.Begin({1280.0F, 720.0F});
    const ui::Canvas c(gui.backend.get(), ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    ui::UITheme th = ui::MakeNeutralTheme();
    th.game_skin = true;
    th.game_style = true;
    th.skin_tex = 1U;
    th.window_frame.tl = {0.0F, 0.0F, 0.1F, 0.1F, 16, 16};
    for (std::size_t i = 0U; i < runtime::kSkinAsciiCount; ++i)
    {
        const char ch = static_cast<char>(runtime::kSkinAsciiStart + i);
        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))
        {
            th.font_ascii[i].uv = {0.0F, 0.0F, 0.1F, 0.1F, 16, 24};
            th.font_ascii[i].advance = (ch >= '0' && ch <= '9') ? 7U : 6U;
            th.font_ascii[i].ink_w = 5U;
        }
    }
    CHECK(th.HasGameFont());
    CHECK(!th.font_ascii[static_cast<std::size_t>('~') - runtime::kSkinAsciiStart].Valid());
    for (int code = 0x20; code <= 0x7E; ++code)
    {
        const char buf[2] = {static_cast<char>(code), '\0'};
        CHECK(ui::MeasureUIText(c, buf, 12.0F, th).x > 0.0F);
    }
    const float w1 = ui::MeasureUIText(c, "111.1 fps", 12.0F, th).x;
    const float w8 = ui::MeasureUIText(c, "888.8 fps", 12.0F, th).x;
    CHECK(std::fabs(w1 - w8) < 0.01F);
    CHECK(ui::MeasureUIText(c, "~170 MB", 12.0F, th).x >
          ui::MeasureUIText(c, "170 MB", 12.0F, th).x);
    gui.End();
}

ui::Rect ProbeHUDRect(ui::Backend* backend, const ui::UIFrame& frame, const RuntimeMetrics& m,
                      const Keybindings& bindings, int corner, const ui::UITheme& th)
{
    backend->BeginFrame(frame.size);
    ui::Probe probe;
    const ui::Canvas c(backend, frame, &probe);
    HUDScene scene;
    scene.metrics = &m;
    scene.level = 2;
    scene.corner = corner;
    scene.bindings = &bindings;
    scene.ui_theme = &th;
    DrawHUDScene(c, scene);
    backend->EndFrame();
    const auto it = std::ranges::find(probe.items, "hud", &ui::ProbeItem::name);
    CHECK(it != probe.items.end());
    if (it == probe.items.end())
    {
        return {};
    }
    CHECK(it->rect.Inside(frame.Safe()));
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Label || item.kind == ui::ProbeKind::Value)
        {
            CHECK(item.rect.Inside(it->rect));
        }
    }
    return it->rect;
}

void TestHUDDetailedBoundsAndTabularStability()
{
    Gui gui;
    const Keybindings bindings = DefaultKeybindings();
    const ui::UITheme th = ui::MakeNeutralTheme();
    RuntimeMetrics m;
    m.summary.display_fps = 111.1F;
    m.summary.avg_ms = 9.0F;
    m.summary.one_pct_low_fps = 101.2F;
    m.summary.sim_avg_ms = 1.8F;
    m.summary.gpu_avg_ms = 0.2F;
    m.cpu_valid = true;
    m.process_cpu_pct = 26.0F;
    m.ram_used_mb = 312.0F;
    m.vram_used_mb = 170.0F;
    m.audio.total_latency_ms = 35.0F;
    m.audio.underruns = 2U;
    constexpr std::array<ui::Vec2, 4> kSizes = {
        ui::Vec2{960.0F, 720.0F},
        ui::Vec2{1280.0F, 720.0F},
        ui::Vec2{2560.0F, 1080.0F},
        ui::Vec2{3440.0F, 1440.0F},
    };
    for (const ui::Vec2 sz : kSizes)
    {
        const ui::UIFrame fr = ui::MakeFrame(sz, 1.0F, {0.0F, 0.0F, sz.x, sz.y});
        for (int corner = 0; corner < 4; ++corner)
        {
            const ui::Rect r1 = ProbeHUDRect(gui.backend.get(), fr, m, bindings, corner, th);
            RuntimeMetrics m2 = m;
            m2.summary.display_fps = 888.8F;
            const ui::Rect r2 = ProbeHUDRect(gui.backend.get(), fr, m2, bindings, corner, th);
            CHECK(std::fabs(r1.W() - r2.W()) < 0.01F);
        }
    }
}

void RunHUDAndFontTests()
{
    TestPrintableAsciiFallbackAndTabularDigits();
    TestHUDDetailedBoundsAndTabularStability();
}

ui::MenuContext MakeTestMenuContext(OverlayState& ov, Settings& settings)
{
    ui::MenuContext ctx;
    ctx.settings = &settings;
    ctx.localization = &ov.localization;
    ctx.choices = &ov.dynamic_choices;
    ctx.overlay = &ov;
    ctx.conditions.vanilla = ov.cfg.vanilla;
    ctx.conditions.assists_locked = ui::detail::AssistsLocked(ov);
    ctx.conditions.developer = settings.developer_mode;
    ctx.conditions.save_states = runtime::kSaveStatesEnabled;
    ctx.conditions.mods_manageable = ui::detail::CanManageMods(ov);
    ctx.conditions.mod_store = (ov.cfg.mod_store_refresh || ov.cfg.mod_store_refresh_async) &&
                               (ov.cfg.mod_store_install || ov.cfg.mod_store_install_async);
    ctx.conditions.party_editor = ui::detail::HasPartyEditor(ov);
    ctx.conditions.language = !ov.cfg.vanilla && !ov.cfg.languages.empty() &&
                              ov.cfg.language_index && ov.cfg.select_language;
    ctx.conditions.open_card_save = static_cast<bool>(ov.cfg.open_card_save);
    ctx.expander_open = [](std::string_view, bool) { return true; };
    ctx.expander_toggle = [](std::string_view, bool) {};
    ctx.advanced_open = true;
    ctx.toggle_advanced = [] {};
    ctx.set_modified_only = [](bool) {};
    return ctx;
}

void RegisterFoundationPages(ui::PageRegistry& registry)
{
    registry.AddTab(ui::TabSpec{.id = "zeta", .title = "Zeta", .root_page = "zeta", .order = 20});
    registry.AddTab(
        ui::TabSpec{.id = "alpha", .title = "Alpha", .root_page = "alpha", .order = 10});
    registry.AddTab(ui::TabSpec{.id = "hidden",
                                .title = "Hidden",
                                .root_page = "hidden",
                                .order = 5,
                                .visible = [](const ui::MenuContext&) { return false; }});
    registry.AddPage(ui::PageSpec{
        .id = "alpha",
        .tab_id = "alpha",
        .title = "Alpha Root",
        .order = 0,
    });
    registry.AddPage(ui::PageSpec{
        .id = "alpha.child",
        .tab_id = "alpha",
        .parent_id = "alpha",
        .title = "Child Page",
        .order = 10,
        .build =
            [](ui::PageBuilder& builder, ui::MenuContext&)
        {
            builder.Header("Child", "child-header");
            builder.Action("Child Action", [] {});
        },
    });
    registry.AddPage(ui::PageSpec{
        .id = "alpha.hidden",
        .tab_id = "alpha",
        .parent_id = "alpha",
        .title = "Hidden Child",
        .order = 20,
        .visible = [](const ui::MenuContext&) { return false; },
    });
    registry.AddPage(ui::PageSpec{
        .id = "alpha.visible",
        .tab_id = "alpha",
        .parent_id = "alpha",
        .title = "Visible Child",
        .order = 30,
        .build =
            [](ui::PageBuilder& builder, ui::MenuContext&)
        {
            builder.Header("Visible", "visible-header");
            builder.Action("Visible Action", [] {});
        },
    });
    registry.AddPage(ui::PageSpec{.id = "zeta", .tab_id = "zeta", .title = "Zeta Root"});
}

void CheckFoundationTabAndPageOrder(const ui::PageRegistry& registry,
                                    const ui::MenuContext& context)
{
    const std::vector<const ui::TabSpec*> tabs = registry.Tabs(context);
    CHECK(tabs.size() == 2U && tabs[0]->id == "alpha" && tabs[1]->id == "zeta");
    const std::vector<const ui::PageSpec*> pages = registry.Pages(context);
    int alpha_index = -1;
    int child_index = -1;
    int hidden_index = -1;
    for (std::size_t i = 0; i < pages.size(); ++i)
    {
        if (pages[i]->id == "alpha")
        {
            alpha_index = static_cast<int>(i);
        }
        if (pages[i]->id == "alpha.child")
        {
            child_index = static_cast<int>(i);
        }
        if (pages[i]->id == "alpha.hidden")
        {
            hidden_index = static_cast<int>(i);
        }
    }
    CHECK(alpha_index >= 0 && child_index > alpha_index && hidden_index < 0);
}

ui::Contribution MakeFoundationContribution(std::string id, int order, const char* label)
{
    ui::Contribution contribution;
    contribution.id = std::move(id);
    contribution.page_id = "alpha.child";
    contribution.order = order;
    const std::string text = label;
    contribution.build = [text](ui::PageBuilder& builder, ui::MenuContext&)
    { builder.Action(text, [] {}); };
    return contribution;
}

void RegisterFoundationContributions(ui::PageRegistry& registry)
{
    ui::Contribution hidden;
    hidden.id = "hidden";
    hidden.page_id = "alpha.child";
    hidden.order = 1;
    hidden.visible = [](const ui::MenuContext&) { return false; };
    hidden.build = [](ui::PageBuilder& builder, ui::MenuContext&)
    { builder.Action("Never", [] {}); };
    registry.Contribute(MakeFoundationContribution("late", 20, "Late"));
    registry.Contribute(MakeFoundationContribution("b", 10, "Early B"));
    registry.Contribute(MakeFoundationContribution("a", 10, "Early A"));
    registry.Contribute(std::move(hidden));
}

void TestPageRegistryFoundation()
{
    ui::MenuContext context;
    Settings settings{};
    context.settings = &settings;
    ui::PageRegistry registry;
    RegisterFoundationPages(registry);
    CheckFoundationTabAndPageOrder(registry, context);
    RegisterFoundationContributions(registry);
    const ui::BuiltPage built = registry.BuildPage("alpha.child", context);
    std::vector<std::string> labels;
    labels.reserve(built.rows.size());
    for (const ui::Row& row : built.rows)
    {
        labels.push_back(row.label);
    }
    const std::vector<std::string> expected = {"Child", "Child Action", "Early A", "Early B",
                                               "Late"};
    CHECK(labels == expected);
    CHECK(registry.ParentChain("alpha.child") ==
          std::vector<std::string>({"alpha", "alpha.child"}));
    CHECK(registry.Breadcrumb("alpha.child", context, true) == "Alpha > Child Page");
    CHECK(registry.FindPage("alpha.hidden") != nullptr);
    CHECK(!registry.IsPageVisible(*registry.FindPage("alpha.hidden"), context));
}

void CheckRegistryTabsAndSystemPages(const ui::PageRegistry& registry)
{
    CHECK(registry.TabCount() == 6U);
    CHECK(registry.FindTab("play") != nullptr && registry.FindTab("gameplay") != nullptr &&
          registry.FindTab("display") != nullptr && registry.FindTab("audio") != nullptr &&
          registry.FindTab("controls") != nullptr && registry.FindTab("system") != nullptr);
    CHECK(registry.FindPage("system.accessibility") != nullptr &&
          registry.FindPage("system.updates") != nullptr &&
          registry.FindPage("system.mods") != nullptr &&
          registry.FindPage("system.mod_store") != nullptr &&
          registry.FindPage("system.languages") != nullptr &&
          registry.FindPage("system.guides") != nullptr &&
          registry.FindPage("system.diagnostics") != nullptr &&
          registry.FindPage("system.developer") != nullptr);
}

std::set<std::string> CollectRenderedSettingIds(const ui::PageRegistry& registry,
                                                const ui::MenuContext& ctx)
{
    std::set<std::string> built_setting_ids;
    for (const ui::PageSpec* page : registry.Pages(ctx))
    {
        ui::MenuContext page_ctx = ctx;
        page_ctx.page_id = page->id;
        const ui::BuiltPage built = registry.BuildPage(page->id, page_ctx);
        for (const ui::Row& row : built.rows)
        {
            if (!row.setting_id.empty())
            {
                CHECK_MSG(built_setting_ids.insert(std::string(row.setting_id)).second,
                          "setting rendered on more than one page: " + std::string(row.setting_id));
            }
        }
    }
    return built_setting_ids;
}

void CheckSettingMetadataForAll(const ui::PageRegistry& registry)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        const SettingMetadata* meta = FindSettingMetadata(spec.id);
        CHECK_MSG(meta != nullptr, "missing UI metadata for " + std::string(spec.id));
        CHECK_MSG(!spec.menu_group.empty(), "missing menu group for " + std::string(spec.id));
        CHECK_MSG(meta != nullptr && registry.FindPage(meta->group) != nullptr,
                  "orphan setting group for " + std::string(spec.id));
        CHECK_MSG((meta != nullptr && !meta->synonyms.empty()) || spec.type == SettingType::Bool ||
                      spec.visible_when == "never",
                  "missing search synonyms for " + std::string(spec.id));
    }
}

std::set<std::string> CollectExpectedVisibleSettingIds(const ui::MenuContext& ctx,
                                                       const Settings& settings)
{
    std::set<std::string> expected;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.visible_when == "never" ||
            !EvaluateSettingCondition(spec.visible_when, ctx.conditions) ||
            (ctx.conditions.vanilla && spec.vanilla_off) ||
            (spec.cheat && ctx.conditions.assists_locked) ||
            (spec.id == "video.texture_policy" && settings.texture_scale == 0) ||
            !ui::HasRealChoice(spec, settings, ctx.choices))
        {
            continue;
        }
        expected.insert(std::string(spec.id));
    }
    return expected;
}

void CheckAccessibilityPresetSpecs()
{
    for (const SettingPreset& preset : AccessibilityPresets())
    {
        CHECK(!preset.id.empty() && !preset.label.empty() && !preset.overrides.empty());
        for (const SettingPresetOverride& override_value : preset.overrides)
        {
            CHECK_MSG(FindSetting(override_value.setting_id) != nullptr,
                      "preset references unknown setting");
        }
    }
}

void CheckSettingBadgeFlags()
{
    const std::pair<const char*, const char*> badge_cases[] = {
        {"qol.intro_fade", "Requires Restart"},
        {"video.aa_mode", "Advanced"},
        {"video.weather", "Experimental"},
    };
    for (const auto& [id, badge] : badge_cases)
    {
        const SettingSpec* spec = FindSetting(id);
        CHECK(spec != nullptr);
        if (spec != nullptr)
        {
            const auto badges = ui::SettingBadges(*spec, false);
            CHECK(std::ranges::find(badges, badge) != badges.end());
        }
    }
    // Redundant "Cheat" badge is omitted inside cheats.* pages when assists are unlocked,
    // while "Hardcore Locked" still displays when locked.
    if (const SettingSpec* cheat_spec = FindSetting("cheats.no_random_encounters");
        cheat_spec != nullptr)
    {
        const auto unlocked = ui::SettingBadges(*cheat_spec, false);
        CHECK(std::ranges::find(unlocked, "Cheat") == unlocked.end());
        const auto locked = ui::SettingBadges(*cheat_spec, true);
        CHECK(std::ranges::find(locked, "Hardcore Locked") != locked.end());
    }
    const SettingSpec* cheat_spec = FindSetting("cheats.no_random_encounters");
    if (cheat_spec != nullptr)
    {
        const auto locked_badges = ui::SettingBadges(*cheat_spec, true);
        CHECK(std::ranges::find(locked_badges, "Hardcore Locked") != locked_badges.end());
    }
}

void CheckConditionAndPresetEvaluation()
{
    runtime::SettingConditionContext cond;
    cond.vanilla = true;
    cond.developer = true;
    CHECK(!EvaluateSettingCondition("!vanilla", cond));
    CHECK(EvaluateSettingCondition("developer", cond));
    CHECK(!EvaluateSettingCondition("!vanilla, developer", cond));
    CHECK(EvaluateSettingCondition("vanilla,developer", cond));
    const std::span<const SettingPreset> presets = AccessibilityPresets();
    CHECK(!presets.empty() && presets[0].id == "vision");
    Settings preset_settings{};
    ui::ApplySettingPreset(presets[0], preset_settings);
    CHECK(preset_settings.flash_reduction && preset_settings.hud_opacity == 80);
}

void CheckLockedSettingRow(std::string_view setting_id, const ui::MenuContext& locked_ctx)
{
    const SettingSpec* spec = FindSetting(setting_id);
    CHECK(spec != nullptr);
    if (spec == nullptr)
    {
        return;
    }
    CHECK_MSG(!spec->cheat && spec->visible_when != "never",
              "cheat row visible while locked: " + std::string(setting_id));
    if ((locked_ctx.conditions.vanilla && spec->vanilla_off) ||
        !EvaluateSettingCondition(spec->visible_when, locked_ctx.conditions))
    {
        CHECK_MSG(false, "hidden row visible while vanilla: " + std::string(setting_id));
    }
}

void CheckLockedCheatVisibility()
{
    Settings locked_settings{};
    OverlayState locked_ov;
    locked_ov.cfg.settings = &locked_settings;
    locked_ov.cfg.vanilla = true;
    ui::MenuContext locked_ctx = MakeTestMenuContext(locked_ov, locked_settings);
    ui::PageRegistry locked_registry = ui::detail::BuildOverlayPageRegistry(locked_ov, locked_ctx);
    for (const ui::PageSpec* page : locked_registry.Pages(locked_ctx))
    {
        const ui::BuiltPage built = locked_registry.BuildPage(page->id, locked_ctx);
        for (const ui::Row& row : built.rows)
        {
            if (!row.setting_id.empty())
            {
                CheckLockedSettingRow(row.setting_id, locked_ctx);
            }
        }
    }
}

void TestSettingsSchemaCoverageAndDynamicVisibility()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayState ov;
    ov.cfg.settings = &settings;
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    ctx.conditions.developer = true;
    ctx.conditions.save_states = true;
    ctx.conditions.language = true;
    ui::PageRegistry registry = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    CheckRegistryTabsAndSystemPages(registry);
    const std::set<std::string> built_setting_ids = CollectRenderedSettingIds(registry, ctx);
    CheckSettingMetadataForAll(registry);
    const std::set<std::string> expected = CollectExpectedVisibleSettingIds(ctx, settings);
    for (const std::string& id : expected)
    {
        CHECK_MSG(built_setting_ids.contains(id), "visible setting not rendered: " + id);
    }
    CheckAccessibilityPresetSpecs();
    CheckSettingBadgeFlags();
    CheckConditionAndPresetEvaluation();
    CheckLockedCheatVisibility();
}

void CheckRegistrySearchQueries(const ui::PageRegistry& registry, const ui::MenuContext& ctx)
{
    const std::vector<ui::SearchHit> output_hits = registry.Search("output filter", ctx);
    CHECK(!output_hits.empty());
    if (!output_hits.empty())
    {
        CHECK(output_hits.front().title == "Output Filter" &&
              output_hits.front().page_id == "display.filters" &&
              output_hits.front().row_id == "video.present_shader" &&
              output_hits.front().path.find("Screen Filters") != std::string::npos);
    }
    const std::vector<ui::SearchHit> synonym_hits = registry.Search("photosensitivity", ctx);
    CHECK(std::ranges::any_of(synonym_hits, [](const ui::SearchHit& hit)
                              { return hit.row_id == "video.flash_reduction"; }));
    const std::vector<ui::SearchHit> id_hits = registry.Search("video.present_shader", ctx);
    CHECK(std::ranges::any_of(id_hits, [](const ui::SearchHit& hit)
                              { return hit.row_id == "video.present_shader"; }));
    const std::vector<ui::SearchHit> title_hits = registry.Search("Accessibility Presets", ctx);
    CHECK(std::ranges::any_of(title_hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "system.accessibility"; }));
    const std::vector<ui::SearchHit> page_hits = registry.Search("Guides Pocket Guide", ctx);
    CHECK(std::ranges::any_of(page_hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "system.guides"; }));
}

void CheckModSearchHit()
{
    OverlayState mod_ov;
    Settings mod_settings{};
    mod_ov.cfg.settings = &mod_settings;
    mod_ov.cfg.mod_count = [] { return std::size_t{1}; };
    mod_ov.cfg.mod_name = [](std::size_t) { return std::string("Test Mod"); };
    mod_ov.cfg.mod_help = [](std::size_t) { return std::string("Changes speed settings."); };
    mod_ov.cfg.mod_enabled = [](std::size_t) { return true; };
    mod_ov.cfg.toggle_mod = [](std::size_t) { return true; };
    ui::MenuContext mod_ctx = MakeTestMenuContext(mod_ov, mod_settings);
    ui::PageRegistry mod_registry = ui::detail::BuildOverlayPageRegistry(mod_ov, mod_ctx);
    const std::vector<ui::SearchHit> mod_hits = mod_registry.Search("Changes speed", mod_ctx);
    CHECK(std::ranges::any_of(mod_hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "system.mods" && hit.title == "Test Mod"; }));
}

void CheckSearchNavigation(OverlayController& controller, Settings& settings)
{
    OverlayConfig config;
    config.settings = &settings;
    config.offscreen = true;
    controller.Install(config);
    OverlayState& menu_ov = controller.State();
    ui::detail::OpenMenuOnTab(menu_ov, "play");
    ui::Model model;
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.CurrentPageID() == "play");
    model.open_search();
    CHECK(menu_ov.menu.CurrentPageID() == "ui.search");
    menu_ov.menu.SearchQuery() = "Output Filter";
    menu_ov.menu.search_typing = false;
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(model.page_layout == ui::PageLayoutKind::Search);
    const int result_index = 2;
    CHECK(model.sub_rows.size() > static_cast<std::size_t>(result_index));
    if (model.sub_rows.size() > static_cast<std::size_t>(result_index))
    {
        const ui::Row& result = model.sub_rows[static_cast<std::size_t>(result_index)];
        CHECK(result.label == "Output Filter" && result.link_page == "display.filters");
        result.run();
    }
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.CurrentPageID() == "display.filters" && menu_ov.menu.HasSubPage());
    CHECK(menu_ov.menu.CurrentFrame().focus_key == "video.present_shader");
    CHECK(!model.sub_rows.empty() &&
          model.sub_rows[static_cast<std::size_t>(menu_ov.menu.FocusIndex())].setting_id ==
              "video.present_shader");
}

void CheckMemoryCardFocusPersistence(OverlayState& menu_ov)
{
    ui::Model model;
    ui::detail::OpenMenuOnTab(menu_ov, "play");
    ui::detail::NavigateMenuPage(menu_ov, "play.memory_cards");
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.CurrentPageID() == "play.memory_cards");
    menu_ov.menu.CurrentFrame().focus_index = 1;
    menu_ov.menu.CurrentFrame().focus_key = "memcard.slot2";
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.FocusIndex() == 1);
    CHECK(menu_ov.menu.CurrentFrame().focus_key == "memcard.slot2");
    ui::detail::NavigateMenuPage(menu_ov, "play");
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(!menu_ov.menu.HasSubPage() && menu_ov.menu.CurrentPageID() == "play");
}

void CheckModifiedOnlyFilterAndReset()
{
    Settings modified{};
    modified.present_shader = 4;
    OverlayState modified_ov;
    modified_ov.cfg.settings = &modified;
    modified_ov.menu.modified_only = true;
    ui::detail::NavigateMenuPage(modified_ov, "display.filters");
    ui::Model model;
    ui::detail::BuildMenuModel(modified_ov, model);
    CHECK(std::ranges::any_of(model.sub_rows, [](const ui::Row& row)
                              { return row.setting_id == "video.present_shader"; }));
    CHECK(std::ranges::none_of(model.sub_rows, [](const ui::Row& row)
                               { return row.setting_id == "video.post_aa"; }));
    modified.flash_reduction = true;
    modified.fullscreen = true;
    ui::detail::ResetSettingsGroup(modified_ov, "display", "display reset");
    CHECK(!modified.flash_reduction && !modified.fullscreen && modified.present_shader == 1);
}

void TestGlobalSearchAndNavigation()
{
    Settings settings{};
    OverlayState ov;
    ov.cfg.settings = &settings;
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    ctx.conditions.developer = true;
    ui::PageRegistry registry = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    CheckRegistrySearchQueries(registry, ctx);
    CheckModSearchHit();
    OverlayController controller;
    CheckSearchNavigation(controller, settings);
    CheckMemoryCardFocusPersistence(controller.State());
    controller.Close();
    CheckModifiedOnlyFilterAndReset();
}

void DrawSharedComponentCards(const ui::Canvas& canvas, const ui::UITheme& ui_theme,
                              ui::Probe& probe)
{
    ui::DrawGridCardComponent(canvas,
                              ui::GridCardSpec{
                                  .card = {20.0F, 60.0F, 260.0F, 220.0F},
                                  .title = "Slot 1",
                                  .subtitle = "2026-01-01 12:00",
                                  .badge = "Active",
                                  .font = 16.0F,
                                  .occupied = true,
                                  .focused = true,
                                  .note_probe = true,
                              },
                              ui_theme);
    ui::DrawEmptyState(canvas,
                       {.area = {300.0F, 60.0F, 620.0F, 220.0F},
                        .title = "No mods installed",
                        .help = "Place .pk4 files in the mods folder.",
                        .font = 16.0F},
                       ui_theme);
    ui::DrawProgressBar(canvas,
                        {.bar = {20.0F, 250.0F, 420.0F, 274.0F},
                         .label = "Downloading 50%",
                         .fraction = 0.5F,
                         .probe_name = "progress"},
                        ui_theme);
    (void)probe;
}

void DrawSharedComponentPanels(const ui::Canvas& canvas, const ui::UITheme& ui_theme)
{
    ui::DrawDropZone(canvas,
                     {.zone = {20.0F, 290.0F, 420.0F, 430.0F},
                      .title = "Drop your disc here",
                      .hint = "Choose a .cue, .bin, .iso, or folder",
                      .drag_over = true,
                      .probe_name = "dropzone"},
                     ui_theme);
    ui::DrawSetupCard(canvas,
                      {.panel = {450.0F, 290.0F, 800.0F, 430.0F},
                       .title = "First-run Setup",
                       .body = "Choose a disc image to begin.",
                       .focused = true,
                       .probe_name = "setup-card"},
                      ui_theme);
    ui::DrawReaderPanel(canvas,
                        {.panel = {20.0F, 460.0F, 800.0F, 700.0F},
                         .sidebar = {32.0F, 500.0F, 232.0F, 688.0F},
                         .content = {244.0F, 500.0F, 788.0F, 688.0F},
                         .title = "Pocket Guide",
                         .breadcrumb = "Codex > Controls",
                         .probe_name = "reader-panel"},
                        ui_theme);
}

bool ProbeHasName(const ui::Probe& probe, std::string_view name)
{
    return std::ranges::any_of(probe.items,
                               [name](const ui::ProbeItem& item) { return item.name == name; });
}

void TestSharedComponentScaffolding()
{
    Gui gui;
    constexpr ui::Vec2 kSize{1280.0F, 720.0F};
    gui.Begin(kSize);
    const ui::UIFrame frame = ui::MakeFrame(kSize, 1.0F, {});
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    const std::array<std::string, 2> badges = {"Cheat", "Requires Restart"};
    CHECK(ui::MeasureBadgeList(canvas, badges, 12.0F) > 0.0F);
    ui::DrawBadgeList(canvas, {.pos = {20.0F, 20.0F}, .labels = badges, .font = 12.0F}, ui_theme);
    DrawSharedComponentCards(canvas, ui_theme, probe);
    DrawSharedComponentPanels(canvas, ui_theme);
    gui.End();
    CHECK(!gui.backend->CaptureDrawData().cmds.empty());
    CHECK(ProbeHasName(probe, "progress"));
    CHECK(ProbeHasName(probe, "dropzone"));
    CHECK(ProbeHasName(probe, "setup-card"));
    CHECK(ProbeHasName(probe, "reader-panel"));
    CHECK(ProbeHasName(probe, "No mods installed"));
}

constexpr std::array<std::string_view, 20> kLayoutProbePages = {
    "play",
    "play.memory_cards",
    "gameplay.speed",
    "gameplay.fixes",
    "gameplay.qol",
    "gameplay.cheats",
    "cheats.battle",
    "display.rendering",
    "display.filters",
    "display.color",
    "display.hud",
    "display.atmosphere",
    "audio",
    "controls",
    "controls.prompts",
    "system",
    "system.accessibility",
    "system.updates",
    "system.guides",
    "system.diagnostics",
};

void CheckLayoutProbeForSize(Gui& gui, OverlayState& ov, const char* name, ui::Vec2 size)
{
    gui.Begin(size);
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    for (const std::string_view page : kLayoutProbePages)
    {
        ui::detail::OpenMenuOnTab(ov, "play");
        ui::detail::NavigateMenuPage(ov, page);
        ov.menu.expanders[std::string(page) + ":advanced"] = true;
        ui::Model model;
        ui::detail::BuildMenuModel(ov, model);
        ov.menu_alpha = 1.0F;
        gui.backend->BeginFrame(size);
        ui::Probe probe;
        const ui::Canvas canvas(gui.backend.get(), frame, &probe);
        ui::Draw(canvas, model, ov.menu, ui::Device::PlayStation, DefaultKeybindings(), 1.0F,
                 "BOF III");
        gui.backend->EndFrame();
        VerifyStructuralProbe(gui.backend.get(), static_cast<int>(size.x), static_cast<int>(size.y),
                              probe, true, std::string(name) + " " + std::string(page));
    }
    gui.End();
}

void TestNewPagesLayoutProbes()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.offscreen = true;
    controller.Install(config);
    OverlayState& ov = controller.State();
    Gui gui;
    const std::array<std::pair<const char*, ui::Vec2>, 2> sizes = {{
        {"1280x720", {1280.0F, 720.0F}},
        {"640x360", {640.0F, 360.0F}},
    }};
    for (const auto& [name, size] : sizes)
    {
        CheckLayoutProbeForSize(gui, ov, name, size);
    }
    controller.Close();
}

struct ResponsiveStressCase
{
    ui::Vec2 size;
    float dpi;
};

constexpr std::array<std::string_view, 28> kResponsiveStressPages = {
    "play",
    "play.memory_cards",
    "gameplay.speed",
    "gameplay.fixes",
    "gameplay.qol",
    "gameplay.cheats",
    "cheats.battle",
    "display.rendering",
    "display.filters",
    "display.color",
    "display.hud",
    "display.atmosphere",
    "audio",
    "controls",
    "controls.prompts",
    "controls.gamepad",
    "controls.keyboard",
    "controls.radial",
    "controls.sticks",
    "system",
    "system.accessibility",
    "system.updates",
    "system.guides",
    "system.diagnostics",
    "system.mods",
    "system.mod_store",
    "system.languages",
    "system.developer",
};

constexpr std::array<ResponsiveStressCase, 6> kResponsiveStressCases = {{
    {{320.0F, 180.0F}, 1.0F},
    {{480.0F, 270.0F}, 1.5F},
    {{640.0F, 360.0F}, 2.0F},
    {{1280.0F, 720.0F}, 2.0F},
    {{1920.0F, 1080.0F}, 1.5F},
    {{720.0F, 1280.0F}, 1.0F},
}};

std::string MakeStressCatalog()
{
    std::string catalog = R"(version = 1
[strings]
"tab.play.label" = "Wiedergabe & Schnellstart"
"tab.game.label" = "Spielmechanik & Speicherstände"
"tab.display.label" = "Anzeige & Bildschirmeffekte"
"tab.audio.label" = "Ton & Lautstärkeregelung"
"tab.controls.label" = "Steuerung & Tastenbelegung"
"tab.system.label" = "System & Zusatzinhalte"
"submenu.display_filters.label" = "Bildschirmfilter & Farbkorrektur"
"submenu.display_filters.help" = "Ausgabefilter, Anti-Aliasing und Bildschirmeffekte."
"submenu.display_color.label" = "Farbtiefe & Farbanpassung"
"submenu.display_atmosphere.label" = "Atmosphäre & Lichtstimmung"
"submenu.gamepad_bindings.label" = "Controller-Tastenbelegung"
"submenu.keyboard_bindings.label" = "Tastaturbelegung & Schnellzugriff"
)";
    for (const SettingSpec& spec : SettingsTable())
    {
        const std::string key = std::string("setting.").append(spec.id);
        catalog += '"';
        catalog += key;
        catalog += ".label\" = \"Ausführliche Bezeichnung für Einstellung ";
        catalog += key;
        catalog += "\"\n";
        catalog += '"';
        catalog += key;
        catalog += ".help\" = \"Ausführliche Hilfe und Beschreibung für ";
        catalog += key;
        catalog += " mit zusätzlichen Details.\"\n";
        for (const ChoiceOption& choice : spec.choices)
        {
            catalog += '"';
            catalog += key;
            catalog += ".choice.";
            catalog += choice.config_name;
            catalog += "\" = \"";
            catalog += choice.label;
            catalog += " mit ausführlicher Beschreibung\"\n";
        }
    }
    return catalog;
}

void CheckStressMenuPages(OverlayState& ov, Gui& gui, const Keybindings& bindings,
                          const ResponsiveStressCase& sc)
{
    const ui::UIFrame frame = ui::MakeFrame(sc.size, sc.dpi, {});
    for (const bool game_theme : {false, true})
    {
        const ui::UITheme ui_theme =
            game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
        for (const std::string_view page : kResponsiveStressPages)
        {
            ui::detail::OpenMenuOnTab(ov, "play");
            ui::detail::NavigateMenuPage(ov, page);
            ov.menu.expanders[std::string(page) + ":advanced"] = true;
            ui::Model model;
            InitManualTabs(model);
            ui::detail::BuildMenuModel(ov, model);
            ov.menu_alpha = 1.0F;
            gui.backend->BeginFrame(sc.size);
            ui::Probe probe;
            const ui::Canvas canvas(gui.backend.get(), frame, &probe);
            ui::Draw(canvas, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III",
                     ui_theme);
            gui.backend->EndFrame();
            const std::string tag = std::format(
                "stress {}x{}@{} {} {}", static_cast<int>(sc.size.x), static_cast<int>(sc.size.y),
                sc.dpi, game_theme ? "game" : "neutral", page);
            VerifyStructuralProbe(gui.backend.get(), static_cast<int>(sc.size.x),
                                  static_cast<int>(sc.size.y), probe, true, tag);
            CheckProbeContained(probe, "menu", tag);
        }
    }
}

void CheckStressHUD(OverlayState& ov, Gui& gui, const Keybindings& bindings,
                    const ResponsiveStressCase& sc)
{
    const ui::UIFrame frame = ui::MakeFrame(sc.size, sc.dpi, {});
    for (const bool game_theme : {false, true})
    {
        const ui::UITheme ui_theme =
            game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
        HUDScene hud;
        hud.level = 2;
        hud.corner = 0;
        hud.input_display = true;
        hud.bindings = &bindings;
        hud.ui_theme = &ui_theme;
        hud.card_save_status =
            "Saving to memory card... please wait while the card is written and verified.";
        runtime::InfoPanel panel;
        panel.line_count = 1;
        std::snprintf(panel.lines[0], runtime::kInfoPanelLineBytes,
                      "Sehr lange Statuszeile mit zusaetzlichen Details");
        hud.info_panel = &panel;
        gui.backend->BeginFrame(sc.size);
        ui::Probe hud_probe;
        const ui::Canvas hud_canvas(gui.backend.get(), frame, &hud_probe);
        DrawHUDScene(hud_canvas, hud);
        gui.backend->EndFrame();
        const std::string hud_tag =
            std::format("stress hud {}x{}@{} {}", static_cast<int>(sc.size.x),
                        static_cast<int>(sc.size.y), sc.dpi, game_theme ? "game" : "neutral");
        VerifyStructuralProbe(gui.backend.get(), static_cast<int>(sc.size.x),
                              static_cast<int>(sc.size.y), hud_probe, false, hud_tag);
        CHECK_MSG(std::ranges::count(hud_probe.items, "card-save-status", &ui::ProbeItem::name) ==
                      1,
                  hud_tag + " dropped card save banner");
        CHECK_MSG(std::ranges::count(hud_probe.items, "input", &ui::ProbeItem::name) == 1,
                  hud_tag + " dropped input display");
        CHECK_MSG(std::ranges::any_of(hud_probe.items,
                                      [](const ui::ProbeItem& item)
                                      {
                                          return item.kind == ui::ProbeKind::Label &&
                                                 item.name.starts_with("Sehr lange");
                                      }),
                  hud_tag + " dropped info panel");
    }
}

void RunResponsiveStressCase(OverlayState& ov, Gui& gui, const Keybindings& bindings,
                             const ResponsiveStressCase& sc)
{
    CheckStressMenuPages(ov, gui, bindings, sc);
    CheckStressHUD(ov, gui, bindings, sc);
}

void TestResponsiveTextAndResizeStress()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig config{};
    config.settings = &settings;
    config.offscreen = true;
    config.mod_count = [] { return 1UZ; };
    config.mod_name = [](std::size_t)
    {
        return std::string(
            "Ein außergewöhnlich langer Name einer benutzerdefinierten Modifikation");
    };
    config.mod_help = [](std::size_t)
    {
        return std::string("Eine ausführliche Beschreibung der Modifikation mit vielen "
                           "zusätzlichen Informationen und Hinweisen.");
    };
    config.mod_enabled = [](std::size_t) { return true; };
    config.toggle_mod = [](std::size_t) { return true; };
    config.mod_store_refresh = [](std::vector<ModStoreItem>&) { return std::string{}; };
    config.mod_store_install = [](std::string_view)
    { return std::pair<bool, std::string>{false, ""}; };
    config.languages = {"Auto", "Deutsch"};
    config.language_index = [] { return 1; };
    config.select_language = [](int) { return false; };
    controller.Install(config);
    OverlayState& ov = controller.State();
    CHECK(ov.localization.LoadCatalog(MakeStressCatalog()));
    Gui gui;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    const Keybindings bindings = DefaultKeybindings();
    for (const ResponsiveStressCase& sc : kResponsiveStressCases)
    {
        RunResponsiveStressCase(ov, gui, bindings, sc);
    }
    ov.skin_atlas.Release(gui.backend.get());
    controller.Close();
}

void TestDiscPickerValidation()
{
    OverlayState ov;
    int check_calls = 0;
    const DiscCheck check = [&](const std::filesystem::path& path)
    {
        ++check_calls;
        if (path.filename() == "wrong.cue")
        {
            return std::string("This disc is not the supported USA release (SLUS-00422).");
        }
        return std::string{};
    };
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    ov.boot.check = &check;
    ov.boot.pending_path = "/games/wrong.cue";
    CHECK(!ui::detail::TryAcceptPendingBootDisc(ov));
    CHECK(check_calls == 1);
    CHECK(ov.boot.validation == BootValidationKind::Error);
    CHECK(ov.boot.validation_heading == "Could not use that disc");
    CHECK(ov.boot.validation_detail.find("SLUS-00422") != std::string::npos);
    CHECK(ov.boot.attempted_path == std::filesystem::path("/games/wrong.cue"));
    ov.boot.pending_path = "/games/good.cue";
    CHECK(!ui::detail::TryAcceptPendingBootDisc(ov));
    CHECK(ov.boot.validation == BootValidationKind::Success);
    CHECK(ov.boot.validated_path == std::filesystem::path("/games/good.cue"));
    CHECK(ov.boot.validation_detail.find("Breath of Fire III") != std::string::npos);
    CHECK(!ov.boot.accepted && ov.boot.success_deadline_ns != 0U);
    ui::detail::DismissBootPrompt(ov);
    CHECK(ov.boot.accepted && !ov.boot.dismissed);
}

void TestDiscPickerRecents()
{
    OverlayState ov;
    Settings settings;
    ov.cfg.settings = &settings;
    const auto temp = test_util::MakeTempDir("bof3-picker-recent");
    settings.disc = temp;
    ov.boot.message.clear();
    runtime::Game game{};
    game.title = "Breath of Fire III";
    game.region = "USA";
    game.serial = "SLUS-00422";
    ui::detail::PopulateDiscPicker(ov, game, &settings);
    CHECK(!ov.boot.recent_discs.empty());
    CHECK(ov.boot.recent_discs.front().exists);
    CHECK(ov.boot.validation == BootValidationKind::None);
    settings.disc = temp / "missing.cue";
    ov.boot.message = "Last disc could not be found: " + settings.disc.string();
    ui::detail::PopulateDiscPicker(ov, game, &settings);
    CHECK(ov.boot.validation == BootValidationKind::Error);
    CHECK(ov.boot.validation_heading == "Last disc could not be found");
    CHECK(ov.boot.recent_discs.front().exists == false);
    std::filesystem::remove_all(temp);
}

void SendMouseMotion(ui::Backend* backend, ui::Vec2 pos)
{
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = pos.x;
    event.motion.y = pos.y;
    backend->ProcessEvent(event);
}

void SendMouseClick(ui::Backend* backend, ui::Vec2 pos)
{
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = pos.x;
    down.button.y = pos.y;
    backend->ProcessEvent(down);
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    backend->ProcessEvent(up);
}

ui::Vec2 RectCenter(const ui::Rect& rect)
{
    return {(rect.x0 + rect.x1) * 0.5F, (rect.y0 + rect.y1) * 0.5F};
}

void DrawPickerGui(Gui& gui, OverlayState& ov, ui::Vec2 size, const ui::UITheme& ui_theme,
                   ui::Probe* probe = nullptr)
{
    gui.Begin(size);
    ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}), probe);
    ui::detail::DrawDiscPickerFrame(ov, canvas, &ui_theme);
    gui.End();
    ov.nav_fired = 0U;
}

void CheckAccessibilitySheetPresets(Gui& gui, OverlayState& ov, Settings& settings, ui::Vec2 size,
                                    const ui::UITheme& ui_theme)
{
    ui::Probe probe;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    VerifyStructuralProbe(gui.backend.get(), 1280, 720, probe, true, "picker accessibility sheet");
    CheckProbeContained(probe, "accessibility-card", "picker accessibility sheet");
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(settings.flash_reduction && settings.hud_opacity == 80);
    CHECK(ov.boot.accessibility_status.find("Vision Preset applied") != std::string::npos);
    CHECK(std::filesystem::exists(ov.cfg.settings_file));
    CHECK(ReadSettings(ov.cfg.settings_file).flash_reduction);
    ov.nav_fired = kR;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.picker_focus == 1);
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(!settings.muted && std::abs(settings.music_volume - 0.4F) < 0.02F &&
          std::abs(settings.sfx_volume - 1.0F) < 0.02F);
    ov.nav_fired = kR;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    ov.nav_fired = kR;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.picker_focus == 3);
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(!settings.flash_reduction && settings.hud_opacity == kDefaultHUDOpacity);
    CHECK(ov.boot.accessibility_status.find("reset to defaults") != std::string::npos);
    ov.nav_fired = kBack;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(!ov.boot.accessibility_open && ov.boot.picker_focus == 6);
}

void CheckPickerPathAndRecovery(Gui& gui, OverlayState& ov, ui::Vec2 size,
                                const ui::UITheme& ui_theme)
{
    ui::detail::SetDiscPickerPathInput(ov, true);
    ov.boot.path_input =
        "/games/backups/Breath of Fire III (USA)/Breath of Fire III (USA) - long path.cue";
    ui::Probe probe;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    VerifyStructuralProbe(gui.backend.get(), 1280, 720, probe, true, "picker path input");
    CheckProbeContained(probe, "boot-card", "picker path input");
    CHECK(std::ranges::any_of(probe.items, [](const ui::ProbeItem& item)
                              { return item.name == "boot-path-label"; }));
    const ui::Rect path_rect = ProbeRegion(probe, "boot-path");
    const ui::Rect focus_rect = ProbeRegion(probe, "focus");
    CHECK(!path_rect.Empty() && focus_rect.x0 == path_rect.x0 && focus_rect.y0 == path_rect.y0 &&
          focus_rect.x1 == path_rect.x1 && focus_rect.y1 == path_rect.y1);
    ui::detail::HandleDiscPickerPathPad(ov, kOk);
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        CHECK(ov.boot.pending_path == ov.boot.path_input);
        ov.boot.pending_path.clear();
    }
    ui::detail::HandleDiscPickerPathPad(ov, kBack);
    CHECK(!ov.boot.editing_path);
    ov.boot.path_input.clear();

    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail = "Could not read that disc.";
    ov.boot.attempted_path = "/games/wrong.cue";
    ov.boot.picker_focus = 3;
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        CHECK(ov.boot.pending_path == std::filesystem::path("/games/wrong.cue"));
        ov.boot.pending_path.clear();
    }
}

void TestDiscPickerAccessibilityAndInput()
{
    const auto temp = test_util::MakeTempDir("bof3-picker-a11y");
    Settings settings;
    OverlayState ov;
    ov.cfg.settings = &settings;
    ov.cfg.settings_file = temp / "bof3.toml";
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail = "Could not read that disc.";
    ov.boot.log_path = "/games/bof3.log";
    ov.boot.attempted_path = "/games/wrong.cue";
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    ui::Probe probe;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    const ui::Rect keyboard_action = ProbeRegion(probe, "picker-action-1");
    const ui::Rect accessibility_action = ProbeRegion(probe, "picker-action-6");
    CHECK(!keyboard_action.Empty() && !accessibility_action.Empty());
    SendMouseMotion(gui.backend.get(), RectCenter(keyboard_action));
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.picker_focus == 1);
    SendMouseMotion(gui.backend.get(), RectCenter(accessibility_action));
    SendMouseClick(gui.backend.get(), RectCenter(accessibility_action));
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.accessibility_open);
    CheckAccessibilitySheetPresets(gui, ov, settings, size, ui_theme);
    probe = {};
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    VerifyStructuralProbe(gui.backend.get(), 1280, 720, probe, true, "picker after sheet");
    CheckProbeContained(probe, "boot-card", "picker after sheet");
    CheckPickerPathAndRecovery(gui, ov, size, ui_theme);
    std::filesystem::remove_all(temp);
}

void CheckPickerResponsiveSize(Gui& gui, OverlayState& ov, ui::Vec2 size, float dpi,
                               const std::string& tag, const ui::UITheme& ui_theme)
{
    const ui::UIFrame frame = ui::MakeFrame(size, dpi, {});
    gui.backend->BeginFrame(size);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    ui::detail::DrawDiscPickerFrame(ov, canvas, &ui_theme);
    gui.backend->EndFrame();
    VerifyStructuralProbe(gui.backend.get(), static_cast<int>(size.x), static_cast<int>(size.y),
                          probe, true, tag + "picker");
    CheckProbeContained(probe, "boot-card", tag + "picker");

    ov.boot.accessibility_open = true;
    ov.boot.editing_path = false;
    ov.boot.picker_focus = 0;
    gui.backend->BeginFrame(size);
    ui::Probe sheet_probe;
    const ui::Canvas sheet_canvas(gui.backend.get(), frame, &sheet_probe);
    ui::detail::DrawDiscPickerFrame(ov, sheet_canvas, &ui_theme);
    gui.backend->EndFrame();
    VerifyStructuralProbe(gui.backend.get(), static_cast<int>(size.x), static_cast<int>(size.y),
                          sheet_probe, true, tag + "accessibility");
    CheckProbeContained(sheet_probe, "accessibility-card", tag + "accessibility");
    ov.boot.accessibility_open = false;
    ov.boot.editing_path = true;
}

void TestPickerUpdateResponsiveLayout()
{
    Gui gui;
    Settings settings;
    OverlayState ov;
    ov.cfg.settings = &settings;
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail =
        "This disc is not the supported USA release (SLUS-00422): the image is missing tracks.";
    ov.boot.attempted_path = "/games/wrong.cue";
    ov.boot.log_path = "/games/bof3.log";
    PopulateStressPickerRecents(ov);
    ov.boot.editing_path = true;
    ov.boot.path_input =
        "/games/backups/Breath of Fire III (USA)/Breath of Fire III (USA) - long path.cue";
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    const std::array<std::pair<const char*, ui::Vec2>, 5> sizes = {{
        {"640x360", {640.0F, 360.0F}},
        {"1280x720", {1280.0F, 720.0F}},
        {"1280x800", {1280.0F, 800.0F}},
        {"1920x1080", {1920.0F, 1080.0F}},
        {"2560x1440", {2560.0F, 1440.0F}},
    }};
    for (const auto& [name, size] : sizes)
    {
        for (const bool game_theme : {false, true})
        {
            const ui::UITheme ui_theme =
                game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
            for (const float dpi : {1.0F, 1.5F, 2.0F})
            {
                const std::string tag = std::string(name) + "@" + std::to_string(dpi) +
                                        (game_theme ? " game " : " neutral ");
                CheckPickerResponsiveSize(gui, ov, size, dpi, tag, ui_theme);
            }
        }
    }
    ov.skin_atlas.Release(gui.backend.get());
}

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
    TestSharedComponentScaffolding();
    TestNewPagesLayoutProbes();
    RunHUDAndFontTests();
    TestSaveThumbnailBackendLifetime();
    TestSaveRequestsWaitForSnapshotBoundary();
    TestFrameTargetFollowsRegion();
    TestRewindSecondsReadLiveBuffer();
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
    TestAtmosphereDisplay();
    TestLocalizedSubmenus();
    TestLanguageRow();
    TestTitleLabel();
    TestTitleSettingsArtSprite();
    TestTitleSettingsNativeSpriteAndWrap();
    TestGameFixes();
    TestVibrationControl();
    TestMixedMenuInput();
    TestDialogActionSurvivesMenuReset();
}

void RunInteractionAndThemeTests()
{
    TestPointerEvents();
    TestFocusAfterResize();
    TestKeyboardAndWheelScrolling();
    TestRasterBlendsSharedEdgesOnce();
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
    TestPartyEditorSubView();
    TestGamerOverlayErgonomics();
    TestStructuralThemes();
    TestRebindKeys();
}

bool RectMatches(const ui::Rect& a, const ui::Rect& b) noexcept
{
    constexpr float kEps = 0.01F;
    return std::fabs(a.x0 - b.x0) < kEps && std::fabs(a.y0 - b.y0) < kEps &&
           std::fabs(a.x1 - b.x1) < kEps && std::fabs(a.y1 - b.y1) < kEps;
}

bool MatchesVisibleTouchRect(const ui::Rect& rect, const platform::TouchPadController& pad) noexcept
{
    for (std::size_t i = 0U; i < platform::kTouchControlCount; ++i)
    {
        const auto ctrl = static_cast<platform::TouchControl>(i);
        if (pad.Visible(ctrl) && RectMatches(rect, pad.Layout().Rect(ctrl)))
        {
            return true;
        }
    }
    return false;
}

void CheckTouchProbeMatchesPad(const ui::Probe& probe, const platform::TouchPadController& pad)
{
    std::size_t expected_visible = 0U;
    std::size_t found_touch = 0U;
    for (std::size_t i = 0U; i < platform::kTouchControlCount; ++i)
    {
        expected_visible += pad.Visible(static_cast<platform::TouchControl>(i)) ? 1U : 0U;
    }
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name.starts_with("touch_"))
        {
            ++found_touch;
            CHECK(MatchesVisibleTouchRect(item.rect, pad));
        }
    }
    CHECK(found_touch == expected_visible);
}

void TestTouchControlsDrawMatchesHitTest()
{
    using platform::TouchControl;
    using platform::TouchLayoutInput;
    using platform::TouchPadController;

    Gui gui;
    const ui::Vec2 landscape{1280.0F, 720.0F};
    gui.Begin(landscape);
    TouchPadController pad;
    pad.Configure(TouchLayoutInput{.size = landscape, .shortcuts = true});
    const ui::Rect dpad_rect = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad_rect.x1 - 4.0F, dpad_rect.y0 + 4.0F}));
    CHECK(pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Cross).Centre()));

    ui::Probe probe;
    const ui::UIFrame frame = ui::MakeFrame(landscape, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    HUDScene scene{};
    scene.touch_pad = &pad;
    DrawHUDScene(canvas, scene);
    CheckTouchProbeMatchesPad(probe, pad);

    pad.FingerUp(1U);
    pad.FingerUp(2U);
    CHECK(pad.FingerDown(3U, pad.Layout().Rect(TouchControl::Toggle).Centre()));
    CHECK(!pad.Shown());
    ui::Probe hidden_probe;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame, &hidden_probe), scene);
    CheckTouchProbeMatchesPad(hidden_probe, pad);

    pad.FingerUp(3U);
    pad.Configure(TouchLayoutInput{.size = {480.0F, 854.0F}, .shortcuts = false});
    pad.SetGamepadConnected(true);
    ui::Probe pad_probe;
    DrawHUDScene(
        ui::Canvas(gui.backend.get(), ui::MakeFrame({480.0F, 854.0F}, 1.0F, {}), &pad_probe),
        scene);
    CheckTouchProbeMatchesPad(pad_probe, pad);
    gui.End();
}

std::string ReferenceFitText(ui::FontAtlas& atlas, std::string_view text, float size, float max_w,
                             bool bold)
{
    constexpr float kSlack = 0.5F;
    if (atlas.MeasureText(text, size, bold, ui::FontLayout::Default).x <= max_w + kSlack)
    {
        return std::string(text);
    }
    while (!text.empty())
    {
        std::size_t cut = text.size() - 1U;
        while (cut > 0U && (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U)
        {
            --cut;
        }
        text = text.substr(0U, cut);
        std::string cand(text);
        cand += "...";
        if (atlas.MeasureText(cand, size, bold, ui::FontLayout::Default).x <= max_w)
        {
            return cand;
        }
    }
    return "...";
}

void TestFontAtlasCacheFitAndDirtyRect()
{
    ui::FontAtlas atlas;
    CHECK(atlas.Init());
    const ui::AtlasDirtyRect init_dirty = atlas.DirtyRect();
    CHECK(atlas.Dirty() && init_dirty.x == 0 && init_dirty.y == 0 &&
          init_dirty.w == atlas.Width() && init_dirty.h == atlas.Height());
    atlas.ClearDirty();
    CHECK(!atlas.Dirty() && atlas.DirtyRect().Empty());

    CHECK(atlas.GetGlyph(U'M', 16.0F, false, ui::FontLayout::Default) != nullptr);
    const ui::AtlasDirtyRect single_dirty = atlas.DirtyRect();
    CHECK(atlas.Dirty() && !single_dirty.Empty() && single_dirty.w < atlas.Width() &&
          single_dirty.h < atlas.Height());

    constexpr std::array<std::string_view, 5> kSamples = {
        "Breath of Fire III Enhanced",
        "Café résumé naïve — 日本語",
        "\xEE\x80\x80 Confirm  \xEE\x80\x81 Cancel",
        "First line\nSecond much longer line",
        "",
    };
    constexpr std::array<float, 6> kWidths = {0.0F, 12.0F, 36.0F, 72.0F, 140.0F, 600.0F};
    for (const std::string_view sample : kSamples)
    {
        for (const float w : kWidths)
        {
            for (const bool bold : {false, true})
            {
                const std::string got =
                    atlas.FitText(sample, 16.0F, w, bold, ui::FontLayout::Default);
                const std::string exp = ReferenceFitText(atlas, sample, 16.0F, w, bold);
                std::string msg = "FitText mismatch for sample='";
                msg.append(sample);
                msg.append("' got='");
                msg.append(got);
                msg.append("' exp='");
                msg.append(exp);
                msg.push_back('\'');
                CHECK_MSG(got == exp, msg);
            }
        }
    }
}

void CheckShopPriceSliders(const ui::Model& model, Settings& settings)
{
    const auto buy =
        std::ranges::find(model.sub_rows, "cheats.shop_buy_percent", &ui::Row::setting_id);
    const auto sell =
        std::ranges::find(model.sub_rows, "cheats.shop_sell_percent", &ui::Row::setting_id);
    CHECK(buy != model.sub_rows.end() && sell != model.sub_rows.end());
    CHECK(buy->min == 25 && buy->max == 200 && buy->HardMin() == 10 && buy->HardMax() == 300 &&
          buy->step == 5 && buy->get() == 100);
    CHECK(sell->min == 25 && sell->max == 200 && sell->HardMin() == 10 && sell->HardMax() == 300 &&
          sell->step == 5 && sell->get() == 100);
    buy->set(10);
    sell->set(10);
    CHECK(settings.cheats.shop_buy_percent == 10 && settings.cheats.shop_sell_percent == 10);
    buy->set(300);
    sell->set(300);
    CHECK(settings.cheats.shop_buy_percent == 300 && settings.cheats.shop_sell_percent == 300);
    buy->set(100);
    sell->set(100);
}

void CheckQolAndSpeedRows(OverlayState& ov, ui::Model& model)
{
    ov.menu.tab_id = "gameplay";
    ui::detail::NavigateMenuPage(ov, "gameplay.qol");
    ui::detail::BuildMenuModel(ov, model);
    for (const std::string_view id :
         {"qol.fast_run", "qol.fast_run_speed", "qol.desert_compass", "qol.fairy_speed"})
    {
        CHECK(std::ranges::find(model.sub_rows, id, &ui::Row::setting_id) != model.sub_rows.end());
    }
    const auto speed_it =
        std::ranges::find(model.sub_rows, "qol.fast_run_speed", &ui::Row::setting_id);
    CHECK(speed_it != model.sub_rows.end() && speed_it->min == 50 && speed_it->max == 250 &&
          speed_it->step == 5 && speed_it->get() == 150);
    ui::detail::NavigateMenuPage(ov, "gameplay.speed");
    ov.menu.expanders["gameplay.speed:advanced"] = true;
    ui::detail::BuildMenuModel(ov, model);
    for (const std::string_view id : {"gameplay.loading_turbo", "qol.fast_cd_load"})
    {
        CHECK(std::ranges::find(model.sub_rows, id, &ui::Row::setting_id) != model.sub_rows.end());
    }
}

void CheckCheatBattleRows(OverlayState& ov, Settings& settings, ui::Model& model)
{
    ui::detail::NavigateMenuPage(ov, "gameplay.cheats");
    ui::detail::NavigateMenuPage(ov, "cheats.battle");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_breadcrumb == "Gameplay > Cheats & Assists" &&
          model.sub_title == "Combat & Survival");
    CHECK(FindSubRowByLabel(model, "Per-Character Level Lock") == nullptr);
    CHECK(std::ranges::find(model.sub_rows, "cheats.second_wind", &ui::Row::setting_id) ==
          model.sub_rows.end());
    const auto rng_it = std::ranges::find(model.sub_rows, "cheats.rng_mode", &ui::Row::setting_id);
    CHECK(rng_it != model.sub_rows.end() && rng_it->label == "Random Rolls");
    rng_it->set(1);
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    rng_it->set(2);
    CHECK(settings.rng_mode == runtime::RngMode::Lucky);
    rng_it->set(3);
    CHECK(settings.rng_mode == runtime::RngMode::RawModern);
    rng_it->set(0);
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    const auto dmg =
        std::ranges::find(model.sub_rows, "cheats.uncapped_damage", &ui::Row::setting_id);
    CHECK(dmg != model.sub_rows.end());
    dmg->set(1);
    ui::detail::NavigateMenuPage(ov, "cheats.scaling");
    ui::detail::BuildMenuModel(ov, model);
    const auto magic =
        std::ranges::find(model.sub_rows, "cheats.magic_int_scaling", &ui::Row::setting_id);
    const auto heal =
        std::ranges::find(model.sub_rows, "cheats.healing_int_scaling", &ui::Row::setting_id);
    const auto curve =
        std::ranges::find(model.sub_rows, "cheats.scaling_curve", &ui::Row::setting_id);
    const auto max_lvl =
        std::ranges::find(model.sub_rows, "cheats.max_level", &ui::Row::setting_id);
    CHECK(magic != model.sub_rows.end() && heal != model.sub_rows.end() &&
          curve != model.sub_rows.end() && max_lvl != model.sub_rows.end());
    magic->set(100);
    heal->set(100);
    curve->set(1);
    max_lvl->set(200);
    CHECK(settings.cheats.uncapped_damage && settings.cheats.magic_int_scaling == 100 &&
          settings.cheats.healing_int_scaling == 100 && settings.cheats.scaling_curve == 1 &&
          settings.cheats.max_level == 200);
}

void CheckEncounterRows(OverlayState& ov, Settings& settings, ui::Model& model)
{
    ui::detail::NavigateMenuPage(ov, "cheats.exploration");
    ui::detail::BuildMenuModel(ov, model);
    const auto enc =
        std::ranges::find(model.sub_rows, "cheats.encounter_rate", &ui::Row::setting_id);
    CHECK(enc != model.sub_rows.end() && enc->slider && enc->min == 0 && enc->max == 300 &&
          enc->HardMin() == 0 && enc->HardMax() == 400 && enc->step == 10);
    for (const int rate : {0, 50, 100, 200, 300, 400})
    {
        enc->set(rate);
        CHECK(settings.cheats.encounter_rate == rate);
    }
    CheckShopPriceSliders(model, settings);
}

void CheckCheatAndQolRows(OverlayState& ov, Settings& settings)
{
    ui::Model model{};
    InitManualTabs(model);
    CheckQolAndSpeedRows(ov, model);
    CheckCheatBattleRows(ov, settings, model);
    CheckEncounterRows(ov, settings, model);
}

void CheckPerCharLevelLockAndNativeMods(OverlayState& ov, Settings& settings)
{
    ui::Model model{};
    InitManualTabs(model);
    ov.menu.tab_id = "gameplay";
    ui::detail::NavigateMenuPage(ov, "gameplay.cheats");
    ui::detail::BuildMenuModel(ov, model);
    const auto lock_it =
        std::ranges::find(model.sub_rows, "Per-Character Level Lock", &ui::Row::label);
    CHECK(lock_it != model.sub_rows.end());
    const int lock_idx = static_cast<int>(lock_it - model.sub_rows.begin());
    SetFocus(ov.menu, lock_idx);
    lock_it->run();
    ui::detail::BuildMenuModel(ov, model);
    CHECK(OnPage(ov.menu, "cheats.level_lock") &&
          model.sub_breadcrumb == "Gameplay > Cheats & Assists" &&
          FindSubRowByLabel(model, "Combat & Survival") == nullptr);
    constexpr std::array<std::string_view, 7> kChars = {
        "Level Lock: Ryu", "Level Lock: Nina", "Level Lock: Garr", "Level Lock: Teepo",
        "Level Lock: Rei", "Level Lock: Momo", "Level Lock: Peco",
    };
    settings.cheats.level_lock = 0;
    for (std::size_t i = 0U; i < kChars.size(); ++i)
    {
        const ui::Row* row = FindSubRowByLabel(model, kChars[i]);
        CHECK(row != nullptr && row->get() == 0);
        row->set(1);
        const unsigned bit = 1U << static_cast<unsigned>(i);
        CHECK((static_cast<unsigned>(settings.cheats.level_lock) & bit) != 0U && row->get() == 1);
    }
    CHECK(settings.cheats.level_lock == 0x7F);
    for (const std::string_view label : kChars)
    {
        FindSubRowByLabel(model, label)->set(0);
    }
    CHECK(settings.cheats.level_lock == 0);
    ov.menu.PopPage();
    CHECK(OnPage(ov.menu, "gameplay.cheats") && ov.menu.FocusIndex() == lock_idx);

    ui::detail::NavigateMenuPage(ov, "system.mods");
    ui::detail::BuildMenuModel(ov, model);
    const ui::Row* native_row = FindSubRowByLabel(model, "Allow Native Code Mods");
    CHECK(native_row != nullptr && !native_row->confirm.empty() && !settings.allow_native_mods);
    native_row->run();
    CHECK(settings.allow_native_mods);
    ui::detail::BuildMenuModel(ov, model);
    native_row = FindSubRowByLabel(model, "Allow Native Code Mods");
    CHECK(native_row != nullptr && native_row->confirm.empty());
    native_row->run();
    CHECK(!settings.allow_native_mods);
}

void CheckActiveModsBannerAndLegacyRejection()
{
    Settings settings{};
    OverlayState ov{};
    ov.cfg.settings = &settings;
    bool mod_on = true;
    ov.cfg.mod_count = [] { return std::size_t{1}; };
    ov.cfg.mod_name = [](std::size_t) { return std::string("Second Wind"); };
    ov.cfg.mod_enabled = [&mod_on](std::size_t) { return mod_on; };
    ov.cfg.toggle_mod = [&mod_on](std::size_t) { return (mod_on = !mod_on, true); };

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::NavigateMenuPage(ov, "gameplay.cheats");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!model.sub_rows.empty() && model.sub_rows.front().kind == ui::Row::Kind::Header &&
          model.sub_rows.front().label.contains("Active Mods (1): Second Wind"));

    mod_on = false;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!model.sub_rows.empty() && model.sub_rows.front().kind != ui::Row::Kind::Header);

    ui::detail::NavigateMenuPage(ov, "cheats.rewards");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(std::ranges::find(model.sub_rows, "cheats.shared_training", &ui::Row::setting_id) ==
          model.sub_rows.end());

    const auto temp = test_util::MakeTempDir("bof3-legacy-cheats");
    const auto cfg_path = temp / "bof3.toml";
    {
        std::ofstream out(cfg_path);
        out << "[cheats]\nsecond_wind = true\nshared_training = true\n";
    }
    const Settings rejected = ReadSettings(cfg_path);
    CHECK(rejected.cheats.post_battle_recovery == 0 && !rejected.cheats.second_wind);
    CHECK(rejected.cheats.bench_exp_percent == 0 && !rejected.cheats.shared_training);
    std::filesystem::remove_all(temp);
}

void TestPerCharLevelLockAndQolToggles()
{
    Settings settings{};
    OverlayState ov{};
    ov.cfg.settings = &settings;
    ov.cfg.mod_count = [] { return std::size_t{0}; };
    ov.cfg.mod_name = [](std::size_t) { return std::string{}; };
    ov.cfg.mod_enabled = [](std::size_t) { return false; };
    ov.cfg.toggle_mod = [](std::size_t) { return false; };
    CheckCheatAndQolRows(ov, settings);
    CheckPerCharLevelLockAndNativeMods(ov, settings);
    CheckActiveModsBannerAndLegacyRejection();
}

void CheckHardcoreCheatsFeature(const Settings& settings, CCheats& cheats)
{
    static runtime::CheatFrame s_last_cheat_frame{};
    cheats.BindApply([](const runtime::CheatFrame& f) { s_last_cheat_frame = f; });
    cheats.SetSettings(settings.cheats);
    cheats.Enable();
    CHECK(cheats.IsEnabled());
    cheats.BeforeFrame();
    CHECK(s_last_cheat_frame.uncapped_damage && s_last_cheat_frame.magic_int_scaling == 100 &&
          s_last_cheat_frame.desert_compass && s_last_cheat_frame.level_lock == 0x7FU);

    cheats.SetHardcoreLocked(true);
    CHECK(cheats.IsHardcoreLocked() && !cheats.IsEnabled());
    cheats.Enable();
    CHECK(!cheats.IsEnabled());
    cheats.RequestRestoreParty();
    cheats.RequestMaxZenny();
    cheats.BeforeFrame();
    CHECK(!s_last_cheat_frame.uncapped_damage && s_last_cheat_frame.magic_int_scaling == 0 &&
          !s_last_cheat_frame.desert_compass && s_last_cheat_frame.level_lock == 0U &&
          s_last_cheat_frame.rng_mode == 0 && s_last_cheat_frame.learn_rate_percent == 100 &&
          s_last_cheat_frame.steal_rate_percent == 100 &&
          s_last_cheat_frame.escape_rate_percent == 100 &&
          s_last_cheat_frame.encounter_rate_percent == 100 &&
          s_last_cheat_frame.shop_buy_percent == 100 &&
          s_last_cheat_frame.shop_sell_percent == 100 && !s_last_cheat_frame.restore_party &&
          !s_last_cheat_frame.max_currency);
}

void CheckHardcoreOverlayLockout(Settings& settings, CCheats& cheats)
{
    OverlayState ov{};
    ov.cfg.settings = &settings;
    ov.cfg.cheats = &cheats;
    ov.cfg.ra_hardcore = true;
    ov.cfg.mod_count = [] { return std::size_t{1}; };
    ov.cfg.mod_name = [](std::size_t) { return std::string("Mod"); };
    ov.cfg.mod_enabled = [](std::size_t) { return false; };
    ov.cfg.toggle_mod = [](std::size_t) { return true; };

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(ui::detail::AssistsLocked(ov));
    CHECK(!HasRowLabel(model[kTabPlay], "Save States") &&
          !HasRowLabel(model[kTabPlay], "Rewind Timeline") &&
          !HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabPlay], "Pocket Guide"));
    CHECK(HasRowLabel(model[kTabSystem], "Guides & Pocket Guide"));
    CHECK(!HasRowLabel(model[kTabGameplay], "Cheats & Assists") &&
          !HasRowLabel(model[kTabGameplay], "Quality of Life") &&
          !HasRowLabel(model[kTabGameplay], "Mods"));

    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::ToggleFastForward);
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::OpenRewind);
    CHECK(!ov.fast_forward_active && ov.mode == OverlayMode::Hidden);
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::TogglePocketGuide);
    CHECK(ov.mode == OverlayMode::PocketGuide);
    ui::detail::CloseAllMenus(ov);

    ui::ConsoleState con{};
    ui::ExecuteConsoleCommand(con, "heal_party", ov);
    CHECK(!con.output.empty() && con.output.back().contains("disabled"));
    settings.cheats.uncapped_damage = false;
    ui::ExecuteConsoleCommand(con, "set cheats.uncapped_damage true", ov);
    CHECK(!settings.cheats.uncapped_damage);

    ov.cfg.ra_hardcore = false;
    bool live_hc = false;
    ov.cfg.is_hardcore = [&live_hc] { return live_hc; };
    CHECK(!ui::detail::AssistsLocked(ov));
    live_hc = true;
    CHECK(ui::detail::AssistsLocked(ov));
}

void TestHardcoreAndVanillaLockout()
{
    Settings settings{};
    settings.cheats.uncapped_damage = true;
    settings.cheats.magic_int_scaling = 100;
    settings.cheats.desert_compass = true;
    settings.cheats.level_lock = 0x7F;
    settings.cheats.encounter_rate = 0;
    settings.cheats.fairy_speed = 5;
    settings.cheats.learn_rate_mode = 3;
    settings.cheats.shop_buy_percent = 300;
    settings.cheats.shop_sell_percent = 25;
    settings.rng_mode = runtime::RngMode::Modern;
    settings.allow_native_mods = true;
    settings.rewind_enabled = true;

    CCheats cheats;
    CheckHardcoreCheatsFeature(settings, cheats);
    CheckHardcoreOverlayLockout(settings, cheats);
}

bool SectionHasToken(const ui::CodexSection& sec, std::string_view token)
{
    return std::ranges::any_of(sec.lines,
                               [token](std::string_view line) { return line.contains(token); });
}

void CheckBuiltInCodexContent()
{
    const auto sections = ui::BuiltInCodexSections();
    CHECK(sections.size() == 17U);
    bool found_east = false;
    bool found_infinity = false;
    bool found_bunyan = false;
    bool found_formats = false;
    for (const ui::CodexSection& sec : sections)
    {
        CHECK(!sec.id.empty() && !sec.title.empty() && !sec.lines.empty());
        CHECK(std::ranges::all_of(sec.lines,
                                  [](std::string_view line) { return line.size() <= 80U; }));
        found_east = found_east || (sec.id == "desert" && SectionHasToken(sec, "EAST"));
        found_infinity = found_infinity || (sec.id == "genes" && SectionHasToken(sec, "Infinity"));
        found_bunyan = found_bunyan || (sec.id == "masters" && SectionHasToken(sec, "Bunyan"));
        found_formats = found_formats || (sec.id == "start" && sec.lines.front().starts_with("# "));
    }
    CHECK(found_east && found_infinity && found_bunyan && found_formats);
    for (const std::string_view id :
         {"start", "walkthrough", "characters", "forms", "skills", "equipment", "items", "shops",
          "enemies", "secrets", "enhanced"})
    {
        CHECK(std::ranges::any_of(sections, [id](const auto& s) { return s.id == id; }));
    }
}

void CheckGuideWrapping()
{
    const std::vector<std::string> raw = {
        "Short line",
        "One two three four five six seven eight nine ten eleven twelve",
        "SupercalifragilisticexpialidociousTokenWithoutSpaces",
    };
    const auto wrapped = ui::WrapMonospaceLines(raw, 24U);
    CHECK(wrapped.size() >= 5U);
    CHECK(std::ranges::all_of(wrapped, [](const ui::WrappedGuideLine& wl)
                              { return wl.text.size() <= 24U; }));

    const std::vector<std::string> styled = {
        "# Heading", "- bullet item", "Header", "------  ------", "Body text", "-----",
    };
    const auto marked = ui::WrapMonospaceLines(styled, 72U);
    CHECK(marked.size() == styled.size());
    CHECK(marked[0].kind == ui::GuideLineKind::Heading && marked[0].text == "Heading");
    CHECK(marked[1].kind == ui::GuideLineKind::Bullet && marked[1].text == "- bullet item");
    CHECK(marked[2].kind == ui::GuideLineKind::TableHeader);
    CHECK(marked[3].kind == ui::GuideLineKind::TableRule);
    CHECK(marked[4].kind == ui::GuideLineKind::Body);
    CHECK(marked[5].kind == ui::GuideLineKind::Rule);
}

void CheckBuiltInCodexAndWrap()
{
    CheckBuiltInCodexContent();
    CheckGuideWrapping();
}

std::filesystem::path CreateTestGuidesDir(const std::filesystem::path& temp)
{
    const auto guides_dir = temp / "guides";
    std::filesystem::create_directories(guides_dir);
    std::ofstream wt(guides_dir / "walkthrough.txt");
    for (int i = 1; i <= 40; ++i)
    {
        wt << "Step " << i << ": Explore Wyndia and check Manillo fishing spots.\n";
    }
    wt << "Secret Boss Tip: Bring Kaiser Dragon with Radiance and Trance!\n";
    std::ofstream md(guides_dir / "masters.md");
    md << "# Masters Notes\nBunyan gives +2 PWR and +2 HP.\nMeryleep gives +2 AGL.\n";
    std::ofstream png(guides_dir / "ignored.png");
    png << "not a text guide";
    return guides_dir;
}

int CheckPocketGuideSession(const ui::Canvas& canvas, const Keybindings& bindings,
                            const std::filesystem::path& guides_dir,
                            const std::filesystem::path& bookmarks_file)
{
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    auto guide = std::make_unique<ui::PocketGuideState>();
    guide->Open({guides_dir}, bookmarks_file);
    CHECK(guide->tab == ui::PocketGuideTab::Codex && !guide->in_reader &&
          guide->files.size() == 2U);
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Down), {}, ui_theme) &&
          guide->codex_section == 1 && !guide->in_reader);
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Confirm), {}, ui_theme) &&
          guide->in_reader);
    ui::DrawPocketGuide(canvas, *guide, ui::Device::Keyboard, bindings, ui_theme);
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
          !guide->in_reader && guide->codex_section == 1);

    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabNext), {}, ui_theme) &&
          guide->tab == ui::PocketGuideTab::LocalGuides);
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabNext), {}, ui_theme) &&
          guide->tab == ui::PocketGuideTab::Codex);
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabPrev), {}, ui_theme) &&
          guide->tab == ui::PocketGuideTab::LocalGuides);

    guide->SelectFile(1);
    guide->OpenReader();
    guide->SetSearchQuery("Kaiser", true);
    CHECK(guide->search_matches.size() == 1U);
    guide->SetSearchQuery("", false);
    const ui::PocketGuideLayout lay = ui::ComputePocketGuideLayout(canvas, *guide, ui_theme);
    const ui::Vec2 mid{(lay.content.x0 + lay.content.x1) * 0.5F,
                       (lay.content.y0 + lay.content.y1) * 0.5F};
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, 0U, {mid, false, false, -3.0F}, ui_theme));
    const int saved_scroll = guide->CurrentScroll();
    CHECK(saved_scroll > 0);
    ui::DrawPocketGuide(canvas, *guide, ui::Device::Keyboard, bindings, ui_theme);

    guide->search_active = true;
    guide->SetSearchQuery("Kai", true);
    ui::TextInputEvent bs_ev{};
    bs_ev.backspace = true;
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, bs_ev, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
          guide->search_active && guide->search_query == "Ka");
    ui::TextInputEvent esc_ev{};
    esc_ev.escape = true;
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, esc_ev, 0U, {}, ui_theme) &&
          !guide->search_active);
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
          !guide->in_reader && guide->file_index == 1);
    CHECK(ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme));
    guide->FlushBookmarks();
    CHECK(std::filesystem::exists(bookmarks_file));
    return saved_scroll;
}

void CheckPocketGuideInteraction(const std::filesystem::path& guides_dir,
                                 const std::filesystem::path& bookmarks_file)
{
    Gui gui;
    const ui::Vec2 size{1024.0F, 640.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    const Keybindings bindings = DefaultKeybindings();
    const int saved_scroll = CheckPocketGuideSession(canvas, bindings, guides_dir, bookmarks_file);

    auto reopened = std::make_unique<ui::PocketGuideState>();
    reopened->Open({guides_dir}, bookmarks_file);
    CHECK(reopened->tab == ui::PocketGuideTab::LocalGuides && reopened->file_index == 1 &&
          reopened->CurrentScroll() == saved_scroll);
    gui.End();
}

void TestPocketGuideCodexAndLocalReader()
{
    CheckBuiltInCodexAndWrap();
    const auto temp = test_util::MakeTempDir("bof3-pocket-guide");
    const auto guides_dir = CreateTestGuidesDir(temp);
    const std::array<std::filesystem::path, 1> dirs{guides_dir};
    const auto scanned = ui::ScanLocalGuides(dirs);
    CHECK(scanned.size() == 2U && scanned[0].name == "masters.md" &&
          scanned[1].name == "walkthrough.txt");
    CheckPocketGuideInteraction(guides_dir, temp / "guide_bookmarks.toml");
    std::filesystem::remove_all(temp);
}

void CheckDigitalNavRepeatCadence()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kDigital{.digital = kDown};
    constexpr float kTolerance = 0.015F;
    ui::NavInput nav;
    CHECK(nav.Update(kDigital, 0.016F) == kDown);
    std::vector<float> repeats;
    float elapsed = 0.0F;
    for (int i = 0; i < 250; ++i)
    {
        elapsed += 0.01F;
        if ((nav.Update(kDigital, 0.01F) & kDown) != 0U)
        {
            repeats.push_back(elapsed);
        }
    }
    CHECK(repeats.size() >= 4U);
    if (repeats.size() >= 4U)
    {
        CHECK(std::fabs(repeats[0] - ui::kUIRepeatDelayDigitalSec) <= kTolerance);
        const float first_interval = repeats[1] - repeats[0];
        const float second_interval = repeats[2] - repeats[1];
        CHECK(std::fabs(first_interval - ui::kUIRepeatIntervalDigitalSec) <= kTolerance);
        CHECK(std::fabs(second_interval - (ui::kUIRepeatIntervalDigitalSec * ui::kUIRepeatDecay)) <=
              kTolerance);
        for (std::size_t i = 2U; i < repeats.size(); ++i)
        {
            CHECK_MSG(repeats[i] - repeats[i - 1U] >= ui::kUIRepeatMinIntervalSec - kTolerance,
                      "repeat interval stays above the minimum");
        }
    }
    CHECK(nav.Update({}, 0.016F) == 0U);
    CHECK(nav.Update(kDigital, 0.016F) == kDown);
    CHECK(nav.Update(kDigital, 0.016F) == 0U);
}

void CheckAnalogNavRepeatCadence()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kAnalog{.analog = kDown};
    constexpr float kTolerance = 0.015F;
    ui::NavInput nav;
    CHECK(nav.Update(kAnalog, 0.016F) == kDown);
    float elapsed = 0.0F;
    bool repeated = false;
    bool fired_before_analog_delay = false;
    for (int i = 0; i < 80; ++i)
    {
        elapsed += 0.01F;
        if ((nav.Update(kAnalog, 0.01F) & kDown) != 0U)
        {
            repeated = true;
            if (elapsed < ui::kUIRepeatDelayDigitalSec)
            {
                fired_before_analog_delay = true;
            }
            break;
        }
    }
    CHECK(repeated && !fired_before_analog_delay);
    CHECK(elapsed >= ui::kUIRepeatDelayAnalogSec - kTolerance &&
          elapsed <= ui::kUIRepeatDelayAnalogSec + kTolerance);
}

void CheckNavRepeatCadence()
{
    CheckDigitalNavRepeatCadence();
    CheckAnalogNavRepeatCadence();
}

void CheckNavSampling()
{
    ui::NavSampler sampler;
    PadDeviceState dpad{};
    dpad.buttons[static_cast<std::size_t>(PadToken::DpadDown)] = true;
    const ui::NavSample dpad_sample = sampler.Sample(dpad);
    CHECK(dpad_sample.digital == ui::Bit(ui::NavKey::Down) && dpad_sample.analog == 0U);

    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_UP] = true;
    const ui::NavSample key_sample = sampler.Sample({}, keys);
    CHECK((key_sample.digital & ui::Bit(ui::NavKey::Up)) != 0U && key_sample.analog == 0U);

    PadDeviceState stick{};
    stick.left_x = 0.40F;
    CHECK(sampler.Sample(stick).analog == 0U);
    stick.left_x = 0.55F;
    ui::NavSample sample = sampler.Sample(stick);
    CHECK(sample.analog == ui::Bit(ui::NavKey::Right) && sample.digital == 0U);
    stick.left_x = 0.40F;
    CHECK(sampler.Sample(stick).analog == ui::Bit(ui::NavKey::Right));
    stick.left_x = 0.25F;
    CHECK(sampler.Sample(stick).analog == 0U);

    ui::NavSampler mixed;
    PadDeviceState both = stick;
    both.left_x = 0.80F;
    both.buttons[static_cast<std::size_t>(PadToken::DpadUp)] = true;
    sample = mixed.Sample(both);
    CHECK(sample.digital == ui::Bit(ui::NavKey::Up) && sample.analog == 0U);

    PadDeviceState diagonal{};
    diagonal.left_x = 0.70F;
    diagonal.left_y = 0.70F;
    ui::NavSampler axis;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Right));
    diagonal.left_y = 0.80F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Right));
    diagonal.left_y = 0.95F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Down));
    diagonal.left_y = 0.80F;
    diagonal.left_x = 0.70F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Down));
}

void CheckKeyRepeatFiltering()
{
    ui::TextInputEvent event{};
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.repeat = true;
    for (const SDL_Keycode code :
         {SDLK_RETURN, SDLK_ESCAPE, SDLK_TAB, SDLK_UP, SDLK_DOWN, SDLK_PAGEUP, SDLK_PAGEDOWN})
    {
        key.key.key = code;
        ui::CaptureTextInputEvent(key, event);
    }
    CHECK(!event.enter && !event.escape && !event.tab && !event.up && !event.down &&
          !event.page_up && !event.page_down);
    key.key.key = SDLK_BACKSPACE;
    ui::CaptureTextInputEvent(key, event);
    CHECK(event.backspace);

    ui::TextInputEvent pressed{};
    key.key.repeat = false;
    key.key.key = SDLK_RETURN;
    ui::CaptureTextInputEvent(key, pressed);
    CHECK(pressed.enter);
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "abc";
    ui::CaptureTextInputEvent(text, pressed);
    CHECK(pressed.text == "abc");
}

void CheckTransitionBufferFiltering()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kHeldDown{.digital = kDown};
    ui::NavInput buffered;
    buffered.RearmForTransition(kDown);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);
    CHECK(buffered.Update(kHeldDown, 0.10F) == kDown);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);

    ui::NavInput released;
    released.RearmForTransition(kDown);
    CHECK(released.Update(kHeldDown, 0.016F) == 0U);
    CHECK(released.Update({}, 0.016F) == 0U);
    CHECK(released.Update(kHeldDown, 0.016F) == kDown);

    ui::NavInput hard_rearm;
    hard_rearm.Rearm(kDown);
    for (int i = 0; i < 40; ++i)
    {
        CHECK(hard_rearm.Update(kHeldDown, 0.016F) == 0U);
    }
    CHECK(hard_rearm.Update({}, 0.016F) == 0U);
    CHECK(hard_rearm.Update(kHeldDown, 0.016F) == kDown);
}

void CheckMenuInteractionStateMachine(const ui::Canvas& canvas)
{
    MenuFixture fx;
    ui::MenuState st{};
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Rows);
    st.in_tabs = true;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Tabs);
    st.in_tabs = false;
    st.BeginEdit(0, 0);
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::EditValue);
    st.dialog = true;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Dialog);
    st.dialog = false;
    st.ClearEdit();
    fx.model.in_subpage = true;
    fx.model.page_layout = ui::PageLayoutKind::Grid;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Grid);
    fx.model.in_subpage = false;
    fx.model.page_layout = ui::PageLayoutKind::List;

    int ran = 0;
    st.dialog = true;
    st.dialog_btn = 0;
    st.dialog_text = "Return to the title screen?";
    st.dialog_run = [&ran] { ++ran; };
    CHECK(ui::Update(canvas, fx.model, st, kD, {}) == ui::Result::None);
    CHECK(st.dialog && st.dialog_btn == 1);
    CHECK(ui::Update(canvas, fx.model, st, kU, {}) == ui::Result::None);
    CHECK(st.dialog && st.dialog_btn == 0);
    CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::None);
    CHECK(!st.dialog && !st.dialog_run && ran == 0);

    st.dialog = true;
    st.dialog_btn = 1;
    st.dialog_text = "Return to the title screen?";
    st.dialog_run = [&ran] { ++ran; };
    const ui::Layout lay = ui::ComputeLayout(canvas, fx.model, st);
    const ui::Mouse scrim{{lay.panel.x0 + 1.0F, lay.panel.y0 + 1.0F}, true};
    CHECK(ui::Update(canvas, fx.model, st, 0U, scrim) == ui::Result::None);
    CHECK(!st.dialog && ran == 0);

    SetFocus(st, 3);
    st.BeginEdit(3, fx.slider);
    CHECK(ui::Update(canvas, fx.model, st, kR, {}) == ui::Result::Changed);
    CHECK(fx.slider == 60);
    CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::Changed);
    CHECK(fx.slider == 50 && !st.IsEditing());
}

void CheckUnlockedLevelingSpeedSlider(const ui::Canvas& canvas)
{
    constexpr ui::NavMask kRight = ui::Bit(ui::NavKey::Right);
    const auto* leveling = FindSetting("cheats.leveling_speed");
    CHECK(leveling != nullptr);
    if (leveling == nullptr)
    {
        return;
    }
    Settings profile;
    profile.cheats.leveling_speed = 250;
    const auto row = ui::MakeSettingRow(*leveling, profile);
    CHECK(row.min == leveling->int_min && row.max == leveling->int_max);
    CHECK(row.has_hard_bounds && row.HardMin() == 0 && row.HardMax() == 500 && row.step == 25);
    ui::Model model;
    ui::Tab tab{.id = "play", .root_page = "play", .name = "Play", .help = {}, .rows = {row}};
    model.tabs.push_back(std::move(tab));
    model.tab_count = 1;
    ui::MenuState st;
    st.tab_id = "play";
    SetFocus(st, 0);
    st.BeginEdit(0, row.get());
    CHECK(ui::Update(canvas, model, st, kRight, {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 250 + row.step);
    CHECK(ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Left), {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 250);
    profile.cheats.leveling_speed = 450;
    st.BeginEdit(0, row.get());
    st.step_multiplier = 25;
    CHECK(ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Left), {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 0);
}

void CheckSliderHoldRampAndCoarseStep(const ui::Canvas& canvas)
{
    ui::NavInput nav;
    constexpr ui::NavMask kRight = ui::Bit(ui::NavKey::Right);
    constexpr ui::NavSample kDigital{.digital = kRight};
    CHECK(nav.Update(kDigital, 0.016F) == kRight && nav.StepMultiplier(kRight) == 1);
    bool hit_mid = false;
    bool hit_fast = false;
    bool hit_ultra = false;
    for (int i = 0; i < 360; ++i)
    {
        if (const ui::NavMask f = nav.Update(kDigital, 0.016F); f != 0U)
        {
            const int m = nav.StepMultiplier(f);
            hit_mid = hit_mid || (m == 5);
            hit_fast = hit_fast || (m == 10);
            hit_ultra = hit_ultra || (m == 25);
        }
    }
    // Unlocked IntRange settings keep UI slider hints separate from hard bounds and never snap
    // out-of-range values back down on focus, step, or draw.
    CheckUnlockedLevelingSpeedSlider(canvas);
    CHECK(hit_mid && hit_fast && hit_ultra);
    CHECK(nav.Update({}, 0.016F) == 0U);
    CHECK(nav.Update(kDigital, 0.016F) == kRight && nav.StepMultiplier(kRight) == 1);

    ui::Model model;

    InitManualTabs(model);
    int price = 100;
    model[kTabPlay].rows.push_back(ui::Slider(
        "Shop Buy Price", 25, 300, 5, "%", [&price] { return price; },
        [&price](int v) { price = v; }));
    ui::MenuState st{};
    st.BeginEdit(0, 100);
    st.step_multiplier = 1;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::CoarseNext), {});
    CHECK(price == 125);
    st.step_multiplier = 10;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Right), {});
    CHECK(price == 175);
    st.step_multiplier = 1;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::CoarsePrev), {});
    CHECK(price == 150);
}

void TestNavigationStateMachines()
{
    CheckNavSampling();
    CheckKeyRepeatFiltering();
    CheckTransitionBufferFiltering();
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    CheckMenuInteractionStateMachine(canvas);
    gui.End();
}

void TestNavigationRepeatAndCyclicTabs()
{
    CheckNavRepeatCadence();
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    CheckSliderHoldRampAndCoarseStep(canvas);
    MenuFixture fx;
    ui::MenuState st{};
    st.tab_id = kTabIds[0];
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabPrev), {});
    CHECK(st.tab_id == fx.model.tabs.back().id);
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabNext), {});
    CHECK(st.tab_id == "play");

    fx.model.in_subpage = true;
    fx.model.page_layout = ui::PageLayoutKind::Grid;
    fx.model.grid.actions.resize(3U);
    fx.model.grid.cards.resize(1U);
    ShowTestPage(st, "play.save_states");
    st.grid_action = 0;
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabPrev), {});
    CHECK(st.grid_action == 2);
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabNext), {});
    CHECK(st.grid_action == 0);

    RootPage(st);
    fx.model.in_subpage = false;
    fx.model.page_layout = ui::PageLayoutKind::List;
    fx.model.grid = {};
    ui::Model tall;
    InitManualTabs(tall);
    tall[kTabPlay].rows.assign(30U, ui::Action("Item", [] {}));
    int slider_val = 50;
    tall[kTabPlay].rows[0] = ui::Slider(
        "Volume", 0, 100, 10, "%", [&slider_val] { return slider_val; },
        [&slider_val](int v) { slider_val = v; });
    SetTabFocus(st, kTabPlay, 0);
    st.BeginEdit(0, 50);
    CHECK(st.IsEditing());
    const ui::Layout lay = ui::ComputeLayout(canvas, tall, st);
    const ui::Vec2 list_mid{(lay.list_frame.x0 + lay.list_frame.x1) * 0.5F,
                            (lay.list_frame.y0 + lay.list_frame.y1) * 0.5F};
    (void)ui::Update(canvas, tall, st, 0U, {list_mid, false, false, -2.0F});
    CHECK(!st.IsEditing());
    gui.End();
}

void CheckRowsUnique(std::span<const ui::Row> rows, std::string_view where,
                     std::set<std::string>& seen_setting_ids)
{
    std::set<std::string> local_labels;
    for (const ui::Row& r : rows)
    {
        if (r.kind == ui::Row::Kind::Header)
        {
            continue;
        }
        CHECK_MSG(local_labels.insert(r.label).second,
                  "Duplicate row label '" + r.label + "' in " + std::string(where));
        if (!r.setting_id.empty())
        {
            CHECK_MSG(seen_setting_ids.insert(std::string(r.setting_id)).second,
                      "Duplicate setting_id '" + std::string(r.setting_id) + "' in " +
                          std::string(where));
        }
    }
}

void CheckRadialSlotChoicesUnique(const OverlayState& ov)
{
    const SettingSpec* slot_spec = FindSetting("radial.slot_1");
    CHECK(slot_spec != nullptr);
    if (slot_spec == nullptr)
    {
        return;
    }
    std::set<std::string> radial_names;
    std::set<std::string> radial_labels;
    for (const DynamicChoice& c : ov.dynamic_choices.Resolve(*slot_spec))
    {
        CHECK_MSG(radial_names.insert(c.config_name).second,
                  "Duplicate radial config_name: " + c.config_name);
        CHECK_MSG(radial_labels.insert(c.label).second, "Duplicate radial label: " + c.label);
    }
}

void CheckAllSettingsSubViewsUnique(OverlayState& ov, std::set<std::string>& seen_setting_ids)
{
    constexpr std::array<std::string_view, 17> kPages = {
        "gameplay.fixes",    "gameplay.qol",         "gameplay.cheats",    "cheats.rewards",
        "cheats.battle",     "cheats.skills",        "cheats.exploration", "cheats.minigames",
        "cheats.level_lock", "cheats.party_actions", "display.filters",    "display.rendering",
        "display.color",     "display.hud",          "display.atmosphere", "controls.sticks",
        "system.mods",
    };
    ui::Model model{};
    InitManualTabs(model);
    for (const std::string_view page : kPages)
    {
        ui::detail::NavigateMenuPage(ov, page);
        ov.menu.expanders[std::string(page) + ":advanced"] = true;
        ov.menu.expanders[std::string(page) + ":section:Lighting"] = true;
        ov.menu.expanders[std::string(page) + ":section:Shadows"] = true;
        ov.menu.expanders[std::string(page) + ":section:Time & Weather"] = true;
        ov.menu.expanders[std::string(page) + ":section:Color & Surfaces"] = true;
        ui::detail::BuildMenuModel(ov, model);
        CheckRowsUnique(model.sub_rows, "page:" + std::string(page), seen_setting_ids);
    }
    if constexpr (runtime::kSaveStatesEnabled)
    {
        ui::detail::NavigateMenuPage(ov, "gameplay.recovery");
        ov.menu.expanders["gameplay.recovery:advanced"] = true;
        ui::detail::BuildMenuModel(ov, model);
        CheckRowsUnique(model.sub_rows, "page:gameplay.recovery", seen_setting_ids);
    }
}

void TestZeroDuplicateOverlayEntries()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.settings = &settings;
    cfg.offscreen = true;
    cfg.mod_count = [] { return std::size_t{0}; };
    cfg.mod_name = [](std::size_t) { return std::string{}; };
    cfg.mod_enabled = [](std::size_t) { return false; };
    cfg.toggle_mod = [](std::size_t) { return false; };
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.menu.ResetTransientOnClose();

    std::set<std::string> seen_setting_ids;
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    for (int t = 0; t < model.tab_count; ++t)
    {
        CheckRowsUnique(model[static_cast<std::size_t>(t)].rows,
                        "tab:" + model[static_cast<std::size_t>(t)].name, seen_setting_ids);
    }
    CheckAllSettingsSubViewsUnique(ov, seen_setting_ids);
    CheckRadialSlotChoicesUnique(ov);
    controller.Close();
}

void QueueLeftClick(ui::Backend& backend, ui::Vec2 size, ui::Vec2 pos)
{
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = pos.x;
    down.button.y = pos.y;
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    backend.ProcessEvent(down);
    backend.ProcessEvent(up);
    backend.BeginFrame(size);
}

void CheckPocketGuideTitleClickGate(OverlayController& controller, OverlayState& ov,
                                    ui::Backend& backend, const ui::Vec2& size,
                                    const ui::UIFrame& frame, runtime::TitleSettingsRow& last_row)
{
    const ui::Vec2 row_pos{320.0F, 304.0F};
    QueueLeftClick(backend, size, row_pos);
    CHECK(backend.Input().mouse_left_clicked);

    ui::detail::OpenPocketGuide(ov);
    CHECK(ov.mode == OverlayMode::PocketGuide && ov.menu_alpha == 0.0F);
    CHECK(ov.title_settings.confirm_sound_vblanks == 0U);
    CHECK(!backend.Input().mouse_left_clicked);

    ui::detail::CloseAllMenus(ov);
    CHECK(ov.mode == OverlayMode::Hidden && !ov.title_settings.opened &&
          ov.title_settings.selected);
    CHECK(last_row == runtime::TitleSettingsRow::Lit);
    CHECK(ov.title_settings.last_pad == 0U && ov.title_settings.consumed_pad == 0U);
    CHECK(!backend.Input().mouse_left_clicked);

    // Drawing title settings while suppressed must not latch a click even when Hidden and ready.
    QueueLeftClick(backend, size, row_pos);
    ui::detail::DrawTitleSettings(ov, frame, false);
    CHECK(!ov.title_settings.clicked && !ov.title_settings.hovered);

    // Re-enabling input lets a click on the title row latch normally.
    QueueLeftClick(backend, size, row_pos);
    ui::detail::DrawTitleSettings(ov, frame, true);
    CHECK(ov.title_settings.hovered && ov.title_settings.clicked);
    ov.title_settings.clicked = false;
    CHECK(controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U && !ov.title_settings.selected);
}

void TestPocketGuideOverlayTransitionAndTitleMenu()
{
    Gui gui;
    Settings settings;
    runtime::Game game;
    static runtime::TitleMenu s_menu;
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
    s_last_row = runtime::TitleSettingsRow::Hidden;
    game.read_title_menu = [] { return s_menu; };
    game.title_menu_action = [](runtime::TitleMenuAction) {};
    game.show_title_settings = [](runtime::TitleSettingsRow row) { s_last_row = row; };

    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.game = &game;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.boot_phase = BootPhase::Running;

    const ui::Vec2 size{640.0F, 480.0F};
    const auto frame = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, size.x, size.y});
    gui.backend->BeginFrame(size);
    ov.mode = OverlayMode::MainMenu;
    ov.menu_alpha = 1.0F;
    ov.title_settings.opened = true;
    ov.title_settings.confirm_sound_vblanks = 96U;
    ov.title_settings.last_pad = psx::detail::kUp;
    ov.title_settings.consumed_pad = psx::detail::kCross;
    CheckPocketGuideTitleClickGate(controller, ov, *gui.backend, size, frame, s_last_row);
    controller.Close();
}

OverlayConfig MakeReplTestConfig(Settings& settings)
{
    OverlayConfig cfg{};
    cfg.settings = &settings;
    cfg.console_eval_lua = [](std::string_view code) -> std::pair<bool, std::string>
    { return {true, "eval:" + std::string(code)}; };
    cfg.console_script_cmd = [](std::string_view name,
                                std::string_view args) -> std::optional<std::string>
    {
        if (name == "greet")
        {
            return "hello " + std::string(args);
        }
        return std::nullopt;
    };
    cfg.console_script_cmds = []() -> std::vector<std::pair<std::string, std::string>>
    { return {{"greet", "say hi"}}; };
    cfg.console_mods_list = []() -> std::string { return "mods: demo@1.0"; };
    cfg.console_mods_reload = []() -> std::string { return "reloaded 1 script mod(s)"; };
    return cfg;
}

void TestConsoleReplAndScriptCommands()
{
    Settings settings{};
    settings.developer_mode = false;
    OverlayController controller;
    controller.Install(MakeReplTestConfig(settings));
    OverlayState& ov = controller.State();
    ui::ConsoleState con{};

    // Gated off without developer_mode.
    ui::ExecuteConsoleCommand(con, "lua return 1 + 1", ov);
    CHECK(!con.output.empty() && con.output.back().contains("Developer mode"));

    settings.developer_mode = true;
    ui::ExecuteConsoleCommand(con, "lua return 2 + 2", ov);
    CHECK(!con.output.empty() && con.output.back() == "eval:return 2 + 2");
    ui::ExecuteConsoleCommand(con, "mods", ov);
    CHECK(!con.output.empty() && con.output.back() == "mods: demo@1.0");
    ui::ExecuteConsoleCommand(con, "mods reload", ov);
    CHECK(!con.output.empty() && con.output.back() == "reloaded 1 script mod(s)");
    ui::ExecuteConsoleCommand(con, "greet Ryu", ov);
    CHECK(!con.output.empty() && con.output.back() == "hello Ryu");
    ui::ExecuteConsoleCommand(con, "help", ov);
    const bool saw_greet = std::ranges::any_of(con.output, [](const std::string& line)
                                               { return line.contains("greet"); });
    CHECK(saw_greet);

    // Gated off in vanilla/hardcore mode.
    ov.cfg.vanilla = true;
    ui::ExecuteConsoleCommand(con, "lua return 3", ov);
    CHECK(!con.output.empty() && con.output.back().contains("disabled"));
    ui::ExecuteConsoleCommand(con, "mods reload", ov);
    CHECK(!con.output.empty() && con.output.back().contains("disabled"));
    controller.Close();
}

SDL_Event MakeFingerEvent(Uint32 type, SDL_FingerID id, float x, float y) noexcept
{
    SDL_Event ev{};
    ev.type = type;
    ev.tfinger.fingerID = id;
    ev.tfinger.x = x;
    ev.tfinger.y = y;
    return ev;
}

void TestTouchBackendTapDragAndCancel()
{
    const ui::Vec2 screen{1280.0F, 720.0F};
    Gui gui;
    gui.Begin(screen);
    const SDL_Event fdown = MakeFingerEvent(SDL_EVENT_FINGER_DOWN, 42U, 0.5F, 0.5F);
    const SDL_Event fup = MakeFingerEvent(SDL_EVENT_FINGER_UP, 42U, 0.5F, 0.5F);
    SDL_Event synth_down{};
    synth_down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    synth_down.button.which = SDL_TOUCH_MOUSEID;
    synth_down.button.button = SDL_BUTTON_LEFT;
    synth_down.button.x = 640.0F;
    synth_down.button.y = 360.0F;
    SDL_Event synth_up = synth_down;
    synth_up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    gui.backend->ProcessEvent(fdown);
    gui.backend->ProcessEvent(synth_down);
    gui.backend->ProcessEvent(synth_up);
    gui.backend->ProcessEvent(fup);
    gui.backend->BeginFrame(screen);
    CHECK(gui.backend->Input().mouse_left_clicked);
    gui.backend->EndFrame();

    gui.backend->ProcessEvent(MakeFingerEvent(SDL_EVENT_FINGER_DOWN, 99U, 0.5F, 0.6F));
    gui.backend->ProcessEvent(MakeFingerEvent(SDL_EVENT_FINGER_MOTION, 99U, 0.5F, 0.45F));
    gui.backend->ProcessEvent(MakeFingerEvent(SDL_EVENT_FINGER_UP, 99U, 0.5F, 0.45F));
    gui.backend->BeginFrame(screen);
    CHECK(!gui.backend->Input().mouse_left_clicked);
    CHECK(gui.backend->Input().mouse_wheel < -1.0F);
    gui.backend->EndFrame();

    gui.backend->ProcessEvent(fdown);
    gui.backend->ProcessEvent(MakeFingerEvent(SDL_EVENT_FINGER_CANCELED, 42U, 0.5F, 0.5F));
    gui.backend->ProcessEvent(fup);
    gui.backend->BeginFrame(screen);
    CHECK(!gui.backend->Input().mouse_left_clicked);
    gui.backend->EndFrame();
    gui.End();
}

void TestTouchGamepadFeaturesAndScroll()
{
    using platform::TouchControl;
    using platform::TouchLayout;
    using platform::TouchLayoutInput;
    using platform::TouchPadController;
    using platform::TouchStickMode;

    const ui::Vec2 screen{1280.0F, 720.0F};
    const TouchLayout compact =
        TouchLayout::Place(TouchLayoutInput{.size = screen, .shortcuts = true, .layout_preset = 0});
    const TouchLayout standard =
        TouchLayout::Place(TouchLayoutInput{.size = screen, .shortcuts = true, .layout_preset = 1});
    const TouchLayout big = TouchLayout::Place(
        TouchLayoutInput{.size = screen, .shortcuts = true, .scale = 1.25F, .layout_preset = 1});
    CHECK(compact.Rect(TouchControl::DPad).y1 < standard.Rect(TouchControl::DPad).y1);
    CHECK(big.size >= standard.size);

    TouchPadController pad;
    pad.Configure(TouchLayoutInput{.size = screen, .shortcuts = true});
    pad.SetStickMode(TouchStickMode::Analog);
    pad.SetOpacity(0.75F);
    CHECK(std::fabs(pad.BaseOpacity() - 0.75F) < 0.001F);
    const ui::Rect dpad = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad.x1 - 6.0F, dpad.Centre().y}));
    pad.Latch();
    CHECK(pad.State().left_x > 0.5F && pad.StickOffset().x > 0.5F);
    CHECK(pad.TakeTactilePulse() && !pad.TakeTactilePulse());
    pad.FingerUp(1U);

    CHECK(pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Cross).Centre()));
    CHECK(pad.TakeTactilePulse() && pad.Pressed(TouchControl::Cross));
    pad.FingerMove(2U, pad.Layout().Rect(TouchControl::Circle).Centre());
    CHECK(!pad.Pressed(TouchControl::Cross) && pad.Pressed(TouchControl::Circle));
    CHECK(pad.TakeTactilePulse());
    pad.FingerUp(2U);

    pad.SetGamepadConnected(true);
    pad.TickFade(0.125F);
    CHECK(pad.EffectiveOpacity() > 0.0F && pad.EffectiveOpacity() < pad.BaseOpacity());
    pad.TickFade(0.25F);
    CHECK(pad.EffectiveOpacity() == 0.0F);
    pad.SetGamepadConnected(false);
    CHECK(std::fabs(pad.EffectiveOpacity() - pad.BaseOpacity()) < 0.001F);

    TestTouchBackendTapDragAndCancel();
}

runtime::DevRoomHUDSnapshot MakeSampleDevRoomHUD()
{
    runtime::DevRoomHUDSnapshot snap{};
    snap.in_dev_room = true;
    snap.phase = runtime::DevRoomPhase::GrandHall;
    snap.active_room_id = runtime::kDevRoomGrandHallID;
    snap.player_x = 24;
    snap.player_y = 60;
    snap.active_wing = 8;
    std::snprintf(snap.wing_name, sizeof(snap.wing_name), "Modder Wing");
    std::snprintf(snap.room_name, sizeof(snap.room_name), "Grand Hall");
    snap.wing_color = 0x52B5D9FFU;
    snap.nearby_station_index = 8;
    std::snprintf(snap.nearby_label, sizeof(snap.nearby_label), "Modder Wing");
    std::snprintf(snap.nearby_detail, sizeof(snap.nearby_detail),
                  "Luau and native extension rows and stations.");
    snap.return_pad_x = 50;
    snap.return_pad_y = 40;
    constexpr std::array<std::pair<int, int>, 9> kCoords = {
        {{50, 36}, {50, 20}, {75, 40}, {25, 40}, {50, 61}, {25, 20}, {75, 20}, {75, 61}, {25, 61}}};
    for (int i = 0; i < 9; ++i)
    {
        auto& st = snap.stations[i];
        st.x = kCoords[static_cast<std::size_t>(i)].first;
        st.y = kCoords[static_cast<std::size_t>(i)].second;
        st.is_modder = false;
    }
    snap.stations[9].x = 19;
    snap.stations[9].y = 57;
    snap.stations[9].is_modder = true;
    snap.station_count = 10;
    constexpr std::uint32_t kCombatRedRgba = 0xC45B4BFFU;
    constexpr std::uint32_t kWorldEmeraldRgba = 0x47A37DFFU;
    snap.doorways[0] = {82, 40, 1, kCombatRedRgba, false, false, "Combat & Enemy Lab"};
    snap.doorways[1] = {50, 15, 9, kWorldEmeraldRgba, false, true, "Retail Area Preview"};
    snap.doorway_count = 2;
    return snap;
}

runtime::DevRoomHUDSnapshot MakeSampleSubRoomHUD()
{
    runtime::DevRoomHUDSnapshot snap{};
    snap.in_dev_room = true;
    snap.phase = runtime::DevRoomPhase::SubRoom;
    snap.active_room_id = 1;
    snap.return_wing = 2;
    snap.player_x = 50;
    snap.player_y = 50;
    snap.active_wing = 2;
    std::snprintf(snap.wing_name, sizeof(snap.wing_name), "Combat & Enemy Lab");
    std::snprintf(snap.room_name, sizeof(snap.room_name), "Combat & Enemy Lab");
    std::snprintf(snap.room_subtitle, sizeof(snap.room_subtitle),
                  "Bosses, encounters, battle reveal & auto-return");
    constexpr std::uint32_t kCombatRedRgba = 0xC45B4BFFU;
    constexpr std::uint32_t kReturnBeaconRgba = 0xE0EBF8FFU;
    snap.wing_color = kCombatRedRgba;
    snap.has_return_doorway = true;
    snap.return_doorway_x = 50;
    snap.return_doorway_y = 53;
    snap.return_pad_x = 50;
    snap.return_pad_y = 53;
    std::snprintf(snap.nearby_label, sizeof(snap.nearby_label), "Return Doorway");
    std::snprintf(snap.nearby_detail, sizeof(snap.nearby_detail),
                  "Step on pad to return to Grand Hall");
    snap.stations[0] = {38, 32, 2, false, "Boss Encounters", "Launch scripted bosses"};
    snap.stations[1] = {50, 32, 2, false, "Enemy Catalog", "Inspect stats & drops"};
    snap.stations[2] = {62, 32, 0, false, "Battle Controls", "Toggle battle reveal"};
    snap.station_count = 3;
    snap.doorways[0] = {50, 53, 0, kReturnBeaconRgba, true, false, "Return to Grand Hall"};
    snap.doorway_count = 1;
    return snap;
}

void TestDevRoomHUDRendersProbes()
{
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    gui.Begin(size);
    const runtime::DevRoomHUDSnapshot snap = MakeSampleDevRoomHUD();
    ui::Probe probe;
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    HUDScene scene{};
    scene.dev_room_hud = &snap;
    DrawHUDScene(canvas, scene);
    gui.End();

    auto find_probe = [&](std::string_view name) -> const ui::ProbeItem*
    {
        for (const ui::ProbeItem& item : probe.items)
        {
            if (item.name == name)
            {
                return &item;
            }
        }
        return nullptr;
    };
    const ui::ProbeItem* minimap = find_probe("dev-room-minimap");
    const ui::ProbeItem* nameplate = find_probe("dev-room-nameplate");
    const ui::ProbeItem* quickbar = find_probe("dev-room-quickbar");
    CHECK(minimap != nullptr);
    CHECK(nameplate != nullptr);
    CHECK(quickbar != nullptr);
    if (minimap != nullptr && nameplate != nullptr)
    {
        CHECK(nameplate->rect.x1 <= minimap->rect.x0);
    }
    if (const char* dir = std::getenv("TEST_UI_SHOTS"))
    {
        gui.Begin(size);
        DrawHUDScene(ui::Canvas(gui.backend.get(), frame), scene);
        Shot(dir, "dev_room_hud", gui.backend.get(), size);
        gui.End();

        const runtime::DevRoomHUDSnapshot sub_snap = MakeSampleSubRoomHUD();
        HUDScene sub_scene{};
        sub_scene.dev_room_hud = &sub_snap;
        gui.Begin(size);
        DrawHUDScene(ui::Canvas(gui.backend.get(), frame), sub_scene);
        Shot(dir, "dev_room_subroom_hud", gui.backend.get(), size);
        gui.End();
    }
}

InspectorSnapshot MakeDevInspectorFixture()
{
    InspectorSnapshot snap{};
    snap.fps = 60.0F;
    snap.frame_ms = 16.4F;
    snap.frame_index = 1234U;
    snap.gpu_batches = 42U;
    snap.gpu_tris = 1890U;
    snap.gpu_hazards = 1U;
    snap.frametime_samples_ms = {15.8F, 16.2F, 16.6F, 16.1F, 17.5F, 16.3F, 16.0F, 16.4F};
    snap.subsystems.push_back({"Frame", 12.1F, 15.8F, 16.9F, 18.2F, 120U, 0U});
    snap.subsystems.push_back({"Gpu", 3.4F, 4.9F, 5.8F, 6.4F, 42U, 65536U});
    snap.sections.push_back({"Session", {{"frame", "1234"}, {"area", "190"}, {"module_gen", "2"}}});
    snap.entities.push_back({0U, "Ryu", "(120, 84)", "active", "sheet 4"});
    snap.entities.push_back({1U, "Nina", "(136, 88)", "active", "sheet 7"});
    snap.watchers.push_back({ReloadCategory::Shaders, true, true, 1U, 3U, true, "ok", 100U});
    snap.recent_reloads.push_back({ReloadCategory::Shaders, true, 100U, 12U, "reloaded 2"});
    return snap;
}

void CaptureDevOverlayShots(OverlayState& ov, const ui::ConsoleState& con,
                            const InspectorSnapshot& snap)
{
    const char* dir = std::getenv("TEST_UI_SHOTS");
    if (dir == nullptr)
    {
        return;
    }
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    gui.Begin(size);
    const ui::Canvas c(gui.backend.get(), frame);
    ui::DrawDevProfilerHUD(c, ov.dev_hud, snap, ui_theme);
    ui::DrawDevInspectorPanel(c, ov.dev_hud, snap, ui_theme);
    Shot(dir, "dev_profiler_inspector", gui.backend.get(), size);
    gui.End();
    gui.Begin(size);
    ui::DrawConsole(ui::Canvas(gui.backend.get(), frame), con, ui::Device::Keyboard, ov.bindings,
                    ui_theme);
    Shot(dir, "dev_console", gui.backend.get(), size);
    gui.End();
}

void TestDevModeConsoleTabAndOverlays()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayConfig cfg{};
    cfg.settings = &settings;
    cfg.dev_reload = [](std::string_view target) -> std::pair<bool, std::string>
    { return {true, std::string("reloaded:") + std::string(target)}; };
    cfg.dev_watch_cmd = [](std::string_view args) -> std::string
    { return std::string("watch:") + std::string(args); };
    const InspectorSnapshot snap = MakeDevInspectorFixture();
    cfg.read_dev_inspector = [&snap]() { return InspectorSnapshot(snap); };

    OverlayController controller;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ui::ConsoleState con{};
    con.input = "prof";
    ui::TextInputEvent tab_ev{};
    tab_ev.tab = true;
    (void)ui::UpdateConsole(con, tab_ev, 0U, ov);
    CHECK(con.input == "profiler");
    ui::ExecuteConsoleCommand(con, "reload shaders", ov);
    CHECK(!con.output.empty() && con.output.back().contains("reloaded:shaders"));
    ui::ExecuteConsoleCommand(con, "watch status", ov);
    CHECK(!con.output.empty() && con.output.back().contains("watch:status"));
    ui::ExecuteConsoleCommand(con, "find volume", ov);
    CHECK(!con.output.empty());
    ui::ExecuteConsoleCommand(con, "profiler on", ov);
    CHECK(ov.dev_hud.profiler_visible);
    ui::ExecuteConsoleCommand(con, "inspector on", ov);
    CHECK(ov.dev_hud.inspector_visible);
    CaptureDevOverlayShots(ov, con, snap);
    controller.Close();
}

bool HasFooterHint(std::span<const ui::HintSpec> hints, std::string_view label,
                   const char* literal = nullptr) noexcept
{
    return std::ranges::any_of(
        hints,
        [label, literal](const ui::HintSpec& h)
        {
            return label == h.label &&
                   (literal == nullptr ||
                    (h.literal != nullptr && std::string_view(h.literal) == literal));
        });
}

void CheckBreadcrumbHeaderAndProbes()
{
    ui::Model model{};
    InitManualTabs(model);
    model.in_subpage = true;
    model.sub_breadcrumb = "Gameplay > Cheats & Assists";
    model.sub_title = "Combat & Survival";
    std::array<char, 128> buf{};
    CHECK(ui::FormatSubpageBreadcrumb(model, buf) ==
          "Gameplay > Cheats & Assists > Combat & Survival");
    model.sub_breadcrumb.clear();
    CHECK(ui::FormatSubpageBreadcrumb(model, buf) == "Combat & Survival");
    model.sub_breadcrumb = "Display > Atmosphere";
    model.sub_title.clear();
    CHECK(ui::FormatSubpageBreadcrumb(model, buf) == "Display > Atmosphere");

    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    const Keybindings bindings = DefaultKeybindings();
    ui::MenuState st{};
    model.sub_title = "Saves";
    model.sub_breadcrumb = "Play";
    model.page_layout = ui::PageLayoutKind::Grid;
    model.grid.cards.push_back(ui::GridCard{.id = "slot1", .title = "Slot 1", .occupied = true});
    ui::Probe grid_probe_buf;
    gui.Begin(size);
    ui::Draw(ui::Canvas(gui.backend.get(), frame, &grid_probe_buf), model, st, ui::Device::Xbox,
             bindings, 1.0F, "BOF3", ui_theme);
    const bool grid_probe = std::ranges::any_of(
        grid_probe_buf.items, [](const ui::ProbeItem& p)
        { return p.kind == ui::ProbeKind::Label && p.name == "subpage-breadcrumb"; });
    gui.End();
    CHECK(grid_probe);

    model.page_layout = ui::PageLayoutKind::Custom;
    model.custom_draw = [](const ui::Canvas&, const ui::Rect&, const ui::UITheme&) {};
    ui::Probe custom_probe_buf;
    gui.Begin(size);
    ui::Draw(ui::Canvas(gui.backend.get(), frame, &custom_probe_buf), model, st, ui::Device::Xbox,
             bindings, 1.0F, "BOF3", ui_theme);
    const bool custom_probe = std::ranges::any_of(
        custom_probe_buf.items, [](const ui::ProbeItem& p)
        { return p.kind == ui::ProbeKind::Label && p.name == "subpage-breadcrumb"; });
    gui.End();
    CHECK(custom_probe);
}

void SetFrameCursor(ui::MenuState& st, int row, std::string_view key, float scroll)
{
    ui::PageFrame& frame = st.CurrentFrame();
    frame.focus_index = row;
    frame.focus_key = std::string(key);
    frame.scroll = scroll;
}

bool FrameMatches(const ui::MenuState& st, std::string_view page, int row, std::string_view key,
                  float scroll) noexcept
{
    const ui::PageFrame& f = st.CurrentFrame();
    return f.page_id == page && f.focus_index == row && f.focus_key == key && f.scroll == scroll;
}

void CheckPerPageCursorAndScrollMemory()
{
    constexpr int kPlayRow = 3;
    constexpr float kPlayScroll = 64.0F;
    constexpr int kSubRow = 2;
    constexpr float kSubScroll = 48.0F;
    constexpr int kNestedRow = 4;
    constexpr float kNestedScroll = 96.0F;
    constexpr int kDisplayRow = 1;
    constexpr float kDisplayScroll = 24.0F;

    ui::MenuState st{};
    st.SetTab("play", "play");
    SetFrameCursor(st, kPlayRow, "play.row3", kPlayScroll);
    st.PushPage("gameplay.cheats");
    SetFrameCursor(st, kSubRow, "cheats.battle", kSubScroll);
    st.PushPage("cheats.battle");
    SetFrameCursor(st, kNestedRow, "cheats.rng_mode", kNestedScroll);
    CHECK(st.PopPage() &&
          FrameMatches(st, "gameplay.cheats", kSubRow, "cheats.battle", kSubScroll));
    CHECK(st.PopPage() && FrameMatches(st, "play", kPlayRow, "play.row3", kPlayScroll));
    st.SetTab("display", "display");
    SetFrameCursor(st, kDisplayRow, "display.filters", kDisplayScroll);
    st.SetTab("play", "play");
    CHECK(FrameMatches(st, "play", kPlayRow, "play.row3", kPlayScroll));
    st.PushPage("gameplay.cheats");
    CHECK(FrameMatches(st, "gameplay.cheats", kSubRow, "cheats.battle", kSubScroll));
    st.SetTab("display", "display");
    CHECK(FrameMatches(st, "display", kDisplayRow, "display.filters", kDisplayScroll));
    st.ClearHistory();
    st.SetTab("play", "play");
    CHECK(FrameMatches(st, "play", 0, "", 0.0F));
}

void CheckEditingAndSearchFooterHints(ui::Model& model, ui::MenuState& st, int slider)
{
    std::array<ui::HintSpec, ui::kMaxMenuFooterHints> hints{};
    st.CurrentFrame().focus_index = 1;
    st.BeginEdit(1, slider);
    const std::size_t pad_n = ui::BuildFooterHints(hints, model, st, ui::Device::Xbox);
    CHECK(HasFooterHint(std::span(hints).first(pad_n), "Done") &&
          HasFooterHint(std::span(hints).first(pad_n), "Change") &&
          HasFooterHint(std::span(hints).first(pad_n), "Coarse") &&
          HasFooterHint(std::span(hints).first(pad_n), "Accelerate", "Hold") &&
          HasFooterHint(std::span(hints).first(pad_n), "Cancel"));
    const std::size_t kb_n = ui::BuildFooterHints(hints, model, st, ui::Device::Keyboard);
    CHECK(HasFooterHint(std::span(hints).first(kb_n), "Coarse", "Shift") &&
          HasFooterHint(std::span(hints).first(kb_n), "Accelerate", "Hold"));
    st.ClearEdit();
    model.in_subpage = true;
    model.page_layout = ui::PageLayoutKind::Search;
    st.search_typing = true;
    const std::size_t search_n = ui::BuildFooterHints(hints, model, st, ui::Device::Xbox);
    CHECK(search_n == 2U && HasFooterHint(std::span(hints).first(search_n), "Browse") &&
          HasFooterHint(std::span(hints).first(search_n), "Cancel"));
}

void CheckDynamicRowAwareFooterHints()
{
    bool flag = false;
    int choice = 0;
    int slider = 50;
    int number = 5;
    ui::Model model{};
    InitManualTabs(model);
    ui::Row search_row = ui::Action("Search Settings", [] {});
    search_row.id = "action:search";
    model[kTabPlay].rows = {
        ui::Toggle("Toggle Item", flag),
        ui::Slider(
            "Slider Item", 0, 100, 5, "%", [&slider] { return slider; },
            [&slider](int v) { slider = v; }),
        ui::Choice(
            "Choice Item", {"A", "B"}, [&choice] { return choice; },
            [&choice](int v) { choice = v; }),
        ui::Number(
            "Number Item", 0, 10, 1, "", [&number] { return number; },
            [&number](int v) { number = v; }),
        ui::Expander("Group Item", false, [] {}),
        ui::Expander("Open Group", true, [] {}),
        ui::LinkRow("Submenu Item", "display.filters"),
        ui::Action("Run Item", [] {}),
        std::move(search_row),
    };
    ui::MenuState st{};
    st.SetTab("play", "play");
    std::array<ui::HintSpec, ui::kMaxMenuFooterHints> hints{};
    constexpr std::array<std::string_view, 9> kExpected = {
        "Toggle", "Adjust", "Choose", "Edit", "Expand", "Collapse", "Open", "Select", "Search",
    };
    for (std::size_t i = 0U; i < kExpected.size(); ++i)
    {
        st.ClearEdit();
        st.CurrentFrame().focus_index = static_cast<int>(i);
        const std::size_t n = ui::BuildFooterHints(hints, model, st, ui::Device::Xbox);
        CHECK_MSG(HasFooterHint(std::span(hints).first(n), kExpected[i]),
                  "Expected footer hint: " + std::string(kExpected[i]));
    }
    CheckEditingAndSearchFooterHints(model, st, slider);
}

const ui::Row* FindLinkByPage(const ui::Model& model, std::string_view tab_id,
                              std::string_view page_id) noexcept
{
    const int tab = model.TabIndex(tab_id);
    if (tab < 0)
    {
        return nullptr;
    }
    const auto& rows = model[static_cast<std::size_t>(tab)].rows;
    const auto it = std::ranges::find(rows, page_id, &ui::Row::link_page);
    return it == rows.end() ? nullptr : &*it;
}

void CheckSubmenuModifiedBadgesAndSectionReset()
{
    Settings settings{};
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.settings = &settings;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const ui::Row* rendering_link = FindLinkByPage(model, "display", "display.rendering");
    CHECK(rendering_link != nullptr && rendering_link->detail && rendering_link->detail().empty());
    settings.texture_scale = 2;
    ui::detail::BuildMenuModel(ov, model);
    rendering_link = FindLinkByPage(model, "display", "display.rendering");
    CHECK(rendering_link != nullptr && rendering_link->detail &&
          rendering_link->detail() == "1 modified");
    const ui::Row* sticks_link = FindLinkByPage(model, "controls", "controls.sticks");
    CHECK(sticks_link != nullptr && sticks_link->detail && sticks_link->detail().empty());
    ov.bindings.sticks.left_deadzone = 0.35F;
    sticks_link = FindLinkByPage(model, "controls", "controls.sticks");
    CHECK(sticks_link != nullptr && sticks_link->detail && sticks_link->detail() == "1 modified");
    ui::detail::NavigateMenuPage(ov, "display.rendering");
    ui::detail::BuildMenuModel(ov, model);
    const auto reset_it =
        std::ranges::find(model.sub_rows, "action:reset_display.rendering", &ui::Row::id);
    CHECK(reset_it != model.sub_rows.end() && !reset_it->confirm.empty());
    reset_it->run();
    CHECK(settings.texture_scale == Settings{}.texture_scale);
    ui::detail::NavigateMenuPage(ov, "controls.sticks");
    ui::detail::BuildMenuModel(ov, model);
    const auto reset_sticks =
        std::ranges::find(model.sub_rows, "action:reset_controls.sticks", &ui::Row::id);
    CHECK(reset_sticks != model.sub_rows.end() && !reset_sticks->confirm.empty());
    reset_sticks->run();
    CHECK(ov.bindings.sticks == StickConfig{});
    controller.Close();
}

void CheckExpanderRowInput(OverlayState& ov, const ui::Canvas& canvas)
{
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto adv = std::ranges::find(model.sub_rows, "ui.advanced", &ui::Row::id);
    CHECK(adv != model.sub_rows.end());
    if (adv == model.sub_rows.end())
    {
        return;
    }
    CHECK(!adv->expanded);
    CHECK(adv->detail && adv->detail().contains("setting"));
    ov.menu.CurrentFrame().focus_index = static_cast<int>(adv - model.sub_rows.begin());
    const ui::Result open_res = ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Right),
                                           ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(open_res == ui::Result::Changed);
    CHECK(ov.menu.IsExpanderOpen("display.rendering:advanced", false));
    ui::detail::BuildMenuModel(ov, model);
    const ui::Result close_res = ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Left),
                                            ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(close_res == ui::Result::Changed);
    CHECK(!ov.menu.IsExpanderOpen("display.rendering:advanced", false));
    ui::detail::BuildMenuModel(ov, model);
    (void)ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Left), ui::Mouse{},
                     ui::detail::ActiveTheme(ov));
    CHECK(!ov.menu.HasSubPage());
}

void CheckExpanderResetAndInput()
{
    Settings settings{};
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.settings = &settings;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    Gui gui;
    const ui::UIFrame frame = ui::MakeFrame(ui::Vec2{1280.0F, 720.0F}, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, nullptr);

    // 1. Expanding Advanced on a subpage resets when popped and re-entered.
    ov.menu.SetTab("display", "display");
    ov.menu.PushPage("display.rendering");
    CHECK(!ov.menu.IsExpanderOpen("display.rendering:advanced", false));
    ov.menu.ToggleExpander("display.rendering:advanced", false);
    CHECK(ov.menu.IsExpanderOpen("display.rendering:advanced", false));
    CHECK(ov.menu.PopPage());
    CHECK(!ov.menu.IsExpanderOpen("display.rendering:advanced", false));
    ov.menu.PushPage("display.rendering");
    CHECK(!ov.menu.IsExpanderOpen("display.rendering:advanced", false));

    // 2. Advanced expander shows setting count detail and responds to Right/Left.
    CheckExpanderRowInput(ov, canvas);

    // 3. Switching tabs clears section expanders and resets Atmosphere defaults.
    ui::detail::NavigateMenuPage(ov, "display.atmosphere");
    ov.menu.ToggleExpander("display.atmosphere:section:Time & Weather", false);
    CHECK(ov.menu.IsExpanderOpen("display.atmosphere:section:Time & Weather", false));
    ov.menu.SetTab("audio", "audio");
    CHECK(!ov.menu.IsExpanderOpen("display.atmosphere:section:Time & Weather", false));

    // 4. Section resets clear only their targeted atmosphere section.
    settings.weather = 5;
    settings.depth_fog = true;
    settings.color_grade = 6;
    settings.surface_sheen = true;
    settings.depth_of_field = true;
    ui::detail::ResetSettingsSection(ov, "display.atmosphere", "Time & Weather",
                                     "Time & Weather reset");
    CHECK(settings.weather == 0 && !settings.depth_fog);
    CHECK(settings.color_grade == 6 && settings.surface_sheen && settings.depth_of_field);
    ui::detail::ResetSettingsSection(ov, "display.atmosphere", "Color & Surfaces",
                                     "Color & Surfaces reset");
    CHECK(settings.color_grade == 0 && !settings.surface_sheen && !settings.depth_of_field);

    controller.Close();
}

void TestMenuGamerUXPolish()
{
    CheckBreadcrumbHeaderAndProbes();
    CheckPerPageCursorAndScrollMemory();
    CheckDynamicRowAwareFooterHints();
    CheckSubmenuModifiedBadgesAndSectionReset();
    CheckExpanderResetAndInput();
}

void RunInputAndTouchTests()
{
    TestTouchControlsDrawMatchesHitTest();
    TestTouchGamepadFeaturesAndScroll();
    TestDevRoomHUDRendersProbes();
    TestDevModeConsoleTabAndOverlays();
    TestFontAtlasCacheFitAndDirtyRect();
    TestPerCharLevelLockAndQolToggles();
    TestHardcoreAndVanillaLockout();
    TestPocketGuideCodexAndLocalReader();
    TestPocketGuideOverlayTransitionAndTitleMenu();
    TestNavigationRepeatAndCyclicTabs();
    TestNavigationStateMachines();
    TestZeroDuplicateOverlayEntries();
    TestConsoleReplAndScriptCommands();
    TestMenuGamerUXPolish();
}

}
}

int main()
{
    runtime::test::RunCoreOverlayTests();
    runtime::test::RunInteractionAndThemeTests();
    runtime::test::RunInputAndTouchTests();
    if (const char* dir = std::getenv("TEST_UI_SHOTS"))
    {
        runtime::test::TakeScreenshots(dir);
    }
    return runtime::test::s_failures == 0 ? 0 : 1;
}
