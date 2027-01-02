#include "engine/ui/menu/ui_registry.h"

#include "engine/core/text/strings.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/toolkit/localization.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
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

std::string Localize(const MenuContext& context, std::string_view key, std::string_view fallback)
{
    if (context.localization != nullptr && !key.empty())
    {
        return std::string(context.localization->Text(key, fallback));
    }
    return std::string(fallback);
}

std::string Lower(std::string_view text)
{
    return core::string::LowerAscii(text);
}

bool TabVisible(const TabSpec& tab, const MenuContext& context)
{
    return !tab.visible || tab.visible(context);
}

bool ContainsToken(const std::string& haystack, std::string_view token)
{
    return !token.empty() && haystack.find(token) != std::string::npos;
}

struct SearchEntry
{
    std::string page_id;
    std::string tab_id;
    std::string row_id;
    std::string title;
    std::string help;
    std::string id;
    std::string path;
    std::string synonyms;
    std::string terms;
    int base_score = 0;
};

} // namespace

PageBuilder::PageBuilder(MenuContext& context, PageLayoutKind layout, bool collapse_advanced,
                         const PageRegistry* registry)
    : m_context(context), m_layout(layout), m_collapse_advanced(collapse_advanced),
      m_registry(registry)
{
}

std::string PageBuilder::Localize(std::string_view key, std::string_view fallback) const
{
    return ui::Localize(m_context, key, fallback);
}

void PageBuilder::FlushGroup()
{
    if (m_pending_group_title.empty())
    {
        return;
    }
    Row header;
    header.kind = Row::Kind::Header;
    header.id =
        m_pending_group_id.empty() ? ("group:" + m_pending_group_title) : m_pending_group_id;
    header.label = std::move(m_pending_group_title);
    m_pending_group_title.clear();
    m_pending_group_id.clear();
    m_rows.push_back(std::move(header));
}

void PageBuilder::Add(Row row)
{
    if (!row.visible)
    {
        return;
    }
    if (row.label == m_pending_group_title)
    {
        EndGroup();
    }
    FlushGroup();
    m_rows.push_back(std::move(row));
}

void PageBuilder::Header(std::string label, std::string id)
{
    EndGroup();
    Row row;
    row.kind = Row::Kind::Header;
    row.id = id.empty() ? ("header:" + label) : std::move(id);
    row.label = std::move(label);
    m_rows.push_back(std::move(row));
}

void PageBuilder::Group(std::string title, std::string id)
{
    if (m_context.localization)
    {
        // Keep navigation IDs independent of translated headings.
        std::string key = "group.";
        for (const char ch : title)
        {
            if (core::string::IsAsciiAlnum(ch))
            {
                key += core::string::ToLowerAsciiChar(ch);
            }
            else if (key.back() != '_')
            {
                key += '_';
            }
        }
        title = Localize(key, title);
    }
    m_pending_group_title = std::move(title);
    m_pending_group_id = std::move(id);
}

void PageBuilder::EndGroup()
{
    m_pending_group_title.clear();
    m_pending_group_id.clear();
}

bool PageBuilder::Setting(std::string_view setting_id)
{
    const SettingSpec* spec = FindSetting(setting_id);
    if (spec == nullptr || m_context.settings == nullptr)
    {
        return false;
    }
    if (!EvaluateSettingVisibility(*spec, m_context.settings, m_context.conditions,
                                   m_context.choices))
    {
        return false;
    }
    if (m_context.modified_only || !m_has_modified_setting)
    {
        const bool modified = IsSettingModified(*spec, *m_context.settings);
        if (m_context.modified_only && !modified)
        {
            return false;
        }
        m_has_modified_setting |= modified;
    }
    SettingRowFlags flags;
    flags.enabled = EvaluateSettingEnabled(*spec, m_context.settings, m_context.conditions);
    flags.assists_locked = m_context.conditions.assists_locked;
    flags.indent = EvaluateSettingIndent(*spec);
    Row row = MakeSettingRow(*spec, *m_context.settings, m_context.choices, flags);
    row.advanced = spec->advanced;
    if (m_collapse_advanced && spec->advanced && !m_context.modified_only)
    {
        m_advanced_rows.push_back(std::move(row));
        return true;
    }
    Add(std::move(row));
    return true;
}

