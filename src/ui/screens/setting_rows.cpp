#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{

void CopySettingValue(const SettingSpec& spec, const Settings& from, Settings& to)
{
    if (spec.get_bool != nullptr && spec.set_bool != nullptr)
    {
        spec.set_bool(to, spec.get_bool(from));
    }
    else if (spec.get_int != nullptr && spec.set_int != nullptr)
    {
        spec.set_int(to, spec.get_int(from));
    }
    else if (spec.get_float != nullptr && spec.set_float != nullptr)
    {
        spec.set_float(to, spec.get_float(from));
    }
    else if (spec.get_string != nullptr && spec.set_string != nullptr)
    {
        spec.set_string(to, spec.get_string(from));
    }
}

std::string BadgeForApplyMode(ApplyMode mode)
{
    if (mode == ApplyMode::Restart)
    {
        return "Restart";
    }
    return mode == ApplyMode::OnQuit ? std::string("On quit") : std::string{};
}

std::vector<DynamicChoice> EffectiveDynamicChoices(const SettingSpec& spec, const Settings& st,
                                                   const DynamicChoicesRegistry* registry)
{
    std::vector<DynamicChoice> choices =
        registry != nullptr ? registry->Resolve(spec) : std::vector<DynamicChoice>{};
    if (choices.empty())
    {
        choices.push_back({"", "Default"});
    }
    const std::string cur = spec.get_string != nullptr ? spec.get_string(st) : std::string{};
    if (!cur.empty() &&
        std::ranges::none_of(choices, [&](const DynamicChoice& c) { return c.config_name == cur; }))
    {
        choices.push_back({cur, cur + " (unavailable)"});
    }
    return choices;
}

