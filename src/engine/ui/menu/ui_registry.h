#pragma once

#include "engine/settings/settings_meta.h"
#include "engine/ui/menu/menu_contracts.h" // IWYU pragma: export
#include "engine/ui/screens/menu.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
class DynamicChoicesRegistry;
struct Settings;
} // namespace runtime

namespace ui
{
class Localization;
struct OverlayState;
class PageBuilder;
class PageRegistry;

struct MenuContext
{
    runtime::Settings* settings = nullptr;
    const Localization* localization = nullptr;
    runtime::DynamicChoicesRegistry* choices = nullptr;
    IMenuHost* host = nullptr;
    OverlayState* overlay = nullptr;
    runtime::SettingConditionContext conditions{};
    std::string page_id{};
    std::string search_query{};
    bool modified_only = false;
    bool collapse_advanced = true;
    bool advanced_open = false;
    std::function<void(bool)> set_modified_only{};
    std::function<void()> toggle_advanced{};
    std::function<bool(std::string_view, bool)> expander_open{};
    std::function<void(std::string_view, bool)> expander_toggle{};
    std::function<void(std::string_view, std::string_view)> navigate_page{};
};

struct TabSpec
{
    std::string id{};
    std::string label_key{};
    std::string title{};
    std::string help_key{};
    std::string help{};
    std::string root_page{};
    std::size_t icon_id = 0;
    int order = 0;
    std::function<bool(const MenuContext&)> visible{};
};

struct PageSpec
{
    std::string id{};
    std::string tab_id{};
    std::string parent_id{};
    std::string label_key{};
    std::string title{};
    std::string help_key{};
    std::string help{};
    std::string keywords{};
    PageLayoutKind layout = PageLayoutKind::List;
    int order = 0;
    bool apply_changes_on_action = true;
    bool advanced_disclosure = false;
    std::function<bool(const MenuContext&)> visible{};
    std::function<void(PageBuilder&, MenuContext&)> build{};
};

struct Contribution
{
    std::string id{};
    std::string page_id{};
    std::string section_id{};
    std::string title{};
    std::string title_key{};
    std::string help{};
    std::string help_key{};
    std::string terms{};
    std::string owner{};
    int order = 0;
    std::uint64_t sequence = 0;
    std::function<bool(const MenuContext&)> visible{};
    std::function<void(PageBuilder&, MenuContext&)> build{};
};

struct BuiltPage
{
    const PageSpec* spec = nullptr;
    std::vector<Row> rows{};
    GridModel grid{};
    PageLayoutKind layout = PageLayoutKind::List;
    bool apply_changes_on_action = true;
    std::function<void(const Canvas&, const Rect&, const ui::UITheme&)> custom_draw{};
};

struct SearchHit
{
    std::string page_id{};
    std::string tab_id{};
    std::string row_id{};
    std::string title{};
    std::string path{};
    std::string help{};
    int score = 0;
};

class PageBuilder
{
public:
    PageBuilder(MenuContext& context, PageLayoutKind layout, bool collapse_advanced = false,
                const PageRegistry* registry = nullptr);

    [[nodiscard]] std::vector<Row>& Rows() noexcept { return m_rows; }

    [[nodiscard]] const std::vector<Row>& Rows() const noexcept { return m_rows; }

    [[nodiscard]] GridModel& Grid() noexcept { return m_grid; }

    [[nodiscard]] const GridModel& Grid() const noexcept { return m_grid; }

    [[nodiscard]] PageLayoutKind Layout() const noexcept { return m_layout; }

    void SetLayout(PageLayoutKind layout) noexcept { m_layout = layout; }

    void SetCustomDraw(std::function<void(const Canvas&, const Rect&, const ui::UITheme&)> fn)
    {
        m_custom_draw = std::move(fn);
    }

    [[nodiscard]] const std::function<void(const Canvas&, const Rect&, const ui::UITheme&)>&
    CustomDraw() const noexcept
    {
        return m_custom_draw;
    }

    void Add(Row row);
    void Header(std::string label, std::string id = {});
    void Group(std::string title, std::string id = {});
    void EndGroup();
    bool Setting(std::string_view setting_id);
    void Settings(std::initializer_list<std::string_view> ids);
    void Link(std::string label, std::string page_id, std::function<std::string()> detail = {},
              std::string help = {}, std::string badge = {});
    void LinkPage(std::string_view page_id, std::string label = {},
                  std::function<std::string()> detail = {}, std::string badge = {});
    void Action(std::string label, std::function<void()> run,
                std::function<std::string()> detail = {}, std::string confirm = {},
                std::string help = {}, std::string badge = {});
    void Expander(std::string label, std::string key, bool default_open, std::string help = {},
                  std::function<std::string()> detail = {});
    void Empty(std::string title, std::string help = {});
    void Filter(std::string id, std::string label, std::span<const std::string_view> options,
                std::function<int()> get, std::function<void(int)> set, std::string help = {});
    void ModifiedFilter();
    void FlushAdvanced();