void PageBuilder::Settings(std::initializer_list<std::string_view> ids)
{
    for (const std::string_view id : ids)
    {
        (void)Setting(id);
    }
}

void PageBuilder::Link(std::string label, std::string page_id, std::function<std::string()> detail,
                       std::string help, std::string badge)
{
    Row row = LinkRow(std::move(label), std::move(page_id), std::move(detail), std::move(help),
                      std::move(badge));
    row.id = "link:" + row.link_page;
    IMenuHost* host = m_context.host;
    const auto navigate = m_context.navigate_page;
    const std::string target = row.link_page;
    row.run = [host, navigate, target]()
    {
        if (navigate)
        {
            navigate(target, {});
        }
        else if (host != nullptr)
        {
            host->Navigate(target);
        }
    };
    Add(std::move(row));
}

void PageBuilder::LinkPage(std::string_view page_id, std::string label,
                           std::function<std::string()> detail, std::string badge)
{
    std::string title = std::move(label);
    std::string help;
    if (m_registry != nullptr)
    {
        if (const PageSpec* spec = m_registry->FindPage(page_id); spec != nullptr)
        {
            if (title.empty())
            {
                title = PageRegistry::LocalizedTitle(*spec, m_context);
            }
            help = PageRegistry::LocalizedHelp(*spec, m_context);
        }
    }
    if (title.empty())
    {
        title = std::string(page_id);
    }
    Link(std::move(title), std::string(page_id), std::move(detail), std::move(help),
         std::move(badge));
}

void PageBuilder::Action(std::string label, std::function<void()> run,
                         std::function<std::string()> detail, std::string confirm, std::string help,
                         std::string badge)
{
    Row row = ui::Action(std::move(label), std::move(run), std::move(detail), std::move(confirm),
                         std::move(help), std::move(badge));
    Add(std::move(row));
}

void PageBuilder::Expander(std::string label, std::string key, bool default_open, std::string help,
                           std::function<std::string()> detail)
{
    const std::function<bool(std::string_view, bool)> open = m_context.expander_open;
    const std::function<void(std::string_view, bool)> toggle = m_context.expander_toggle;
    const bool expanded = open ? open(key, default_open) : m_context.advanced_open;
    Row row = ui::Expander(std::move(label), expanded, nullptr, std::move(help));
    row.id = "expander:" + key;
    row.advanced = false;
    row.detail = std::move(detail);
    row.run = [toggle, key = std::move(key), default_open]()
    {
        if (toggle)
        {
            toggle(key, default_open);
        }
    };
    Add(std::move(row));
}

void PageBuilder::Empty(std::string title, std::string help)
{
    EndGroup();
    Row row;
    row.kind = Row::Kind::Header;
    row.id = "empty:" + title;
    row.label = std::move(title);
    row.help = std::move(help);
    m_rows.push_back(std::move(row));
}

void PageBuilder::Filter(std::string id, std::string label,
                         std::span<const std::string_view> options, std::function<int()> get,
                         std::function<void(int)> set, std::string help)
{
    if (options.empty())
    {
        return;
    }
    Row row;
    row.kind = Row::Kind::Value;
    row.id = std::move(id);
    row.label = std::move(label);
    row.help = std::move(help);
    row.min = 0;
    row.max = static_cast<int>(options.size()) - 1;
    row.step = 1;
    row.options.reserve(options.size());
    for (const std::string_view option : options)
    {
        row.options.emplace_back(option);
    }
    row.get = std::move(get);
    const int max_index = row.max;
    row.set = [setter = std::move(set), max_index](int next)
    {
        if (!setter)
        {
            return;
        }
        int wrapped = next;
        if (next < 0)
        {
            wrapped = max_index;
        }
        else if (next > max_index)
        {
            wrapped = 0;
        }
        setter(wrapped);
    };
    Add(std::move(row));
}