ui::Row DynamicChoiceRow(const SettingSpec* p, Settings& st, const DynamicChoicesRegistry* registry)
{
    const std::vector<DynamicChoice> choices = EffectiveDynamicChoices(*p, st, registry);
    std::vector<std::string> labels;
    labels.reserve(choices.size());
    for (const DynamicChoice& c : choices)
    {
        labels.push_back(c.label);
    }
    return ui::Choice(
        std::string(p->label), std::move(labels),
        [&st, p, choices]()
        {
            const std::string val = p->get_string != nullptr ? p->get_string(st) : std::string{};
            const auto it = std::ranges::find_if(choices, [&](const DynamicChoice& c)
                                                 { return c.config_name == val; });
            return it == choices.end() ? 0 : static_cast<int>(it - choices.begin());
        },
        [&st, p, choices](int idx)
        {
            if (p->set_string != nullptr && idx >= 0 && std::cmp_less(idx, choices.size()))
            {
                p->set_string(st, choices[static_cast<std::size_t>(idx)].config_name);
            }
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
}

ui::Row BoolRow(const SettingSpec* p, Settings& st, std::string badge)
{
    ui::Row row = ui::Choice(
        std::string(p->label), {"Off", "On"},
        [&st, p] { return (p->get_bool != nullptr && p->get_bool(st)) ? 1 : 0; },
        [&st, p](int v)
        {
            if (p->set_bool != nullptr)
            {
                p->set_bool(st, v != 0);
            }
        },
        std::string(p->help), std::move(badge));
    row.toggle = true;
    return row;
}

ui::Row ChoiceRow(const SettingSpec* p, Settings& st, std::string badge)
{
    auto choices = p->choices;
    if (!st.developer_mode && p->menu_choice_count > 0 && p->menu_choice_count < choices.size())
    {
        const int value = p->get_int != nullptr ? p->get_int(st) : p->default_int;
        // Never relabel a choice already selected by an older profile or a pack.
        if (std::cmp_less(ChoiceIndexForValue(*p, value), p->menu_choice_count))
        {
            choices = choices.first(p->menu_choice_count);
        }
    }
    std::vector<std::string> opts;
    opts.reserve(choices.size());
    for (const ChoiceOption& c : choices)
    {
        opts.emplace_back(c.label);
    }
    auto row = ui::Choice(
        std::string(p->label), std::move(opts),
        [&st, p]
        {
            return ChoiceIndexForValue(*p, p->get_int != nullptr ? p->get_int(st) : p->default_int);
        },
        [&st, p](int idx)
        {
            if (p->set_int != nullptr)
            {
                p->set_int(st, ChoiceValueForIndex(*p, idx));
            }
        },
        std::string(p->help), std::move(badge));
    // Custom describes manual edits. Keep its label available without making
    // it a no-op step between the last preset and the first.
    constexpr std::array<std::string_view, 2> kPresets{"video.look_preset", "video.scene_preset"};
    if (std::ranges::contains(kPresets, p->id))
    {
        --row.max;
    }
    return row;
}

ui::Row RangeRow(const SettingSpec* p, Settings& st, std::string badge)
{
    if (p->type == SettingType::IntRange)
    {
        return ui::Slider(
            std::string(p->label), p->int_min, p->int_max, p->int_step, std::string(p->unit),
            [&st, p] { return p->get_int != nullptr ? p->get_int(st) : p->default_int; },
            [&st, p](int v)
            {
                if (p->set_int != nullptr)
                {
                    p->set_int(st, v);
                }
            },
            std::string(p->help), std::move(badge));
    }
    return ui::Slider(
        std::string(p->label), static_cast<int>(std::lround(p->float_min * kPercentF)),
        static_cast<int>(std::lround(p->float_max * kPercentF)),
        static_cast<int>(std::lround(p->float_step * kPercentF)), std::string(p->unit),
        [&st, p]
        {
            const float v = p->get_float != nullptr ? p->get_float(st) : p->default_float;
            return static_cast<int>(std::lround(v * kPercentF));
        },
        [&st, p](int v)
        {
            if (p->set_float != nullptr)
            {
                p->set_float(st, static_cast<float>(v) / kPercentF);
            }
        },
        std::string(p->help), std::move(badge));
}

ui::Row BuildSettingRow(const SettingSpec& spec, Settings& st,
                        const DynamicChoicesRegistry* choices)
{
    const SettingSpec* p = &spec;
    std::string badge = BadgeForApplyMode(spec.apply_mode);
    if (spec.type == SettingType::Bool)
    {
        return BoolRow(p, st, std::move(badge));
    }
    if (spec.type == SettingType::Choice)
    {
        return ChoiceRow(p, st, std::move(badge));
    }
    if (spec.type == SettingType::String && spec.has_dynamic_choices)
    {
        return DynamicChoiceRow(p, st, choices);
    }
    if (spec.type == SettingType::IntRange || spec.type == SettingType::FloatRange)
    {
        return RangeRow(p, st, std::move(badge));
    }
    return ui::Header(std::string(spec.label));
}

std::string_view LocalizedSettingText(const ui::Localization& localization, const SettingSpec& spec,
                                      std::string_view suffix, std::string_view fallback)
{
    const std::string primary = SettingTextId(spec.id).append(suffix);
    if (spec.alias_id.empty())
    {
        return localization.Text(primary, fallback);
    }
    const std::string alias = SettingTextId(spec.alias_id).append(suffix);
    return localization.Text(primary, localization.Text(alias, fallback));
}

}

void ResetBindings(OverlayState& ov)
{
    ov.bindings = DefaultKeybindings();
    ov.rebind.Cancel();
    SaveCurrentKeybindings(ov);
    PushToast(ov, "Controls reset to defaults", ActiveTheme(ov).accent);
}

void ResetAllSettings(OverlayState& ov)
{
    if (ov.cfg.settings != nullptr)
    {
        const std::filesystem::path saved_disc = ov.cfg.settings->disc;
        *ov.cfg.settings = Settings{};
        ov.cfg.settings->disc = saved_disc;
        if (ov.cfg.cheats != nullptr)
        {
            ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
        }
        SaveCurrentSettings(ov);
    }
    ResetBindings(ov);
}

void ResetSettingsPage(OverlayState& ov, SettingPage page, std::string_view toast)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    Settings& st = *ov.cfg.settings;
    const Settings defaults{};
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page)
        {
            CopySettingValue(spec, defaults, st);
        }
    }
    if (ov.cfg.cheats != nullptr)
    {
        ov.cfg.cheats->SetSettings(st.cheats);
    }
    SaveCurrentSettings(ov);
    PushToast(ov, std::string(toast), ActiveTheme(ov).accent);
}

std::string SlotDetail(const OverlayState& ov, int slot)
{
    const SaveSlotSummary& s = ov.slots[static_cast<std::size_t>(slot - 1)].summary;
    if (s.corrupted)
    {
        return std::string(ov.localization.Text("value.unreadable", "unreadable"));
    }
    return s.occupied ? FormatSlotTimestamp(s.timestamp_sec)
                      : std::string(ov.localization.Text("value.empty", "empty"));
}

bool HasRealChoice(const SettingSpec& spec, const Settings& st,
                   const DynamicChoicesRegistry* choices)
{
    if (spec.type == SettingType::Choice)
    {
        return spec.choices.size() > 1U;
    }
    if (spec.type == SettingType::String && spec.has_dynamic_choices)
    {
        return EffectiveDynamicChoices(spec, st, choices).size() > 1U;
    }
    return true;
}

ui::Row RowForSetting(const SettingSpec& spec, Settings& st, const DynamicChoicesRegistry* choices)
{
    auto row = BuildSettingRow(spec, st, choices);
    row.setting_id = spec.id;
    if (!spec.menu_help.empty())
    {
        row.help = spec.menu_help;
    }
    return row;
}

std::string SettingTextId(std::string_view setting_id)
{
    return std::string("setting.").append(setting_id);
}