    [[nodiscard]] MenuContext& Context() noexcept { return m_context; }

    [[nodiscard]] const PageRegistry* Registry() const noexcept { return m_registry; }

private:
    void FlushGroup();
    [[nodiscard]] std::string Localize(std::string_view key, std::string_view fallback) const;

    MenuContext& m_context;
    PageLayoutKind m_layout = PageLayoutKind::List;
    bool m_collapse_advanced = false;
    bool m_has_modified_setting = false;
    const PageRegistry* m_registry = nullptr;
    std::vector<Row> m_rows;
    std::vector<Row> m_advanced_rows;
    GridModel m_grid;
    std::function<void(const Canvas&, const Rect&, const ui::UITheme&)> m_custom_draw{};
    std::string m_pending_group_title;
    std::string m_pending_group_id;
};

class PageRegistry
{
public:
    void AddTab(TabSpec spec);
    void AddPage(PageSpec spec);
    void Contribute(Contribution contribution);

    [[nodiscard]] const TabSpec* FindTab(std::string_view id) const noexcept;
    [[nodiscard]] const PageSpec* FindPage(std::string_view id) const noexcept;
    [[nodiscard]] const Contribution* FindContribution(std::string_view id) const noexcept;

    [[nodiscard]] std::vector<const TabSpec*> Tabs(const MenuContext& context) const;
    [[nodiscard]] std::vector<const PageSpec*> Pages(const MenuContext& context) const;
    [[nodiscard]] std::vector<const Contribution*>
    ContributionsFor(std::string_view page_id, const MenuContext& context) const;

    [[nodiscard]] bool IsPageVisible(const PageSpec& page, const MenuContext& context) const;
    [[nodiscard]] std::vector<std::string> ParentChain(std::string_view page_id) const;
    [[nodiscard]] static std::string LocalizedTitle(const PageSpec& page,
                                                    const MenuContext& context);
    [[nodiscard]] static std::string LocalizedHelp(const PageSpec& page,
                                                   const MenuContext& context);
    [[nodiscard]] static std::string LocalizedTabTitle(const TabSpec& tab,
                                                       const MenuContext& context);
    [[nodiscard]] static std::string LocalizedTabHelp(const TabSpec& tab,
                                                      const MenuContext& context);
    [[nodiscard]] std::string Breadcrumb(std::string_view page_id, const MenuContext& context,
                                         bool include_self) const;
    [[nodiscard]] BuiltPage BuildPage(std::string_view page_id, MenuContext& context) const;
    [[nodiscard]] std::vector<SearchHit> Search(std::string_view query,
                                                const MenuContext& context) const;

    [[nodiscard]] std::size_t TabCount() const noexcept { return m_tabs.size(); }

    [[nodiscard]] std::size_t PageCount() const noexcept { return m_pages.size(); }

    [[nodiscard]] std::size_t ContributionCount() const noexcept { return m_contributions.size(); }

private:
    [[nodiscard]] bool AncestorsVisible(std::string_view parent_id,
                                        const MenuContext& context) const;

    struct SearchCacheKey
    {
        std::uint64_t registry_version = 0U;
        const Localization* localization = nullptr;
        std::uint64_t localization_revision = 0U;
        const runtime::Settings* settings = nullptr;
        const runtime::DynamicChoicesRegistry* choices = nullptr;
        const OverlayState* overlay = nullptr;
        runtime::SettingConditionContext conditions{};
    };

    struct CachedSearchEntry
    {
        SearchHit hit{};
        std::string lower_buf{};
        std::uint32_t title_len = 0U;
        std::uint32_t help_off = 0U;
        std::uint32_t help_len = 0U;
        std::uint32_t id_off = 0U;
        std::uint32_t id_len = 0U;
        std::uint32_t path_off = 0U;
        std::uint32_t path_len = 0U;
        std::uint32_t synonyms_off = 0U;
        std::uint32_t synonyms_len = 0U;
        std::uint32_t terms_off = 0U;
        std::uint32_t terms_len = 0U;
        int base_score = 0;
    };

    struct SearchCache
    {
        SearchCacheKey key{};
        std::vector<CachedSearchEntry> entries{};
        std::string last_query{};
        std::vector<SearchHit> last_hits{};
        bool valid = false;
        bool has_last_query = false;
    };

    std::vector<TabSpec> m_tabs;
    std::vector<PageSpec> m_pages;
    std::vector<Contribution> m_contributions;
    std::uint64_t m_next_sequence = 0U;
    std::uint64_t m_version = 0U;
    mutable SearchCache m_search_cache{};
};

} // namespace ui