void PageBuilder::ModifiedFilter()
{
    const bool current = m_context.modified_only;
    if (!current && !m_has_modified_setting)
    {
        return;
    }
    const auto setter = m_context.set_modified_only;
    Row filter;
    filter.kind = Row::Kind::Value;
    filter.id = "ui.modified_only";
    filter.label = Localize("menu.modified.label", "Modified Only");
    filter.help = Localize("menu.modified.help", "Show only settings changed from their defaults.");
    filter.badges.clear();
    filter.toggle = true;
    filter.min = 0;
    filter.max = 1;
    filter.options = {Localize("value.off", "Off"), Localize("value.on", "On")};
    filter.get = [current]() { return current ? 1 : 0; };
    filter.set = [setter](int value)
    {
        if (setter)
        {
            setter(value != 0);
        }
    };
    Add(std::move(filter));
}

void PageBuilder::FlushAdvanced()
{
    EndGroup();
    if (m_advanced_rows.empty())
    {
        return;
    }
    Row expander =
        ui::Expander(Localize("menu.advanced.label", "Advanced"), m_context.advanced_open, nullptr,
                     Localize("menu.advanced.help", "Show advanced settings."));
    expander.id = "ui.advanced";
    const std::size_t count = m_advanced_rows.size();
    std::string count_label = std::format("{} {}", count,
                                          count == 1U ? Localize("menu.setting", "setting")
                                                      : Localize("menu.settings", "settings"));
    expander.detail = [label = std::move(count_label)] { return label; };
    const auto toggle = m_context.toggle_advanced;
    expander.run = [toggle]()
    {
        if (toggle)
        {
            toggle();
        }
    };
    m_rows.push_back(std::move(expander));
    if (m_context.advanced_open)
    {
        for (Row& row : m_advanced_rows)
        {
            m_rows.push_back(std::move(row));
        }
    }
    m_advanced_rows.clear();
}

void PageRegistry::AddTab(TabSpec spec)
{
    ++m_version;
    m_search_cache.valid = false;
    m_search_cache.has_last_query = false;
    const auto it = std::ranges::find(m_tabs, spec.id, &TabSpec::id);
    if (it != m_tabs.end())
    {
        *it = std::move(spec);
        return;
    }
    m_tabs.push_back(std::move(spec));
}

void PageRegistry::AddPage(PageSpec spec)
{
    ++m_version;
    m_search_cache.valid = false;
    m_search_cache.has_last_query = false;
    const auto it = std::ranges::find(m_pages, spec.id, &PageSpec::id);
    if (it != m_pages.end())
    {
        *it = std::move(spec);
        return;
    }
    m_pages.push_back(std::move(spec));
}

void PageRegistry::Contribute(Contribution contribution)
{
    ++m_version;
    m_search_cache.valid = false;
    m_search_cache.has_last_query = false;
    contribution.sequence = m_next_sequence++;
    m_contributions.push_back(std::move(contribution));
}

const TabSpec* PageRegistry::FindTab(std::string_view id) const noexcept
{
    const auto it = std::ranges::find(m_tabs, id, &TabSpec::id);
    return it == m_tabs.end() ? nullptr : &*it;
}

const PageSpec* PageRegistry::FindPage(std::string_view id) const noexcept
{
    const auto it = std::ranges::find(m_pages, id, &PageSpec::id);
    return it == m_pages.end() ? nullptr : &*it;
}

bool PageRegistry::AncestorsVisible(std::string_view parent_id, const MenuContext& context) const
{
    if (parent_id.empty())
    {
        return true;
    }
    std::set<std::string_view> seen;
    const PageSpec* cursor = FindPage(parent_id);
    while (cursor != nullptr)
    {
        if (!seen.insert(cursor->id).second || (cursor->visible && !cursor->visible(context)))
        {
            return false;
        }
        if (cursor->parent_id.empty())
        {
            return true;
        }
        cursor = FindPage(cursor->parent_id);
    }
    return false;
}

bool PageRegistry::IsPageVisible(const PageSpec& page, const MenuContext& context) const
{
    if (page.visible && !page.visible(context))
    {
        return false;
    }
    if (page.tab_id.empty())
    {
        return true;
    }
    const TabSpec* tab = FindTab(page.tab_id);
    if (tab == nullptr || !TabVisible(*tab, context))
    {
        return false;
    }
    return AncestorsVisible(page.parent_id, context);
}

