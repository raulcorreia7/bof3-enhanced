#include "engine/ui/menu/mod_menu_contributor.h"

#include "engine/modding/script/manifest.h"
#include "engine/settings/options.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/toolkit/theme.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{
using modding::Manifest;
using modding::Setting;
using modding::SettingType;

constexpr int kModInfoOrderBase = 1000;
constexpr int kModRootPageOrderBase = 100;
constexpr int kModChildPageOrderBase = 200;
constexpr int kModToggleOrder = -100000;
constexpr int kModResetOrder = 100000;
constexpr int kModNativeSecurityOrder = 200000;

struct ModElement
{
    std::size_t setting_index = 0U;
    std::string page_id;
    int order = 0;
    bool page_link = false;
};

bool ModExists(const OverlayState& ov, std::size_t index)
{
    return ov.cfg.mods.count && index < ov.cfg.mods.count();
}

bool ModEnabled(const OverlayState& ov, std::size_t index)
{
    return ModExists(ov, index) && ov.cfg.mods.enabled && ov.cfg.mods.enabled(index);
}

const Manifest* ModInfo(const OverlayState& ov, std::size_t index)
{
    return ov.cfg.mods.info ? ov.cfg.mods.info(index) : nullptr;
}

std::string ModName(const OverlayState& ov, std::size_t index)
{
    return ov.cfg.mods.name ? ov.cfg.mods.name(index) : std::format("Mod {}", index + 1U);
}

std::string ModHelp(const OverlayState& ov, std::size_t index)
{
    return ov.cfg.mods.help ? ov.cfg.mods.help(index)
                            : std::string("Changes take effect immediately.");
}

std::string ModKeywords(const OverlayState& ov, std::size_t index, const Manifest* info)
{
    std::string terms = ModName(ov, index);
    if (ov.cfg.mods.help)
    {
        terms += " ";
        terms += ov.cfg.mods.help(index);
    }
    if (info != nullptr)
    {
        for (const Setting& setting : info->settings)
        {
            terms += " " + setting.label + " " + setting.help;
        }
    }
    return terms;
}

void ToggleMod(OverlayState& ov, std::size_t index, const std::string& key, bool enabled)
{
    if (!detail::CanManageMods(ov) || !ModExists(ov, index) || detail::ModKey(ov, index) != key ||
        ModEnabled(ov, index) == enabled)
    {
        return;
    }
    if (enabled && ov.cfg.mods.needs_consent && ov.cfg.mods.needs_consent(index) &&
        (!ov.cfg.mods.consent || !ov.cfg.mods.consent(index)))
    {
        return;
    }
    if (!ov.cfg.mods.toggle(index))
    {
        ov.failed_mods.insert(key);
        detail::PushToast(
            ov, std::format("Could not {} {}", enabled ? "enable" : "disable", ModName(ov, index)),
            kDanger);
        return;
    }
    ov.failed_mods.erase(key);
    detail::ApplyOverlayRuntimeSettings(ov);
}

Row ModSettingRow(OverlayState& ov, std::size_t index, std::size_t setting, const Setting& spec)
{
    auto get = [&ov, index, setting]
    { return ov.cfg.mods.setting ? ov.cfg.mods.setting(index, setting) : 0; };
    auto set = [&ov, index, setting](int value)
    {
        if (ov.cfg.mods.set_setting)
        {
            (void)ov.cfg.mods.set_setting(index, setting, value);
        }
    };
    std::string label = spec.label;
    if (spec.type == SettingType::Int)
    {
        return Slider(std::move(label), spec.min, spec.max, spec.step, spec.unit, get, set,
                      spec.help);
    }
    auto options = std::vector<std::string>{"Off", "On"};
    const bool is_choice = spec.type == SettingType::Choice;
    if (is_choice)
    {
        options = spec.labels.empty() ? spec.choices : spec.labels;
    }
    Row row = Choice(std::move(label), std::move(options), get, set, spec.help);
    row.toggle = !is_choice;
    return row;
}