void LocalizeSettingRows(const ui::Localization& localization, std::span<ui::Row> rows)
{
    for (auto& row : rows)
    {
        if (row.setting_id.empty())
        {
            continue;
        }
        const auto* spec = FindSetting(row.setting_id);
        if (spec == nullptr)
        {
            continue;
        }
        row.label = LocalizedSettingText(localization, *spec, ".label", row.label);
        row.help = LocalizedSettingText(localization, *spec, ".help", row.help);
        if (spec->type == SettingType::Bool && row.options.size() == 2U)
        {
            row.options.front() = localization.Text("value.off", row.options.front());
            row.options.back() = localization.Text("value.on", row.options.back());
        }
        for (std::size_t i = 0U; i < std::min(spec->choices.size(), row.options.size()); ++i)
        {
            const std::string suffix = std::string(".choice.").append(spec->choices[i].config_name);
            row.options[i] = LocalizedSettingText(localization, *spec, suffix, row.options[i]);
        }
    }
}

void AppendSettingRows(std::vector<ui::Row>& rows, Settings& st, SettingPage page, SettingTier tier,
                       bool vanilla, bool skip_cheats, const DynamicChoicesRegistry* choices)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page && spec.menu_tier == tier && !(vanilla && spec.vanilla_off) &&
            !(skip_cheats && spec.section == "cheats") && HasRealChoice(spec, st, choices))
        {
            rows.push_back(RowForSetting(spec, st, choices));
        }
    }
}

void AppendSectionRows(std::vector<ui::Row>& rows, Settings& st, std::string_view section,
                       bool vanilla, const DynamicChoicesRegistry* choices)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section == section && !(vanilla && spec.vanilla_off) &&
            HasRealChoice(spec, st, choices))
        {
            rows.push_back(RowForSetting(spec, st, choices));
        }
    }
}

bool AppendSettingById(std::vector<ui::Row>& rows, Settings& st, std::string_view id, bool vanilla,
                       const DynamicChoicesRegistry* choices)
{
    const SettingSpec* spec = FindSetting(id);
    if (spec == nullptr || (vanilla && spec->vanilla_off) || !HasRealChoice(*spec, st, choices))
    {
        return false;
    }
    rows.push_back(RowForSetting(*spec, st, choices));
    return true;
}

bool AppendSettingsById(std::vector<ui::Row>& rows, Settings& st,
                        std::initializer_list<std::string_view> ids, bool vanilla,
                        const DynamicChoicesRegistry* choices)
{
    bool added = false;
    for (const std::string_view id : ids)
    {
        added = AppendSettingById(rows, st, id, vanilla, choices) || added;
    }
    return added;
}

ui::Row MakeCommandRow(OverlayState& ov, const CmdRowSpec& s)
{
    return ui::Action(
        s.label, [&ov, cmd = s.cmd] { DispatchCommand(ov, cmd); }, {}, s.confirm, s.help);
}

std::string SubViewTextId(ui::SubViewKind kind)
{
    static constexpr auto kIds = std::to_array<std::string_view>({
        "none",
        "save_states",
        "boosters",
        "gamepad_bindings",
        "keyboard_bindings",
        "memory_cards",
        "radial_slots",
        "gameplay",
        "recovery",
        "session",
        "display_filters",
        "textures",
        "display_color",
        "display_hud",
        "sound_output",
        "sound_behavior",
        "stick_tuning",
        "search",
        "mods",
        "mod_store",
        "game_fixes",
        "qol",
        "party_editor",
        "startup",
        "display_experimental",
        "cheats_rewards",
        "cheats_battle",
        "cheats_skills",
        "cheats_exploration",
        "cheats_minigames",
        "cheats_level_lock",
        "cheats_party_actions",
    });
    const auto index = static_cast<std::size_t>(kind);
    return std::string("submenu.").append(kIds.at(index));
}

ui::Row LocalizeAction(const ui::Localization& localization, std::string_view id, ui::Row row)
{
    const std::string key(id);
    row.label = localization.Text(key + ".label", row.label);
    if (!row.help.empty())
    {
        row.help = localization.Text(key + ".help", row.help);
    }
    if (!row.confirm.empty())
    {
        row.confirm = localization.Text(key + ".confirm", row.confirm);
    }
    return row;
}

ui::Row MakeSubRow(OverlayState& ov, const char* label, ui::SubViewKind kind,
                   std::function<std::string()> detail, const char* help)
{
    return LocalizeAction(
        ov.localization, SubViewTextId(kind),
        ui::SubViewRow(label, [&ov, kind] { ov.menu.ShowSubView(kind); }, std::move(detail), help));
}

ui::Row MakeSettingRow(const SettingSpec& spec, Settings& settings,
                       const DynamicChoicesRegistry* choices)
{
    return RowForSetting(spec, settings, choices);
}

}