std::vector<const TabSpec*> PageRegistry::Tabs(const MenuContext& context) const
{
    std::vector<const TabSpec*> out;
    for (const TabSpec& tab : m_tabs)
    {
        if (TabVisible(tab, context))
        {
            out.push_back(&tab);
        }
    }
    std::ranges::sort(out,
                      [](const TabSpec* a, const TabSpec* b)
                      {
                          if (a->order != b->order)
                          {
                              return a->order < b->order;
                          }
                          return a->id < b->id;
                      });
    return out;
}

std::vector<const PageSpec*> PageRegistry::Pages(const MenuContext& context) const
{
    const std::vector<const TabSpec*> tabs = Tabs(context);
    std::vector<const PageSpec*> out;
    for (const PageSpec& page : m_pages)
    {
        if (IsPageVisible(page, context))
        {
            out.push_back(&page);
        }
    }
    const auto tab_index = [&tabs](std::string_view id)
    {
        for (std::size_t i = 0; i < tabs.size(); ++i)
        {
            if (tabs[i]->id == id)
            {
                return static_cast<int>(i);
            }
        }
        return static_cast<int>(tabs.size());
    };
    std::ranges::sort(out,
                      [&tab_index](const PageSpec* a, const PageSpec* b)
                      {
                          const int ta = tab_index(a->tab_id);
                          const int tb = tab_index(b->tab_id);
                          if (ta != tb)
                          {
                              return ta < tb;
                          }
                          if (a->order != b->order)
                          {
                              return a->order < b->order;
                          }
                          return a->id < b->id;
                      });
    return out;
}

std::vector<const Contribution*> PageRegistry::ContributionsFor(std::string_view page_id,
                                                                const MenuContext& context) const
{
    std::vector<const Contribution*> out;
    for (const Contribution& contribution : m_contributions)
    {
        if (contribution.page_id == page_id &&
            (!contribution.visible || contribution.visible(context)))
        {
            out.push_back(&contribution);
        }
    }
    std::ranges::sort(out,
                      [](const Contribution* a, const Contribution* b)
                      {
                          if (a->order != b->order)
                          {
                              return a->order < b->order;
                          }
                          if (a->section_id != b->section_id)
                          {
                              return a->section_id < b->section_id;
                          }
                          if (a->id != b->id)
                          {
                              return a->id < b->id;
                          }
                          return a->sequence < b->sequence;
                      });
    return out;
}

std::vector<std::string> PageRegistry::ParentChain(std::string_view page_id) const
{
    std::vector<std::string> chain;
    const PageSpec* spec = FindPage(page_id);
    std::set<std::string_view> seen;
    while (spec != nullptr)
    {
        if (!seen.insert(spec->id).second)
        {
            break;
        }
        chain.push_back(spec->id);
        if (spec->parent_id.empty())
        {
            break;
        }
        spec = FindPage(spec->parent_id);
    }
    std::ranges::reverse(chain);
    return chain;
}

std::string PageRegistry::LocalizedTitle(const PageSpec& page, const MenuContext& context)
{
    return Localize(context, page.label_key, page.title);
}

std::string PageRegistry::LocalizedHelp(const PageSpec& page, const MenuContext& context)
{
    return Localize(context, page.help_key, page.help);
}

namespace
{
std::string LocalizedTabField(const TabSpec& tab, const MenuContext& context, std::string_view key,
                              std::string_view legacy_audio_key, std::string_view fallback)
{
    if (context.localization != nullptr && tab.id == "audio" &&
        context.localization->Text(key, "").empty())
    {
        return Localize(context, legacy_audio_key, fallback);
    }
    return Localize(context, key, fallback);
}
} // namespace

std::string PageRegistry::LocalizedTabTitle(const TabSpec& tab, const MenuContext& context)
{
    return LocalizedTabField(tab, context, tab.label_key, "tab.sound.label", tab.title);
}

std::string PageRegistry::LocalizedTabHelp(const TabSpec& tab, const MenuContext& context)
{
    return LocalizedTabField(tab, context, tab.help_key, "tab.sound.help", tab.help);
}

