#pragma once

#include "engine/ui/toolkit/theme.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
struct Keybindings;
}

namespace ui
{

class Canvas;
struct HintSpec;
class Localization;
struct Layout;
using NavMask = std::uint16_t;

inline constexpr std::size_t kMaxMenuTabs = 6U;
inline constexpr std::size_t kDefaultGridColumns = 5U;
inline constexpr std::size_t kMaxMenuFooterHints = 6U;
inline constexpr char kCompareKey[] = "Space";

enum class PageLayoutKind : std::uint8_t
{
    List = 0,
    Grid,
    Search,
    Reader,
    Setup,
};

enum class MenuInteraction : std::uint8_t
{
    Dialog,
    Grid,
    EditValue,
    Tabs,
    Rows,
};

enum class CompareMode : std::uint8_t
{
    Off = 0,
    HoldFlip = 1,
    Split = 2,
};

enum class PackStatusLabel : std::uint8_t
{
    Active,
    Disabled,
    NeedsRestart,
    PendingDiscovery,
    Conflict,
    Error,
};

struct PackSwitch
{
    std::string_view type;
    PackStatusLabel status = PackStatusLabel::Disabled;
    bool on = false;
};

struct Row
{
    enum class Kind : std::uint8_t
    {
        Value,
        Action,
        Expander,
        Link,
        Header,
    };

    Kind kind = Kind::Action;
    std::string id;
    std::string label;
    std::string help;
    std::vector<std::string> badges;
    PackSwitch pack{};
    int min = 0;
    int max = 1;
    int step = 1;
    bool has_hard_bounds = false;
    int hard_min = 0;
    int hard_max = 1;
    bool slider = false;
    bool toggle = false;
    bool expanded = false;
    bool visible = true;
    bool enabled = true;
    bool advanced = false;
    std::uint8_t indent = 0U;
    std::string disabled_reason{};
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
    std::string link_page;

    [[nodiscard]] bool Focusable() const noexcept { return visible && kind != Kind::Header; }

    [[nodiscard]] bool IsToggle() const noexcept { return kind == Kind::Value && toggle; }

    [[nodiscard]] bool IsEditableValue() const noexcept
    {
        return kind == Kind::Value && !toggle && static_cast<bool>(get) && static_cast<bool>(set);
    }

    [[nodiscard]] bool IsLink() const noexcept { return kind == Kind::Link || !link_page.empty(); }

    [[nodiscard]] constexpr int HardMin() const noexcept
    {
        return has_hard_bounds ? hard_min : min;
    }

    [[nodiscard]] constexpr int HardMax() const noexcept
    {
        return has_hard_bounds ? hard_max : max;
    }

    [[nodiscard]] std::string_view StableID() const noexcept
    {
        if (!id.empty())
        {
            return id;
        }
        if (!setting_id.empty())
        {
            return setting_id;
        }
        return label;
    }

    [[nodiscard]] std::string ValueText(int v) const;
};

struct GridCard
{
    std::string id{};
    std::string title{};
    std::string subtitle{};
    bool occupied = false;
    bool corrupted = false;
    bool active = false;
    bool enabled = true;
    TextureHandle thumbnail = kInvalidTexture;
};

struct GridAction
{
    std::string id{};
    std::string label{};
    std::string help{};
    std::function<bool(const GridCard&)> enabled{};
    std::function<std::string(const GridCard&, int card_index)> confirm{};

    [[nodiscard]] bool Available(const GridCard& card) const
    {
        return card.enabled && (!enabled || enabled(card));
    }
};

struct GridModel
{
    std::vector<GridCard> cards{};
    std::vector<GridAction> actions{};
    int columns = static_cast<int>(kDefaultGridColumns);
    int alternate_action = 1;
    int destructive_action = 2;
    std::function<void(int card, int action)> run{};
};

struct Tab
{
    std::string id;
    std::string root_page;
    std::string name;
    std::string help;
    std::vector<Row> rows;
};

struct Model
{
    std::vector<Tab> tabs;
    int tab_count = 0;
    bool vanilla = false;
    const Localization* localization = nullptr;
    std::string tab_id;
    std::string page_id;
    bool in_subpage = false;
    PageLayoutKind page_layout = PageLayoutKind::List;
    std::string sub_title;
    std::string sub_breadcrumb;
    std::vector<Row> sub_rows;
    GridModel grid;
    std::function<void()> open_search;
    bool apply_changes_on_action = true;
    bool capturing_binding = false;
    bool touch_first = false;

