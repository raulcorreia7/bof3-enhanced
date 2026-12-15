#pragma once

#include "ui/toolkit/canvas.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ui
{

class Localization;

enum class SubViewKind : std::uint8_t
{
    None = 0,
    SaveStates = 1,
    Boosters = 2,
    GamepadBindings = 3,
    KeyboardBindings = 4,
    MemoryCards = 5,
    RadialSlots = 6,
    GameplaySettings,
    RecoverySettings,
    SessionActions,
    DisplayFilters,
    TextureSettings,
    DisplayColor,
    DisplayHud,
    SoundOutput,
    SoundBehavior,
    StickSettings,
    SearchSettings,
    Mods,
    ModStore,
    GameFixes,
    QualityOfLife,
    PartyEditor,
    StartupSettings,
    DisplayExperimental,
    CheatsRewards,
    CheatsBattle,
    CheatsSkills,
    CheatsExploration,
    CheatsMinigames,
    CheatsLevelLock,
    CheatsPartyActions,
};

struct Row
{
    enum class Kind : std::uint8_t
    {
        Value,
        Action,
        Expander,
        SubView,
        Header,
    };

    Kind kind = Kind::Action;
    std::string label;
    std::string help;
    std::string badge;
    int min = 0;
    int max = 1;
    int step = 1;
    bool slider = false;
    bool toggle = false;
    bool expanded = false;
    std::function<int()> get;
    std::function<void(int)> set;
    std::vector<std::string> options;
    std::function<std::string(int)> fmt;
    std::function<std::string()> detail;
    std::function<void()> run;
    std::function<void()> secondary_run;
    std::string secondary_label;
    std::string confirm;
    std::string_view setting_id;

    [[nodiscard]] bool Focusable() const { return kind != Kind::Header; }

    [[nodiscard]] bool IsToggle() const noexcept { return kind == Kind::Value && toggle; }

    [[nodiscard]] bool IsEditableValue() const noexcept
    {
        return kind == Kind::Value && !toggle && static_cast<bool>(get) && static_cast<bool>(set);
    }

    [[nodiscard]] std::string ValueText(int v) const;
};

inline constexpr std::size_t kDefaultMenuTabs = 5U;
inline constexpr std::size_t kMaxMenuTabs = 6U;
inline constexpr std::size_t kSaveGridCols = 5U;
inline constexpr std::size_t kSaveGridRows = 2U;
inline constexpr std::size_t kSaveGridSlots = kSaveGridCols * kSaveGridRows;
inline constexpr std::size_t kSceneGroupCount = 4U;
inline constexpr std::size_t kCheatGroupCount = 6U;

struct SaveGridSlot
{
    int slot = 1;
    bool occupied = false;
    bool corrupted = false;
    bool active = false;
    std::string timestamp;
    TextureHandle thumbnail = kInvalidTexture;
};

struct Tab
{
    std::string name;
    std::string help;
    std::vector<Row> rows;
};

struct Model
{
    std::array<Tab, kMaxMenuTabs> tabs{};
    int tab_count = static_cast<int>(kDefaultMenuTabs);
    bool vanilla = false;
    const Localization* localization = nullptr;
    std::string sub_title;
    std::string sub_breadcrumb;
    std::vector<Row> sub_rows;
    std::array<SaveGridSlot, kSaveGridSlots> save_grid{};
    std::function<void(int slot, int action)> save_grid_run;
    std::function<void()> open_search;

    [[nodiscard]] Tab& operator[](std::size_t idx) { return tabs[idx]; }

    [[nodiscard]] const Tab& operator[](std::size_t idx) const { return tabs[idx]; }
};

struct MenuState
{
    int tab = 0;
    bool in_tabs = false;
    bool search_typing = false;
    std::string search_query;
    std::array<int, kMaxMenuTabs> focus{};
    std::array<float, kMaxMenuTabs> scroll{};
    std::array<bool, kMaxMenuTabs> advanced_open{};
    std::array<bool, kSceneGroupCount> scene_groups{true, true, false, false};
    std::array<bool, kCheatGroupCount> cheat_groups{true, false, false, false, false, false};
    SubViewKind sub_view = SubViewKind::None;
    SubViewKind parent_sub_view = SubViewKind::None;

    struct SubViewFrame
    {
        SubViewKind kind = SubViewKind::None;
        int focus = 0;
        float scroll = 0.0F;
    };

    std::vector<SubViewFrame> sub_stack;

    struct ModPage
    {
        std::size_t pack;
        std::string key;
        int focus;
        float scroll;
    };

    std::vector<ModPage> mod_pages;
    int editing_row = -1;
    int edit_initial_value = 0;
    int step_multiplier = 1;
    int sub_focus = 0;
    float sub_scroll = 0.0F;
    int parent_sub_focus = 0;
    float parent_sub_scroll = 0.0F;
    int save_action = 0;
    bool dialog = false;
    int dialog_btn = 0;
    std::string dialog_text;
    std::function<void()> dialog_run;
    Vec2 last_mouse{-1.0F, -1.0F};

    [[nodiscard]] bool IsEditing() const noexcept { return editing_row >= 0; }

    [[nodiscard]] bool IsEditingRow(int index) const noexcept { return editing_row == index; }

    void BeginEdit(int index, int initial_value) noexcept
    {
        editing_row = index;
        edit_initial_value = initial_value;
    }

    void ClearEdit() noexcept
    {
        editing_row = -1;
        edit_initial_value = 0;
    }

    void SyncParentFromStack() noexcept
    {
        if (sub_stack.empty())
        {
            parent_sub_view = SubViewKind::None;
            parent_sub_focus = 0;
            parent_sub_scroll = 0.0F;
            return;
        }
        parent_sub_view = sub_stack.back().kind;
        parent_sub_focus = sub_stack.back().focus;
        parent_sub_scroll = sub_stack.back().scroll;
    }

    void ShowSubView(SubViewKind kind, SubViewKind parent = SubViewKind::None)
    {
        mod_pages.clear();
        ClearEdit();
        in_tabs = false;
        search_typing = false;
        if (kind == SubViewKind::None)
        {
            sub_stack.clear();
            sub_view = SubViewKind::None;
            sub_focus = 0;
            sub_scroll = 0.0F;
            SyncParentFromStack();
            return;
        }
        if (!sub_stack.empty() && kind == sub_stack.back().kind)
        {
            const SubViewFrame prev = sub_stack.back();
            sub_stack.pop_back();
            sub_view = prev.kind;
            sub_focus = prev.focus;
            sub_scroll = prev.scroll;
            SyncParentFromStack();
            return;
        }
        if (parent != SubViewKind::None && parent == sub_view)
        {
            sub_stack.push_back({sub_view, sub_focus, sub_scroll});
        }
        else
        {
            sub_stack.clear();
            if (parent != SubViewKind::None)
            {
                sub_stack.push_back({parent, 0, 0.0F});
            }
        }
        sub_view = kind;
        sub_focus = 0;
        sub_scroll = 0.0F;
        SyncParentFromStack();
    }

    void PopSubView()
    {
        ShowSubView(sub_stack.empty() ? SubViewKind::None : sub_stack.back().kind);
    }

    void ResetTransientOnClose()
    {
        ShowSubView(SubViewKind::None);
        step_multiplier = 1;
        search_query.clear();
        advanced_open.fill(false);
        save_action = 0;
        dialog = false;
        dialog_run = {};
    }
};

struct Mouse
{
    Vec2 pos{-1.0F, -1.0F};
    bool clicked = false;
    bool right_clicked = false;
    float wheel = 0.0F;
    Vec2 press_pos{-1.0F, -1.0F};

    [[nodiscard]] bool ClickedIn(const Rect& r) const noexcept
    {
        return clicked && r.Contains(pos) && (press_pos.x < 0.0F || r.Contains(press_pos));
    }
};

struct RowBox
{
    int index = 0;
    Rect row;
    Rect label;
    Rect value;
    Rect arrow_l;
    Rect arrow_r;
    Rect track;
    float divider_x = 0.0F;
};

struct Layout
{
    Rect panel;
    Rect rail;
    Rect list;
    Rect list_frame;
    Rect row_area;
    Rect scrollbar;
    Rect help_bar;
    Rect footer;
    Rect back;
    std::array<Rect, kMaxMenuTabs> tabs{};
    std::vector<RowBox> rows;
    std::array<Rect, kSaveGridSlots> save_cards{};
    std::array<Rect, 3> save_action_btns{};
    Rect focused_rect{};
    float font = 16.0F;
    float content_h = 0.0F;
    float value_col_w = 0.0F;
    float slider_track_w = 0.0F;
    Rect dialog;
    std::array<Rect, 2> dialog_btn{};
    std::vector<std::string> dialog_lines;
};

enum class Result : std::uint8_t
{
    None,
    Changed,
    Close,
};

[[nodiscard]] Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st,
                                   const theme::UiTheme& ui_theme = theme::MakeNeutralTheme());
Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse,
              const theme::UiTheme& ui_theme = theme::MakeNeutralTheme(),
              machine::SkinSfxId* sfx_out = nullptr);
void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const theme::UiTheme& ui_theme = theme::MakeNeutralTheme());

[[nodiscard]] Row Toggle(std::string label, bool& value, std::string help = {});
[[nodiscard]] Row Choice(std::string label, std::vector<std::string> options,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Slider(std::string label, int min, int max, int step, std::string unit,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Action(std::string label, std::function<void()> run,
                         std::function<std::string()> detail = {}, std::string confirm = {},
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Expander(std::string label, bool expanded, std::function<void()> toggle,
                           std::string help = {});
[[nodiscard]] Row SubViewRow(std::string label, std::function<void()> open,
                             std::function<std::string()> detail = {}, std::string help = {});
[[nodiscard]] Row Header(std::string label);

} // namespace engine::ui