std::string PageRegistry::Breadcrumb(std::string_view page_id, const MenuContext& context,
                                     bool include_self) const
{
    const PageSpec* spec = FindPage(page_id);
    if (spec == nullptr)
    {
        return {};
    }
    std::string out;
    if (const TabSpec* tab = FindTab(spec->tab_id); tab != nullptr)
    {
        out = LocalizedTabTitle(*tab, context);
    }
    const std::vector<std::string> chain = ParentChain(page_id);
    for (std::size_t i = 0; i < chain.size(); ++i)
    {
        const bool is_root = i == 0U;
        const bool is_self = i + 1U == chain.size();
        if (is_root || (is_self && !include_self))
        {
            continue;
        }
        const PageSpec* entry = FindPage(chain[i]);
        if (entry == nullptr)
        {
            continue;
        }
        if (!out.empty())
        {
            out += " > ";
        }
        out += LocalizedTitle(*entry, context);
    }
    return out;
}

BuiltPage PageRegistry::BuildPage(std::string_view page_id, MenuContext& context) const
{
    BuiltPage built;
    const PageSpec* spec = FindPage(page_id);
    if (spec == nullptr)
    {
        return built;
    }
    built.spec = spec;
    context.page_id = std::string(page_id);
    PageBuilder builder(context, spec->layout, spec->advanced_disclosure, this);
    if (spec->build)
    {
        spec->build(builder, context);
    }
    builder.EndGroup();
    for (const Contribution* contribution : ContributionsFor(page_id, context))
    {
        if (contribution->build)
        {
            contribution->build(builder, context);
            builder.EndGroup();
        }
    }
    builder.FlushAdvanced();
    built.rows = std::move(builder.Rows());
    built.grid = builder.Grid();
    built.layout = builder.Layout();
    built.apply_changes_on_action = spec->apply_changes_on_action;
    return built;
}

namespace
{

constexpr int kScorePageBase = 5;
constexpr int kScoreSettingBase = 10;
constexpr int kScoreContributionBase = 15;
constexpr int kScoreTitleToken = 120;
constexpr int kScoreSynonymToken = 70;
constexpr int kScoreIDToken = 50;
constexpr int kScoreHelpToken = 25;
constexpr int kScorePathToken = 15;
constexpr int kScoreExactTitle = 1000;
constexpr int kScoreTitlePrefix = 300;
constexpr std::size_t kHaystackSeparators = 5U;

void AppendPageSearchEntry(const PageSpec& page, const MenuContext& context,
                           std::vector<SearchEntry>& entries)
{
    entries.push_back(SearchEntry{
        .page_id = page.id,
        .tab_id = page.tab_id,
        .row_id = {},
        .title = PageRegistry::LocalizedTitle(page, context),
        .help = PageRegistry::LocalizedHelp(page, context),
        .id = page.id,
        .path = {},
        .synonyms = {},
        .terms = page.keywords,
        .base_score = kScorePageBase,
    });
}

bool SettingIsSearchable(const SettingSpec& spec, const PageSpec& page, const MenuContext& context)
{
    if (spec.menu_page == SettingPage::None || spec.menu_group != page.id)
    {
        return false;
    }
    return EvaluateSettingVisibility(spec, context.settings, context.conditions, context.choices);
}

void AppendSettingSearchEntries(const PageSpec& page, const MenuContext& context,
                                const std::string& path, std::vector<SearchEntry>& entries)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!SettingIsSearchable(spec, page, context))
        {
            continue;
        }
        const std::string label = Localize(context, SettingTextID(spec.id) + ".label", spec.label);
        if (label.empty())
        {
            continue;
        }
        entries.push_back(SearchEntry{
            .page_id = page.id,
            .tab_id = page.tab_id,
            .row_id = std::string(spec.id),
            .title = label,
            .help = Localize(context, SettingTextID(spec.id) + ".help",
                             spec.menu_help.empty() ? spec.help : spec.menu_help),
            .id = std::string(spec.id),
            .path = path,
            .synonyms = std::string(spec.search_synonyms),
            .terms = {},
            .base_score = kScoreSettingBase,
        });
    }
}