    [[nodiscard]] bool IsGridPage() const noexcept
    {
        return in_subpage && page_layout == PageLayoutKind::Grid;
    }

    [[nodiscard]] bool IsSearchPage() const noexcept
    {
        return in_subpage && page_layout == PageLayoutKind::Search;
    }

    [[nodiscard]] Tab& operator[](std::size_t idx) { return tabs[idx]; }

    [[nodiscard]] const Tab& operator[](std::size_t idx) const { return tabs[idx]; }

    [[nodiscard]] int TabIndex(std::string_view id) const noexcept
    {
        for (int i = 0; i < tab_count; ++i)
        {
            if (tabs[static_cast<std::size_t>(i)].id == id)
            {
                return i;
            }
        }
        return -1;
    }
};

struct PageFrame
{
    std::string page_id{};
    std::string focus_key{};
    float scroll = 0.0F;
    std::string search_query{};
    int focus_index = 0;
};

struct TabFrames
{
    std::string tab_id;
    std::vector<PageFrame> frames;
};

struct MenuState
{
    std::string tab_id = "play";
    std::vector<TabFrames> histories;
    std::vector<PageFrame> page_memory;
    TabFrames search_origin{};
    std::string search_destination;
    bool in_tabs = false;
    bool search_typing = false;
    int editing_row = -1;
    int edit_initial_value = 0;
    int step_multiplier = 1;
    int grid_action = 0;
    bool modified_only = false;
    bool live_preview = false;
    bool showing_before = false;
    CompareMode compare_mode = CompareMode::Off;
    float compare_split_x = 0.5F;
    std::string compare_ref_label{};
    std::string compare_draft_label{};

    [[nodiscard]] bool SupportsPreview() const noexcept
    {
        const auto page = CurrentPageID();
        return page == "display" || page.starts_with("display.") || page == "system.mods" ||
               page == "system.mod_store" || page.starts_with("mod.");
    }

    [[nodiscard]] bool Previewing() const noexcept { return live_preview && SupportsPreview(); }

    bool dialog = false;
    int dialog_btn = 0;
    bool dialog_primary_confirm = false;
    std::array<std::string, 2> dialog_labels{};
    std::string dialog_text;
    std::function<void()> dialog_run;
    std::function<void()> dialog_cancel;
    Vec2 last_mouse{-1.0F, -1.0F};

    struct ExpanderMap
    {
        std::vector<std::pair<std::string, bool>> items;

        bool& operator[](std::string_view key);
        void erase(std::string_view key);

        void clear() noexcept { items.clear(); }

        [[nodiscard]] bool Find(std::string_view key, bool default_open) const noexcept;
        void EraseForPage(std::string_view page_id);
    };

    struct CachedLayout
    {
        std::shared_ptr<Layout> layout{};
        std::uint64_t theme_revision = 0U;
        const Localization* localization = nullptr;
        std::size_t row_count = 0U;
        int tab_count = 0;
        int editing_row = -1;
        int grid_columns = 0;
        std::string tab_id{};
        std::string state_tab_id{};
        std::string page_id{};
        std::string sub_title{};
        std::string sub_breadcrumb{};
        std::string dialog_text{};
        Rect window{};
        Rect safe{};
        float dpi = 0.0F;
        float scale_x = 0.0F;
        float scale_y = 0.0F;
        float font_scale = 0.0F;
        float scroll = 0.0F;
        bool valid = false;
        bool in_subpage = false;
        bool dialog = false;
        bool game_style = false;
        bool touch_first = false;
        bool game_skin = false;
        UIFontMode ui_font = UIFontMode::Game;
        bool has_emblem = false;
        int cursor_w = 0;
        PageLayoutKind page_layout = PageLayoutKind::List;
        std::size_t grid_cards = 0U;
        std::size_t grid_actions = 0U;
        std::uint64_t content_hash = 0U;

        CachedLayout() = default;

        CachedLayout(const CachedLayout&) noexcept {}

        CachedLayout& operator=(const CachedLayout&) noexcept
        {
            valid = false;
            return *this;
        }

        CachedLayout(CachedLayout&&) noexcept = default;
        CachedLayout& operator=(CachedLayout&&) noexcept = default;

        void Invalidate() noexcept { valid = false; }
    };

    ExpanderMap expanders;
    mutable CachedLayout cached_layout;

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