bool WidgetVisible(const OverlayState& ov, std::size_t index, const Setting& spec)
{
    if (!spec.visible_when)
    {
        return true;
    }
    const int value =
        ov.cfg.mods.setting ? ov.cfg.mods.setting(index, spec.visible_when->index) : 0;
    return value == spec.visible_when->value;
}

bool WidgetEnabled(const OverlayState& ov, std::size_t index, const Setting& spec)
{
    if (!spec.enabled_when)
    {
        return true;
    }
    const int value =
        ov.cfg.mods.setting ? ov.cfg.mods.setting(index, spec.enabled_when->index) : 0;
    return value == spec.enabled_when->value;
}

void AppendWidget(OverlayState& ov, PageBuilder& builder, std::size_t index, std::size_t setting,
                  const Setting& spec)
{
    if (!WidgetEnabled(ov, index, spec))
    {
        Row row = Header(spec.label + " (disabled)");
        row.id = std::format("mod.setting.{}.{}.disabled", index, setting);
        builder.Add(std::move(row));
        return;
    }
    if (spec.type == SettingType::Section)
    {
        builder.Header(spec.label, std::format("mod.section.{}.{}", index, setting));
        return;
    }
    if (spec.type == SettingType::Page)
    {
        builder.Link(spec.label, std::format("mod.{}.page.{}", index, spec.key), {}, spec.help);
        return;
    }
    if (spec.type == SettingType::Action)
    {
        Row row = Action(
            spec.label,
            [&ov, index, setting]
            {
                if (ov.cfg.mods.action)
                {
                    ov.cfg.mods.action(index, setting);
                }
            },
            {}, {}, spec.help);
        row.enabled = ModEnabled(ov, index);
        if (!row.enabled)
        {
            row.help = "Enable this mod to run its actions.";
        }
        row.id = std::format("mod.setting.{}.{}", index, setting);
        builder.Add(std::move(row));
        return;
    }
    Row row = ModSettingRow(ov, index, setting, spec);
    row.id = std::format("mod.setting.{}.{}", index, setting);
    builder.Add(std::move(row));
}

void AppendModWidgetGroup(OverlayState& ov, PageBuilder& builder, std::size_t index,
                          std::size_t group_index, const std::vector<ModElement>& elements,
                          std::string_view section)
{
    const Manifest* info = ModInfo(ov, index);
    if (info == nullptr)
    {
        return;
    }
    bool header_added = false;
    for (const ModElement& element : elements)
    {
        if (element.setting_index >= info->settings.size())
        {
            continue;
        }
        const Setting& spec = info->settings[element.setting_index];
        if (!WidgetVisible(ov, index, spec))
        {
            continue;
        }
        if (!section.empty() && !header_added)
        {
            builder.Header(std::string(section),
                           std::format("mod.section.{}.{}.group", index, group_index));
            header_added = true;
        }
        if (element.page_link)
        {
            builder.Link(spec.label, element.page_id, {}, spec.help);
        }
        else
        {
            AppendWidget(ov, builder, index, element.setting_index, spec);
        }
    }
}

void AppendNativeModsPermissionRow(OverlayState& ov, PageBuilder& builder)
{
    if (ov.cfg.host.settings == nullptr || ui::detail::AssistsLocked(ov))
    {
        return;
    }
    Settings& st = *ov.cfg.host.settings;
    builder.Header("Mod Security", "group:mod_security");
    if (!st.allow_native_mods)
    {
        Row row = Action(
            "Allow Native Code Mods",
            [&ov, &st]
            {
                st.allow_native_mods = true;
                ui::detail::SaveCurrentSettings(ov);
                ui::detail::PushToast(ov, "Native code mods allowed",
                                      ui::detail::ActiveTheme(ov).accent);
            },
            [] { return std::string("Disabled"); },
            "Allow mods containing native code (.so/.dll) to run? Native code mods run with full "
            "system access and are not sandboxed. Enable only if you trust every installed mod.",
            "Allow native C/C++ mod plugins to load without passing a command-line flag.",
            "Caution");
        row.id = "mods.native_code";
        builder.Add(std::move(row));
        return;
    }
    Row row = Action(
        "Allow Native Code Mods",
        [&ov, &st]
        {
            st.allow_native_mods = false;
            ui::detail::SaveCurrentSettings(ov);
            ui::detail::PushToast(ov, "Native code mods disabled",
                                  ui::detail::ActiveTheme(ov).accent);
        },
        [] { return std::string("Enabled"); }, {},
        "Disable loading of unsandboxed native code (.so/.dll) mod plugins.", "Caution");
    row.id = "mods.native_code";
    builder.Add(std::move(row));
}