void AppendContributionSearchEntries(const PageRegistry& registry, const PageSpec& page,
                                     const MenuContext& context, const std::string& path,
                                     std::vector<SearchEntry>& entries)
{
    for (const Contribution* contribution : registry.ContributionsFor(page.id, context))
    {
        const std::string title = Localize(context, contribution->title_key, contribution->title);
        const std::string help = Localize(context, contribution->help_key, contribution->help);
        if (title.empty() && help.empty() && contribution->terms.empty())
        {
            continue;
        }
        entries.push_back(SearchEntry{
            .page_id = page.id,
            .tab_id = page.tab_id,
            .row_id = contribution->id,
            .title = title,
            .help = help,
            .id = contribution->id,
            .path = path,
            .synonyms = {},
            .terms = contribution->terms,
            .base_score = kScoreContributionBase,
        });
    }
}

std::vector<SearchEntry> BuildSearchEntries(const PageRegistry& registry,
                                            const MenuContext& context)
{
    std::vector<SearchEntry> entries;
    for (const PageSpec* page : registry.Pages(context))
    {
        if (page->layout == PageLayoutKind::Search)
        {
            continue;
        }
        const std::string path = registry.Breadcrumb(page->id, context, true);
        AppendPageSearchEntry(*page, context, entries);
        entries.back().path = path;
        AppendSettingSearchEntries(*page, context, path, entries);
        AppendContributionSearchEntries(registry, *page, context, path, entries);
    }
    return entries;
}

bool ConditionsEqual(const SettingConditionContext& a, const SettingConditionContext& b) noexcept
{
    return a.vanilla == b.vanilla && a.assists_locked == b.assists_locked &&
           a.developer == b.developer && a.save_states == b.save_states &&
           a.mods_manageable == b.mods_manageable && a.mod_store == b.mod_store &&
           a.party_editor == b.party_editor && a.language == b.language &&
           a.open_card_save == b.open_card_save && a.dragon_trial_mode == b.dragon_trial_mode &&
           a.enemy_level_mode == b.enemy_level_mode &&
           a.difficulty_scaling_active == b.difficulty_scaling_active;
}

template <typename Key> bool SearchKeysEqual(const Key& a, const Key& b) noexcept
{
    return a.registry_version == b.registry_version && a.localization == b.localization &&
           a.localization_revision == b.localization_revision && a.settings == b.settings &&
           a.choices == b.choices && a.overlay == b.overlay &&
           ConditionsEqual(a.conditions, b.conditions);
}

std::string_view SliceField(const std::string& buf, std::uint32_t off, std::uint32_t len) noexcept
{
    return std::string_view(buf).substr(off, len);
}

void AppendLowerField(std::string& dst, std::string_view src, std::uint32_t& off,
                      std::uint32_t& len, bool leading_space)
{
    if (leading_space)
    {
        dst.push_back(' ');
    }
    off = static_cast<std::uint32_t>(dst.size());
    for (const char ch : src)
    {
        const unsigned char u = static_cast<unsigned char>(ch);
        dst.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u + ('a' - 'A')) : ch);
    }
    len = static_cast<std::uint32_t>(dst.size()) - off;
}

template <typename CachedEntry> CachedEntry MakeCachedSearchEntry(SearchEntry&& entry)
{
    CachedEntry out{};
    out.lower_buf.reserve(entry.title.size() + entry.help.size() + entry.id.size() +
                          entry.path.size() + entry.synonyms.size() + entry.terms.size() +
                          kHaystackSeparators);
    std::uint32_t title_off = 0U;
    AppendLowerField(out.lower_buf, entry.title, title_off, out.title_len, false);
    AppendLowerField(out.lower_buf, entry.help, out.help_off, out.help_len, true);
    AppendLowerField(out.lower_buf, entry.id, out.id_off, out.id_len, true);
    AppendLowerField(out.lower_buf, entry.path, out.path_off, out.path_len, true);
    AppendLowerField(out.lower_buf, entry.synonyms, out.synonyms_off, out.synonyms_len, true);
    AppendLowerField(out.lower_buf, entry.terms, out.terms_off, out.terms_len, true);
    out.hit = SearchHit{
        .page_id = std::move(entry.page_id),
        .tab_id = std::move(entry.tab_id),
        .row_id = std::move(entry.row_id),
        .title = std::move(entry.title),
        .path = std::move(entry.path),
        .help = std::move(entry.help),
        .score = entry.base_score,
    };
    out.base_score = entry.base_score;
    return out;
}