    void OpenDialog(std::string text, std::function<void()> run) noexcept
    {
        dialog = true;
        dialog_btn = 0;
        dialog_primary_confirm = false;
        dialog_labels = {};
        dialog_text = std::move(text);
        dialog_run = std::move(run);
        dialog_cancel = {};
    }

    void OpenConfirmChoiceDialog(std::string text, std::array<std::string, 2> labels,
                                 bool primary_confirm, std::function<void()> on_confirm,
                                 std::function<void()> on_cancel) noexcept
    {
        dialog = true;
        dialog_btn = 0;
        dialog_primary_confirm = primary_confirm;
        dialog_labels = std::move(labels);
        dialog_text = std::move(text);
        dialog_run = std::move(on_confirm);
        dialog_cancel = std::move(on_cancel);
    }

    std::function<void()> CloseDialog() noexcept
    {
        dialog = false;
        dialog_btn = 0;
        dialog_primary_confirm = false;
        dialog_labels = {};
        dialog_text.clear();
        dialog_cancel = {};
        return std::exchange(dialog_run, {});
    }

    [[nodiscard]] std::vector<PageFrame>& FramesFor(std::string_view id)
    {
        for (TabFrames& history : histories)
        {
            if (history.tab_id == id)
            {
                return history.frames;
            }
        }
        histories.push_back(TabFrames{.tab_id = std::string(id), .frames = {}});
        return histories.back().frames;
    }

    [[nodiscard]] const std::vector<PageFrame>& FramesFor(std::string_view id) const
    {
        static const std::vector<PageFrame> s_empty;
        for (const TabFrames& history : histories)
        {
            if (history.tab_id == id)
            {
                return history.frames;
            }
        }
        return s_empty;
    }

    [[nodiscard]] PageFrame& CurrentFrame()
    {
        std::vector<PageFrame>& frames = FramesFor(tab_id);
        if (frames.empty())
        {
            frames.push_back(PageFrame{});
        }
        return frames.back();
    }

    [[nodiscard]] const PageFrame& CurrentFrame() const
    {
        const std::vector<PageFrame>& frames = FramesFor(tab_id);
        static const PageFrame s_empty;
        return frames.empty() ? s_empty : frames.back();
    }

    [[nodiscard]] std::string_view CurrentPageID() const noexcept
    {
        const std::vector<PageFrame>& frames = FramesFor(tab_id);
        return frames.empty() ? std::string_view{} : std::string_view(frames.back().page_id);
    }

    [[nodiscard]] bool HasSubPage() const noexcept
    {
        const std::vector<PageFrame>& frames = FramesFor(tab_id);
        return frames.size() > 1U;
    }

    [[nodiscard]] int& FocusIndex() noexcept { return CurrentFrame().focus_index; }

    [[nodiscard]] float& Scroll() noexcept { return CurrentFrame().scroll; }

    [[nodiscard]] std::string& SearchQuery() noexcept { return CurrentFrame().search_query; }

    [[nodiscard]] const std::string& SearchQuery() const noexcept
    {
        return CurrentFrame().search_query;
    }

    void RememberPage(const PageFrame& frame)
    {
        if (frame.page_id.empty())
        {
            return;
        }
        for (PageFrame& saved : page_memory)
        {
            if (saved.page_id == frame.page_id)
            {
                saved.focus_key = frame.focus_key;
                saved.scroll = frame.scroll;
                saved.focus_index = frame.focus_index;
                return;
            }
        }
        page_memory.push_back(PageFrame{.page_id = frame.page_id,
                                        .focus_key = frame.focus_key,
                                        .scroll = frame.scroll,
                                        .search_query = {},
                                        .focus_index = frame.focus_index});
    }

    [[nodiscard]] const PageFrame* RecallPage(std::string_view page_id) const noexcept
    {
        for (const PageFrame& saved : page_memory)
        {
            if (saved.page_id == page_id)
            {
                return &saved;
            }
        }
        return nullptr;
    }

    void RestoreFrame(PageFrame& frame) const
    {
        const PageFrame* saved = RecallPage(frame.page_id);
        if (saved == nullptr)
        {
            return;
        }
        frame.focus_key = saved->focus_key;
        frame.scroll = saved->scroll;
        frame.focus_index = saved->focus_index;
    }

    [[nodiscard]] PageFrame MakeRestoredFrame(std::string_view page_id) const
    {
        PageFrame next{.page_id = std::string(page_id)};
        RestoreFrame(next);
        return next;
    }