bool AllowedPlacementPage(std::string_view page_id) noexcept
{
    constexpr std::array<std::string_view, 22> kAllowed = {
        "play",
        "play.save_states",
        "play.memory_cards",
        "gameplay",
        "gameplay.pacing",
        "gameplay.recovery",
        "gameplay.balance",
        "gameplay.rewards",
        "gameplay.party_tools",
        "gameplay.party_editor",
        "display",
        "display.rendering",
        "display.color",
        "display.hud",
        "display.atmosphere",
        "display.fx",
        "audio",
        "controls",
        "controls.gamepad",
        "controls.keyboard",
        "controls.sticks",
        "controls.radial",
    };
    return std::ranges::contains(kAllowed, page_id);
}

std::string_view PlacementPageID(std::string_view raw, const PageRegistry& registry)
{
    if (raw.starts_with("tab:"))
    {
        const std::string_view tab_id = raw.substr(4U);
        const TabSpec* tab = registry.FindTab(tab_id);
        if (tab == nullptr)
        {
            return {};
        }
        return tab->root_page.empty() ? std::string_view(tab->id)
                                      : std::string_view(tab->root_page);
    }
    for (const std::string_view prefix : {"page:", "group:", "menu_group:"})
    {
        if (raw.starts_with(prefix))
        {
            return raw.substr(prefix.size());
        }
    }
    return raw;
}

std::optional<std::string> ResolvePlacement(const PageRegistry& registry, std::string_view raw)
{
    if (raw.empty())
    {
        return std::nullopt;
    }
    const std::string_view page_id = PlacementPageID(raw, registry);
    if (!AllowedPlacementPage(page_id) || registry.FindPage(page_id) == nullptr)
    {
        return std::nullopt;
    }
    return std::string(page_id);
}

std::function<bool(const MenuContext&)> ModEntryVisible(std::size_t index)
{
    return [index](const MenuContext& context)
    { return context.overlay != nullptr && ModExists(*context.overlay, index); };
}

std::function<bool(const MenuContext&)> ModEnabledVisible(std::size_t index)
{
    return [index](const MenuContext& context)
    { return context.overlay != nullptr && ModEnabled(*context.overlay, index); };
}

Contribution MakeContribution(std::string id, std::string page_id, std::string section,
                              std::string title, std::string help, std::string terms,
                              std::string owner, int order,
                              std::function<bool(const MenuContext&)> visible,
                              std::function<void(PageBuilder&, MenuContext&)> build)
{
    Contribution entry;
    entry.id = std::move(id);
    entry.page_id = std::move(page_id);
    entry.section_id = std::move(section);
    entry.title = std::move(title);
    entry.help = std::move(help);
    entry.terms = std::move(terms);
    entry.owner = std::move(owner);
    entry.order = order;
    entry.visible = std::move(visible);
    entry.build = std::move(build);
    return entry;
}

void AddModRootPage(PageRegistry& registry, OverlayState& ov, std::size_t index)
{
    PageSpec page;
    page.id = std::format("mod.{}", index);
    page.tab_id = "system";
    page.parent_id = "system.mods";
    page.title = ModName(ov, index);
    page.help = ModHelp(ov, index);
    page.keywords = ModKeywords(ov, index, ModInfo(ov, index));
    page.layout = PageLayoutKind::List;
    page.apply_changes_on_action = false;
    page.order = kModRootPageOrderBase + static_cast<int>(index);
    page.visible = ModEntryVisible(index);
    registry.AddPage(std::move(page));
}