std::vector<std::string_view> QueryTokenViews(std::string_view query_lower)
{
    std::vector<std::string_view> tokens;
    for (const std::string_view word : core::string::SplitTrimmed(query_lower, ' '))
    {
        if (!word.empty())
        {
            tokens.push_back(word);
        }
    }
    return tokens;
}

template <typename CachedEntry>
int TokenScore(const CachedEntry& entry, std::string_view token) noexcept
{
    if (SliceField(entry.lower_buf, 0U, entry.title_len).find(token) != std::string_view::npos)
    {
        return kScoreTitleToken;
    }
    if (SliceField(entry.lower_buf, entry.synonyms_off, entry.synonyms_len).find(token) !=
        std::string_view::npos)
    {
        return kScoreSynonymToken;
    }
    if (SliceField(entry.lower_buf, entry.id_off, entry.id_len).find(token) !=
        std::string_view::npos)
    {
        return kScoreIDToken;
    }
    if (SliceField(entry.lower_buf, entry.help_off, entry.help_len).find(token) !=
            std::string_view::npos ||
        SliceField(entry.lower_buf, entry.terms_off, entry.terms_len).find(token) !=
            std::string_view::npos)
    {
        return kScoreHelpToken;
    }
    return SliceField(entry.lower_buf, entry.path_off, entry.path_len).find(token) !=
                   std::string_view::npos
               ? kScorePathToken
               : 0;
}

template <typename CachedEntry>
std::optional<int> ScoreCachedEntry(const CachedEntry& entry, std::string_view query_lower,
                                    const std::vector<std::string_view>& tokens) noexcept
{
    int score = entry.base_score;
    for (const std::string_view token : tokens)
    {
        if (!ContainsToken(entry.lower_buf, token))
        {
            return std::nullopt;
        }
        score += TokenScore(entry, token);
    }
    if (!query_lower.empty())
    {
        const std::string_view title = SliceField(entry.lower_buf, 0U, entry.title_len);
        if (title == query_lower)
        {
            score += kScoreExactTitle;
        }
        else if (title.starts_with(query_lower))
        {
            score += kScoreTitlePrefix;
        }
    }
    return score;
}

} // namespace

std::vector<SearchHit> PageRegistry::Search(std::string_view query,
                                            const MenuContext& context) const
{
    const SearchCacheKey want{
        .registry_version = m_version,
        .localization = context.localization,
        .localization_revision =
            context.localization != nullptr ? context.localization->FontRevision() : 0U,
        .settings = context.settings,
        .choices = context.choices,
        .overlay = context.overlay,
        .conditions = context.conditions,
    };
    if (!m_search_cache.valid || !SearchKeysEqual(m_search_cache.key, want))
    {
        std::vector<SearchEntry> raw = BuildSearchEntries(*this, context);
        m_search_cache.entries.clear();
        m_search_cache.entries.reserve(raw.size());
        for (SearchEntry& entry : raw)
        {
            m_search_cache.entries.push_back(
                MakeCachedSearchEntry<CachedSearchEntry>(std::move(entry)));
        }
        m_search_cache.key = want;
        m_search_cache.valid = true;
        m_search_cache.has_last_query = false;
    }
    if (m_search_cache.has_last_query && m_search_cache.last_query == query)
    {
        return m_search_cache.last_hits;
    }
    const std::string query_lower = Lower(query);
    const std::vector<std::string_view> tokens = QueryTokenViews(query_lower);
    std::vector<std::pair<std::size_t, int>> scored;
    scored.reserve(m_search_cache.entries.size());
    for (std::size_t i = 0U; i < m_search_cache.entries.size(); ++i)
    {
        const std::optional<int> score =
            ScoreCachedEntry(m_search_cache.entries[i], query_lower, tokens);
        if (score.has_value())
        {
            scored.emplace_back(i, *score);
        }
    }
    std::ranges::stable_sort(scored,
                             [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<SearchHit> hits;
    hits.reserve(scored.size());
    for (const auto& [idx, score] : scored)
    {
        SearchHit hit = m_search_cache.entries[idx].hit;
        hit.score = score;
        hits.push_back(std::move(hit));
    }
    m_search_cache.last_query.assign(query);
    m_search_cache.last_hits = hits;
    m_search_cache.has_last_query = true;
    return hits;
}

} // namespace ui