    void ClearHistory() noexcept
    {
        histories.clear();
        page_memory.clear();
        search_origin = {};
        search_destination.clear();
    }

    void ShowPage(std::string_view page_id)
    {
        ClearExpanders();
        std::vector<PageFrame>& frames = FramesFor(tab_id);
        if (!frames.empty())
        {
            RememberPage(frames.back());
        }
        frames.clear();
        frames.push_back(MakeRestoredFrame(page_id));
    }

    bool PopPage()
    {
        if (!search_destination.empty() && CurrentPageID() == search_destination)
        {
            RememberPage(CurrentFrame());
            tab_id = std::move(search_origin.tab_id);
            FramesFor(tab_id) = std::move(search_origin.frames);
            search_destination.clear();
            in_tabs = false;
            return true;
        }
        std::vector<PageFrame>& frames = FramesFor(tab_id);
        if (frames.size() <= 1U)
        {
            return false;
        }
        const std::string leaving = frames.back().page_id;
        RememberPage(frames.back());
        frames.pop_back();
        ClearExpandersForPage(leaving);
        return true;
    }

    void SetTab(std::string_view id, std::string_view root_page)
    {
        search_origin = {};
        search_destination.clear();
        if (!histories.empty())
        {
            const std::vector<PageFrame>& prev_frames = FramesFor(tab_id);
            if (!prev_frames.empty())
            {
                RememberPage(prev_frames.back());
            }
        }
        if (id != tab_id)
        {
            ClearExpanders();
        }
        tab_id = std::string(id);
        std::vector<PageFrame>& frames = FramesFor(tab_id);
        frames.clear();
        frames.push_back(MakeRestoredFrame(root_page));
        ClearEdit();
    }

    void ClearExpanders() noexcept { expanders.clear(); }

    void ClearExpandersForPage(std::string_view page_id);
    [[nodiscard]] bool IsExpanderOpen(std::string_view key, bool default_open = false) const;
    void ToggleExpander(std::string_view key, bool default_open = false);
    void ResetTransientOnClose();
};

struct Mouse
{
    Vec2 pos{-1.0F, -1.0F};
    bool clicked = false;
    bool right_clicked = false;
    float wheel = 0.0F;
    Vec2 press_pos{-1.0F, -1.0F};
    float touch_scroll = 0.0F;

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
    float badge_right = 0.0F;
    std::string detail_text;
    bool has_detail_text = false;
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
    Rect preview;
    std::array<Rect, kMaxMenuTabs> tabs{};
    std::vector<RowBox> rows;
    std::vector<Rect> grid_cards;
    std::vector<Rect> grid_action_btns;
    Rect focused_rect{};
    float font = 16.0F;
    float row_scale = 1.0F;
    float touch_target = 0.0F;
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

[[nodiscard]] MenuInteraction MenuInteractionOf(const Model& model, const MenuState& st) noexcept;
[[nodiscard]] std::string_view FormatSubpageBreadcrumb(const Model& model,
                                                       std::span<char> buf) noexcept;
[[nodiscard]] std::size_t BuildFooterHints(std::span<HintSpec, kMaxMenuFooterHints> hints,
                                           const Model& model, const MenuState& st, Device device);
[[nodiscard]] Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st,
                                   const ui::UITheme& ui_theme = ui::MakeNeutralTheme());
Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse,
              const ui::UITheme& ui_theme = ui::MakeNeutralTheme(),
              runtime::SkinSfxID* sfx_out = nullptr);
void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const runtime::Keybindings& bindings, float alpha, std::string_view title,
          const ui::UITheme& ui_theme = ui::MakeNeutralTheme());

[[nodiscard]] Row Toggle(std::string label, bool& value, std::string help = {});
[[nodiscard]] Row Choice(std::string label, std::vector<std::string> options,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Slider(std::string label, int min, int max, int step, std::string unit,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Number(std::string label, int min, int max, int step, std::string unit,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Action(std::string label, std::function<void()> run,
                         std::function<std::string()> detail = {}, std::string confirm = {},
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Expander(std::string label, bool expanded, std::function<void()> toggle,
                           std::string help = {});
[[nodiscard]] Row LinkRow(std::string label, std::string page_id,
                          std::function<std::string()> detail = {}, std::string help = {},
                          std::string badge = {});
[[nodiscard]] Row Header(std::string label);

} // namespace ui