bool PageSettingAllowed(const MenuContext& context, std::size_t index, std::size_t setting_index)
{
    if (context.overlay == nullptr || !ModExists(*context.overlay, index))
    {
        return false;
    }
    const Manifest* info = ModInfo(*context.overlay, index);
    if (info == nullptr || setting_index >= info->settings.size())
    {
        return false;
    }
    return WidgetVisible(*context.overlay, index, info->settings[setting_index]);
}

void AddModPageSpec(PageRegistry& registry, std::size_t index, std::size_t setting_index,
                    const Setting& spec, const std::string& parent_id)
{
    PageSpec page;
    page.id = std::format("mod.{}.page.{}", index, spec.key);
    page.parent_id = parent_id;
    const PageSpec* parent = registry.FindPage(parent_id);
    page.tab_id = parent != nullptr ? parent->tab_id : std::string("system");
    page.title = spec.label;
    page.help = spec.help;
    page.keywords = spec.label + " " + spec.help;
    page.layout = PageLayoutKind::List;
    page.apply_changes_on_action = false;
    page.order = kModChildPageOrderBase + spec.order;
    page.visible =
        [index, setting_index, local = page.tab_id == "system"](const MenuContext& context)
    {
        return PageSettingAllowed(context, index, setting_index) &&
               (local || ModEnabled(*context.overlay, index));
    };
    registry.AddPage(std::move(page));
}

void ContributeModToggleAndReset(PageRegistry& registry, OverlayState& ov, std::size_t index,
                                 const std::string& root_id, const std::string& name,
                                 const std::string& help, const std::string& terms)
{
    registry.Contribute(MakeContribution(std::format("mod.{:04}.toggle", index), root_id, {}, name,
                                         help, terms, name, kModToggleOrder, ModEntryVisible(index),
                                         [&ov, index](PageBuilder& builder, MenuContext&)
                                         { builder.Add(detail::ModToggle(ov, index)); }));
    if (!ov.cfg.mods.reset_settings)
    {
        return;
    }
    registry.Contribute(MakeContribution(
        std::format("mod.{:04}.reset", index), root_id, {}, name, help, terms, name, kModResetOrder,
        ModEntryVisible(index),
        [&ov, index](PageBuilder& builder, MenuContext&)
        {
            Row row = Action(
                "Reset to defaults", [&ov, index] { ov.cfg.mods.reset_settings(index); }, {},
                "Reset all settings for " + ModName(ov, index) + "?");
            row.id = std::format("mod.reset.{}", index);
            builder.Add(std::move(row));
        }));
}

using ModGroups = std::map<std::pair<std::string, std::string>, std::vector<ModElement>>;

ModGroups CollectModGroups(PageRegistry& registry, std::size_t index, const Manifest& info,
                           const std::string& root_id)
{
    ModGroups groups;
    for (std::size_t setting_index = 0U; setting_index < info.settings.size(); ++setting_index)
    {
        const Setting& spec = info.settings[setting_index];
        std::string target = root_id;
        if (!spec.parent.empty())
        {
            target = std::format("mod.{}.page.{}", index, spec.parent);
        }
        if (const auto placed = ResolvePlacement(registry, spec.placement))
        {
            target = *placed;
        }
        const bool page_link = spec.type == SettingType::Page;
        if (page_link)
        {
            AddModPageSpec(registry, index, setting_index, spec, target);
        }
        groups[{target, spec.section}].push_back(ModElement{
            .setting_index = setting_index,
            .page_id = page_link ? std::format("mod.{}.page.{}", index, spec.key) : std::string{},
            .order = spec.order,
            .page_link = page_link});
    }
    return groups;
}

void ContributeModGroups(PageRegistry& registry, OverlayState& ov, std::size_t index,
                         const std::string& name, const std::string& help, const std::string& terms,
                         const ModGroups& groups)
{
    std::size_t group_index = 0U;
    for (const auto& [key, elements] : groups)
    {
        const auto& [target, section] = key;
        std::vector<ModElement> sorted = elements;
        std::ranges::sort(sorted,
                          [](const ModElement& a, const ModElement& b)
                          {
                              if (a.order != b.order)
                              {
                                  return a.order < b.order;
                              }
                              return a.setting_index < b.setting_index;
                          });
        const int order = sorted.empty() ? 0 : sorted.front().order;
        const std::vector<ModElement> captured = std::move(sorted);
        const std::string group_section = section;
        const std::size_t current_group = group_index++;
        registry.Contribute(MakeContribution(
            std::format("mod.{:04}.group.{:04}", index, current_group), target, section, name, help,
            terms, name, order,
            target.starts_with("mod.") ? ModEntryVisible(index) : ModEnabledVisible(index),
            [&ov, index, current_group, captured, group_section](PageBuilder& builder, MenuContext&)
            { AppendModWidgetGroup(ov, builder, index, current_group, captured, group_section); }));
    }
}

void ContributeNativeSecurity(PageRegistry& registry, OverlayState& ov)
{
    registry.Contribute(MakeContribution(
        "mods.native_code", "system.mods", {}, {}, {}, {}, "system", kModNativeSecurityOrder,
        [](const MenuContext& ctx)
        {
            return ctx.overlay != nullptr && ctx.overlay->cfg.host.settings != nullptr &&
                   !ui::detail::AssistsLocked(*ctx.overlay);
        },
        [&ov](PageBuilder& builder, MenuContext&) { AppendNativeModsPermissionRow(ov, builder); }));
}

} // namespace

Row detail::ModToggle(OverlayState& ov, std::size_t index)
{
    const std::string name = ModName(ov, index);
    const PackSwitch pack = DescribeMod(ov, index);
    std::string confirm;
    if (!pack.on && ov.cfg.mods.needs_consent && ov.cfg.mods.needs_consent(index))
    {
        confirm =
            std::format("{} uses Game internals: it reads and changes the game's internal data and "
                        "functions. This access is unstable, may break when the game updates, and "
                        "can break the game or your save. Enable only mods you trust.",
                        name);
    }
    Row row = Action(
        name, [&ov, index, key = ModKey(ov, index), enabled = !pack.on]
        { ToggleMod(ov, index, key, enabled); }, {}, std::move(confirm), ModHelp(ov, index));
    row.id = std::format("mod.toggle.{}", index);
    row.pack = pack;
    if (pack.status == PackStatusLabel::NeedsRestart)
    {
        row.help = "Restart to apply the selected media. " + row.help;
    }
    return row;
}

void ModMenuContributor::Contribute(MenuContext& context, PageRegistry& registry)
{
    (void)context;
    if (m_overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *m_overlay;
    if (!ui::detail::CanManageMods(ov))
    {
        return;
    }
    const std::size_t count = ov.cfg.mods.count();
    for (std::size_t index = 0U; index < count; ++index)
    {
        const Manifest* info = ModInfo(ov, index);
        const std::string name = ModName(ov, index);
        const std::string help = ModHelp(ov, index);
        const std::string terms = ModKeywords(ov, index, info);
        registry.Contribute(MakeContribution(
            std::format("mod.toggle.{}", index), "system.mods", {}, name, help, terms, name,
            kModInfoOrderBase + static_cast<int>(index), ModEntryVisible(index), {}));
        if (info == nullptr || info->settings.empty())
        {
            continue;
        }
        AddModRootPage(registry, ov, index);
        const std::string root_id = std::format("mod.{}", index);
        ContributeModToggleAndReset(registry, ov, index, root_id, name, help, terms);
        const ModGroups groups = CollectModGroups(registry, index, *info, root_id);
        ContributeModGroups(registry, ov, index, name, help, terms, groups);
    }
    if (count > 0U || (ov.cfg.host.settings && ov.cfg.host.settings->allow_native_mods))
    {
        ContributeNativeSecurity(registry, ov);
    }
}

} // namespace ui
