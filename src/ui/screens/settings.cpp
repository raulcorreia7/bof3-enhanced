#include "console/memcard.h"

#include "base/fs.h"
#include "base/log.h"
#include "runtime/diagnostics/audio_recorder.h"
#if BOF3_FEATURE_CHEATS
#include "features/cheats/cheats.h"
#endif
#include "base/localization.h"
#include "base/math.h"
#include "base/strings.h"
#include "base/utf8.h"
#include "base/worker.h"
#include "features/mods/v1/manifest.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/gameplay.h"
#include "runtime/input/keybindings.h"
#include "runtime/machine.h"
#include "runtime/saves/saves.h"
#include "runtime/settings/options.h"
#include "runtime/settings/settings_table.h"
#include "runtime/ui_skin.h"
#include "ui/screens/console.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/views.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{
constexpr float kMinVisibleAlpha = 0.01F;
constexpr float kPercentF = 100.0F;
constexpr int kPercentStep = 5;
constexpr int kStickMaxPercent = 95;
constexpr int kTriggerMinPercent = 5;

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
#if BOF3_FEATURE_CHEATS
        if (ov.cfg.cheats != nullptr)
        {
            ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
        }
#endif
        SaveCurrentSettings(ov);
    }
    ResetBindings(ov);
}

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
#if BOF3_FEATURE_CHEATS
    if (ov.cfg.cheats != nullptr)
    {
        ov.cfg.cheats->SetSettings(st.cheats);
    }
#endif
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

std::string BadgeForApplyMode(ApplyMode mode)
{
    if (mode == ApplyMode::Restart)
    {
        return "Restart";
    }
    return mode == ApplyMode::OnQuit ? std::string("On quit") : std::string{};
}

std::vector<DynamicChoice> EffectiveDynamicChoices(const SettingSpec& spec, const Settings& st)
{
    std::vector<DynamicChoice> choices = ResolveDynamicChoices(spec);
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

ui::Row DynamicChoiceRow(const SettingSpec* p, Settings& st)
{
    const std::vector<DynamicChoice> choices = EffectiveDynamicChoices(*p, st);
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

bool HasRealChoice(const SettingSpec& spec, const Settings& st)
{
    if (spec.type == SettingType::Choice)
    {
        return spec.choices.size() > 1U;
    }
    if (spec.type == SettingType::String && spec.has_dynamic_choices)
    {
        return EffectiveDynamicChoices(spec, st).size() > 1U;
    }
    return true;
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

ui::Row BuildSettingRow(const SettingSpec& spec, Settings& st)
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
        return DynamicChoiceRow(p, st);
    }
    if (spec.type == SettingType::IntRange || spec.type == SettingType::FloatRange)
    {
        return RangeRow(p, st, std::move(badge));
    }
    return ui::Header(std::string(spec.label));
}

ui::Row RowForSetting(const SettingSpec& spec, Settings& st)
{
    auto row = BuildSettingRow(spec, st);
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
                       bool vanilla, bool skip_cheats = false)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page && spec.menu_tier == tier && !(vanilla && spec.vanilla_off) &&
            !(skip_cheats && spec.section == "cheats") && HasRealChoice(spec, st))
        {
            rows.push_back(RowForSetting(spec, st));
        }
    }
}

void AppendSectionRows(std::vector<ui::Row>& rows, Settings& st, std::string_view section,
                       bool vanilla = false)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section == section && !(vanilla && spec.vanilla_off) && HasRealChoice(spec, st))
        {
            rows.push_back(RowForSetting(spec, st));
        }
    }
}

bool AppendSettingById(std::vector<ui::Row>& rows, Settings& st, std::string_view id, bool vanilla)
{
    const SettingSpec* spec = FindSetting(id);
    if (spec == nullptr || (vanilla && spec->vanilla_off) || !HasRealChoice(*spec, st))
    {
        return false;
    }
    rows.push_back(RowForSetting(*spec, st));
    return true;
}

bool AppendSettingsById(std::vector<ui::Row>& rows, Settings& st,
                        std::initializer_list<std::string_view> ids, bool vanilla)
{
    bool added = false;
    for (const std::string_view id : ids)
    {
        added = AppendSettingById(rows, st, id, vanilla) || added;
    }
    return added;
}

struct CmdRowSpec
{
    const char* label;
    OverlayCommand cmd;
    const char* confirm;
    const char* help;
};

constexpr CmdRowSpec kCardSave{"Save to Card", OverlayCommand::CardSave, "",
                               "Open the game's save menu while standing still in the field."};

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

bool CanManageMods(const OverlayState& ov) noexcept
{
    return !ov.cfg.vanilla && ov.cfg.mod_count && ov.cfg.mod_name && ov.cfg.mod_enabled &&
           ov.cfg.toggle_mod;
}

ui::SubViewKind GameCategoryFor(const SettingSpec& spec)
{
    using Kind = ui::SubViewKind;
    const auto id = spec.id;
    if (spec.section == "cheats")
    {
        return Kind::None;
    }
    if (spec.section == "fixes")
    {
        return Kind::GameFixes;
    }
    if (spec.section == "qol")
    {
        return Kind::QualityOfLife;
    }
    if (id.starts_with("gameplay.rewind_") || id == "gameplay.suspend_on_quit" ||
        id == "gameplay.crash_backup_minutes" || id == "gameplay.auto_save_area")
    {
        return Kind::RecoverySettings;
    }
    if (id == "gameplay.developer_mode")
    {
        return Kind::None;
    }
    return Kind::GameplaySettings;
}

struct SceneGroup
{
    const char* name;
    const char* help;
    static constexpr std::size_t kMaxSettings = 5;
    std::array<std::string_view, kMaxSettings> settings;
};

constexpr std::array<SceneGroup, 4> kSceneGroups = {{
    {"Lighting",
     "Control how far light travels and how it catches the edges of sprites.",
     {"video.radiance_cascades", "video.light_intensity", "video.light_reach", "video.light_shafts",
      "video.rim_lighting"}},
    {"Shadows",
     "Ground characters and soften the corners of the scene.",
     {"video.soft_shadows", "video.shadow_strength", "video.ambient_occlusion"}},
    {"Time & Weather",
     "Choose a time of day, a moving sky and local weather outdoors.",
     {"video.day_night_cycle", "video.environment_light", "video.weather", "video.mist",
      "video.ambient_particles"}},
    {"Color & Surfaces",
     "Adjust the palette, texture detail, water and footstep effects.",
     {"video.color_grade", "video.scene_detail", "video.water_effects",
      "video.footstep_particles"}},
}};

ui::SubViewKind DisplayCategoryFor(std::string_view id)
{
    using Kind = ui::SubViewKind;
    if (id.starts_with("video.tex") || id == "video.aa_mode" || id == "video.precise_geometry" ||
        id == "video.motion_interpolation")
    {
        return Kind::TextureSettings;
    }
    if (id.starts_with("video.hud") || id == "video.metrics_hud_mode" ||
        id == "gameplay.input_display" || id == "video.flash_reduction")
    {
        return Kind::DisplayHud;
    }
    if (id == "video.scene_preset" ||
        std::ranges::any_of(kSceneGroups, [id](const auto& group)
                            { return std::ranges::contains(group.settings, id); }))
    {
        return Kind::DisplayExperimental;
    }
    if (id == "video.present_shader" || id == "video.post_aa" || id == "video.display_effect")
    {
        return Kind::DisplayFilters;
    }
    return Kind::DisplayColor;
}

ui::SubViewKind CategoryFor(const SettingSpec& spec)
{
    using Kind = ui::SubViewKind;
    const auto id = spec.id;
    switch (spec.menu_page)
    {
    case SettingPage::Game:
        return GameCategoryFor(spec);
    case SettingPage::Display:
        return DisplayCategoryFor(id);
    case SettingPage::Sound:
        return id == "audio.device" || id == "audio.latency" || id == "audio.low_pass" ||
                       id == "audio.character"
                   ? Kind::SoundOutput
                   : Kind::SoundBehavior;
    default:
        return Kind::None;
    }
}

void AppendCategoryRows(std::vector<ui::Row>& rows, Settings& st, ui::SubViewKind kind,
                        bool vanilla)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_tier == SettingTier::Advanced && CategoryFor(spec) == kind &&
            !(vanilla && spec.vanilla_off) && HasRealChoice(spec, st))
        {
            rows.push_back(RowForSetting(spec, st));
        }
    }
}

void AddCategory(OverlayState& ov, Settings& st, ui::Tab& t, ui::SubViewKind kind,
                 const char* label, const char* help)
{
    // Do not show empty categories when a feature or platform is stripped.
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_tier == SettingTier::Advanced && CategoryFor(spec) == kind &&
            !(ov.cfg.vanilla && spec.vanilla_off) && HasRealChoice(spec, st))
        {
            t.rows.push_back(MakeSubRow(ov, label, kind, {}, help));
            return;
        }
    }
}

void AddLanguageRow(OverlayState& ov, std::vector<ui::Row>& rows)
{
    if (ov.cfg.vanilla || ov.cfg.languages.empty() || !ov.cfg.language_index ||
        !ov.cfg.select_language)
    {
        return;
    }
    constexpr std::string_view kLabel = "Language";
    const auto translated = ov.localization.Text("action.language.label", kLabel);
    auto label =
        translated == kLabel ? std::string(kLabel) : std::format("{} / {}", kLabel, translated);
    const auto help = ov.localization.Text(
        "action.language.help",
        "Change the menu language. Game dialogue stays in its original language.");
    rows.push_back(ui::Choice(
        std::move(label), ov.cfg.languages, ov.cfg.language_index,
        [&ov](int index)
        {
            if (!ov.cfg.select_language(index))
            {
                PushToast(ov, "Could not change language", theme::kDanger);
            }
        },
        std::string(help)));
}

#if BOF3_FEATURE_REWIND
ui::Row MakeRewindRow(OverlayState& ov, Settings& st)
{
    auto detail = [&ov, &st]() -> std::string
    {
        if (!st.rewind_enabled)
        {
            return std::string(ov.localization.Text("value.off", "Off"));
        }
        const float sec = RewindBufferedSeconds(ov);
        if (RewindFrameCount(ov) == 0U || sec <= 0.0F)
        {
            return std::string(ov.localization.Text("value.empty", "Empty"));
        }
        return std::format("{:.0f}s", sec);
    };
    if (!st.rewind_enabled)
    {
        return LocalizeAction(ov.localization, "action.rewind",
                              ui::Action(
                                  "Rewind Timeline",
                                  [&ov, &st]
                                  {
                                      st.rewind_enabled = true;
                                      SaveCurrentSettings(ov);
                                  },
                                  std::move(detail),
                                  "Rewind history is currently off. Enable rewind recording now?",
                                  "Scrub backward through recent gameplay frames."));
    }
    return LocalizeAction(
        ov.localization, "action.rewind",
        ui::Action(
            "Rewind Timeline", [&ov] { DispatchCommand(ov, OverlayCommand::OpenRewind); },
            std::move(detail), {}, "Scrub backward through recent gameplay frames."));
}
#endif

void AppendQuickSlotRows(OverlayState& ov, std::vector<ui::Row>& rows)
{
    rows.push_back(LocalizeAction(ov.localization, "action.quick_save",
                                  ui::Action(
                                      "Quick Save",
                                      [&ov]
                                      {
                                          DoSaveSlot(ov, ov.active_slot);
                                          CloseAllMenus(ov);
                                      },
                                      [&ov]
                                      {
                                          return std::format(
                                              "{} {}", ov.localization.Text("value.slot", "Slot"),
                                              ov.active_slot);
                                      },
                                      {}, "Save immediately to the active quick slot.")));
    rows.push_back(LocalizeAction(
        ov.localization, "action.quick_load",
        ui::Action(
            "Quick Load",
            [&ov]
            {
                const auto idx = static_cast<std::size_t>(ov.active_slot - 1);
                if (!ov.slots[idx].summary.occupied)
                {
                    PushToast(ov, std::format("Slot {} is empty", ov.active_slot),
                              ActiveTheme(ov).accent);
                    return;
                }
                DoLoadSlot(ov, ov.active_slot);
            },
            [&ov] { return SlotDetail(ov, ov.active_slot); }, {},
            "Load the active quick save slot, also one saved in an earlier session of this "
            "build.")));
}

void AppendQuickActions(OverlayState& ov, [[maybe_unused]] Settings& st, std::vector<ui::Row>& rows)
{
    rows.push_back(ui::Header("Save & Rewind"));
    AppendQuickSlotRows(ov, rows);
    rows.push_back(MakeSubRow(ov, "Save States", ui::SubViewKind::SaveStates, {},
                              "Open the 2x5 save-state grid to load, save, or delete slots."));
    if (ov.cfg.open_card_save)
    {
        rows.push_back(
            LocalizeAction(ov.localization, "action.card_save", MakeCommandRow(ov, kCardSave)));
    }
#if BOF3_FEATURE_REWIND
    rows.push_back(MakeRewindRow(ov, st));
#endif
    rows.push_back(ui::Header("Extras"));
}

void AddPlayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    static constexpr CmdRowSpec kResume{"Resume", OverlayCommand::Resume, "",
                                        "Return immediately to the game."};
    static constexpr CmdRowSpec kReturnTitle{
        "Return to Title", OverlayCommand::ReturnToTitle,
        "Return to the title screen? Unsaved progress is lost.",
        "Reboot the game to its title screen."};
    static constexpr CmdRowSpec kSoftReset{
        "Soft Reset", OverlayCommand::SoftReset,
        "Restart the console from boot? Unsaved progress is lost.",
        "Restart the emulated console from boot."};
    static constexpr CmdRowSpec kExit{"Exit Game", OverlayCommand::ExitGame, "Exit the game?",
                                      "Close the port and return to the desktop."};
    const bool vanilla = ov.cfg.vanilla;
    t.rows.push_back(LocalizeAction(ov.localization, "action.resume", MakeCommandRow(ov, kResume)));
    if (!vanilla)
    {
        AppendQuickActions(ov, st, t.rows);
    }
#if BOF3_FEATURE_SCREENSHOT
    static constexpr CmdRowSpec kShot{"Screenshot", OverlayCommand::TakeScreenshot, "",
                                      "Capture a clean screenshot of the game viewport."};
    t.rows.push_back(
        LocalizeAction(ov.localization, "action.screenshot", MakeCommandRow(ov, kShot)));
#endif
    t.rows.push_back(ui::Header("Leave Game"));
    t.rows.push_back(
        LocalizeAction(ov.localization, "action.return_title", MakeCommandRow(ov, kReturnTitle)));
    t.rows.push_back(
        LocalizeAction(ov.localization, "action.soft_reset", MakeCommandRow(ov, kSoftReset)));
    t.rows.push_back(LocalizeAction(ov.localization, "action.exit", MakeCommandRow(ov, kExit)));
}

bool IsSettingModified(const SettingSpec& spec, const Settings& st)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        return spec.get_bool(st) != spec.default_bool;
    }
    if ((spec.type == SettingType::Choice || spec.type == SettingType::IntRange) &&
        spec.get_int != nullptr)
    {
        return spec.get_int(st) != spec.default_int;
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        return std::fabs(spec.get_float(st) - spec.default_float) > kMinVisibleAlpha;
    }
    return false;
}

std::string SectionModifiedSummary(const Settings& st, std::string_view section)
{
    int modified = 0;
    int total = 0;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section != section || spec.menu_page == SettingPage::None ||
            !HasRealChoice(spec, st))
        {
            continue;
        }
        ++total;
        if (IsSettingModified(spec, st))
        {
            ++modified;
        }
    }
    return modified > 0 ? std::format("{} of {} on", modified, total) : std::string();
}

void AppendGameplayEnhancedRows(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.rows.push_back(ui::Header("General"));
    AddLanguageRow(ov, t.rows);
    AppendSettingById(t.rows, st, "qol.message_speed", false);
    AppendSettingById(t.rows, st, "qol.fast_forward_speed", false);
    t.rows.push_back(ui::Header("Gameplay Options"));
    t.rows.push_back(MakeSubRow(
        ov, "Game Fixes", ui::SubViewKind::GameFixes,
        [&st] { return SectionModifiedSummary(st, "fixes"); },
        "Optional corrections for original game bugs."));
    t.rows.push_back(MakeSubRow(
        ov, "Quality of Life", ui::SubViewKind::QualityOfLife,
        [&st] { return SectionModifiedSummary(st, "qol"); },
        "Fast-forward, text speed, loading, movement and startup options."));
#if BOF3_FEATURE_CHEATS
    t.rows.push_back(MakeSubRow(
        ov, "Cheats", ui::SubViewKind::Boosters,
        [&st] { return SectionModifiedSummary(st, "cheats"); },
        "Rewards, encounters, recovery, RNG, shop prices and the Party Editor."));
#endif
    t.rows.push_back(ui::Header("Saves & Content"));
#if BOF3_FEATURE_REWIND
    AddCategory(ov, st, t, ui::SubViewKind::RecoverySettings, "Autosave & Rewind",
                "Automatic saves, suspend and rewind history.");
#else
    AddCategory(ov, st, t, ui::SubViewKind::RecoverySettings, "Autosave",
                "Automatic saves and suspend.");
#endif
    t.rows.push_back(MakeSubRow(
        ov, "Memory Cards", ui::SubViewKind::MemoryCards,
        [&st] { return st.memcard_slot1.empty() ? std::string("card1.mcr") : st.memcard_slot1; },
        "Manage PS1 memory card images."));
    if (CanManageMods(ov))
    {
        t.rows.push_back(MakeSubRow(
            ov, "Mods", ui::SubViewKind::Mods,
            [&ov]
            {
                return ov.localization.HasTranslations()
                           ? std::to_string(ov.cfg.mod_count())
                           : std::format("{} installed", ov.cfg.mod_count());
            },
            "Enable or disable installed mods."));
    }
}

void AddGameplayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    if (!vanilla)
    {
        AppendGameplayEnhancedRows(ov, st, t);
    }
    t.rows.push_back(ui::Header("More Options"));
    AppendSettingById(t.rows, st, "audio.pause_on_focus_loss", vanilla);
    AppendSettingById(t.rows, st, "gameplay.developer_mode", vanilla);
    t.rows.push_back(LocalizeAction(ov.localization, "action.reset_all",
                                    ui::Action(
                                        "Reset All Settings", [&ov] { ResetAllSettings(ov); }, {},
                                        "Reset every setting and binding to the defaults?",
                                        "Restore all port settings and bindings to defaults.")));
}

void AppendDisplayModes(SDL_DisplayID disp, std::vector<std::pair<unsigned, unsigned>>& dims)
{
    constexpr int kMinModeW = 320;
    constexpr int kMinModeH = 240;
    if (disp == 0U)
    {
        return;
    }
    int mode_count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(disp, &mode_count);
    if (modes == nullptr)
    {
        return;
    }
    for (int i = 0; i < mode_count; ++i)
    {
        if (modes[i] != nullptr && modes[i]->w >= kMinModeW && modes[i]->h >= kMinModeH)
        {
            dims.emplace_back(static_cast<unsigned>(modes[i]->w),
                              static_cast<unsigned>(modes[i]->h));
        }
    }
    SDL_free(static_cast<void*>(modes));
}

std::pair<unsigned, unsigned> DesktopBounds(SDL_DisplayID disp) noexcept
{
    const SDL_DisplayMode* mode = disp != 0U ? SDL_GetDesktopDisplayMode(disp) : nullptr;
    if (mode == nullptr || mode->w <= 0 || mode->h <= 0)
    {
        return {0U, 0U};
    }
    return {static_cast<unsigned>(mode->w), static_cast<unsigned>(mode->h)};
}

std::vector<std::pair<unsigned, unsigned>> CollectWindowResolutions(const OverlayState& ov,
                                                                    const Settings& st)
{
    static constexpr std::array<std::pair<unsigned, unsigned>, 13> kStandardRes = {{
        {640U, 480U},
        {960U, 720U},
        {1280U, 720U},
        {1280U, 800U},
        {1280U, 960U},
        {1440U, 1080U},
        {1600U, 900U},
        {1920U, 1080U},
        {1920U, 1200U},
        {2560U, 1080U},
        {2560U, 1440U},
        {3440U, 1440U},
        {3840U, 2160U},
    }};
    const SDL_DisplayID disp =
        ov.window != nullptr ? SDL_GetDisplayForWindow(ov.window) : SDL_GetPrimaryDisplay();
    const auto [max_w, max_h] = DesktopBounds(disp);

    std::vector<std::pair<unsigned, unsigned>> dims;
    AppendDisplayModes(disp, dims);
    for (const auto& [w, h] : kStandardRes)
    {
        if (max_w == 0U || (w <= max_w && h <= max_h))
        {
            dims.emplace_back(w, h);
        }
    }
    if (st.window_width > 0U && st.window_height > 0U)
    {
        dims.emplace_back(st.window_width, st.window_height);
    }
    std::ranges::sort(dims);
    dims.erase(std::ranges::unique(dims).begin(), dims.end());
    return dims;
}

int FindResolutionIndex(const std::vector<std::pair<unsigned, unsigned>>& available,
                        const Settings& st) noexcept
{
    for (std::size_t i = 0; i < available.size(); ++i)
    {
        if (available[i].first == st.window_width && available[i].second == st.window_height)
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

ui::Row WindowResolutionRow(OverlayState& ov, Settings& st)
{
    std::vector<std::pair<unsigned, unsigned>> available;
    std::vector<std::string> labels;
    const auto dims = CollectWindowResolutions(ov, st);
    available.reserve(dims.size() + 1U);
    labels.reserve(dims.size() + 1U);
    available.emplace_back(0U, 0U);
    labels.emplace_back("Auto (Monitor Native)");
    for (const auto& [w, h] : dims)
    {
        available.emplace_back(w, h);
        labels.push_back(std::format("{}x{}", w, h));
    }

    return ui::Choice(
        "Window Resolution", std::move(labels),
        [&st, available] { return FindResolutionIndex(available, st); },
        [&ov, &st, available](int idx)
        {
            if (idx < 0 || !std::cmp_less(idx, available.size()))
            {
                return;
            }
            const auto [w, h] = available[static_cast<std::size_t>(idx)];
            st.window_width = w;
            st.window_height = h;
            if (ov.window != nullptr && !st.fullscreen && w > 0U && h > 0U)
            {
                SDL_SetWindowSize(ov.window, static_cast<int>(w), static_cast<int>(h));
            }
        },
        "Output window size. Auto (Monitor Native) adapts to the active display.");
}

void AddDisplayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    t.rows.push_back(ui::Header("Screen"));
    AppendSettingById(t.rows, st, "video.look_preset", vanilla);
    AppendSettingById(t.rows, st, "video.fullscreen", vanilla);
    t.rows.push_back(WindowResolutionRow(ov, st));
    AppendSettingById(t.rows, st, "video.internal_res", vanilla);
    AppendSettingById(t.rows, st, "video.aspect", vanilla);
    AppendSettingById(t.rows, st, "video.widescreen", vanilla);
    t.rows.push_back(ui::Header("Fine-Tuning"));
    AddCategory(ov, st, t, ui::SubViewKind::TextureSettings, "Rendering & Textures",
                "Geometry precision, motion smoothing, anti-aliasing and texture scaling.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayFilters, "Screen Filters",
                "Output scaling filter, post anti-aliasing and display effects.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayExperimental, "Experimental",
                "Reactive lighting, sprite shadows, light shafts and atmosphere.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayColor, "Color & Sync",
                "VSync, dithering, color depth and FMV chroma smoothing.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayHud, "HUD & Accessibility",
                "Performance HUD, position, opacity, input display and flash reduction.");
    t.rows.push_back(LocalizeAction(
        ov.localization, "action.reset_display",
        ui::Action(
            "Reset Display Settings", [&ov]
            { ResetSettingsPage(ov, SettingPage::Display, "Display settings reset to defaults"); },
            {}, "Reset every Display setting to its default?")));
}

void AddSoundTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    t.rows.push_back(ui::Header("Volume"));
    AppendSettingById(t.rows, st, "audio.volume", vanilla);
    AppendSettingById(t.rows, st, "audio.muted", vanilla);
    AppendSettingById(t.rows, st, "audio.music_volume", vanilla);
    AppendSettingById(t.rows, st, "audio.sfx_volume", vanilla);
    const std::size_t out_hdr = t.rows.size();
    t.rows.push_back(ui::Header("Output"));
    const bool has_out = AppendSettingsById(
        t.rows, st, {"audio.device", "audio.latency", "audio.low_pass", "audio.character"},
        vanilla);
    if (!has_out)
    {
        t.rows.resize(out_hdr);
    }
    const std::size_t beh_hdr = t.rows.size();
    t.rows.push_back(ui::Header("Behavior"));
    const bool has_beh = AppendSettingsById(
        t.rows, st, {"qol.mute_fast_forward", "audio.mute_on_focus_loss"}, vanilla);
    if (!has_beh)
    {
        t.rows.resize(beh_hdr);
    }
    t.rows.push_back(LocalizeAction(
        ov.localization, "action.reset_sound",
        ui::Action(
            "Reset Sound Settings", [&ov]
            { ResetSettingsPage(ov, SettingPage::Sound, "Sound settings reset to defaults"); }, {},
            "Reset every Sound setting to its default?")));
}

void AddStickSliders(OverlayState& ov, std::vector<ui::Row>& rows)
{
    struct StickSliderSpec
    {
        const char* label;
        float StickConfig::* field;
        int lo;
        const char* help;
    };

    static constexpr std::array<StickSliderSpec, 4> kStickSliders = {{
        {"Left Stick Dead Zone", &StickConfig::left_deadzone, 0,
         "Inner dead zone for movement stick input."},
        {"Diagonal Threshold", &StickConfig::left_diagonal, 0,
         "Off-axis threshold for 8-way diagonal detection."},
        {"Camera Stick Dead Zone", &StickConfig::right_deadzone, 0,
         "Inner dead zone for right-stick L1/R1 camera turn."},
        {"Trigger Threshold", &StickConfig::trigger_threshold, kTriggerMinPercent,
         "Press depth required to trigger L2/R2."},
    }};
    for (const StickSliderSpec& s : kStickSliders)
    {
        float& val = ov.bindings.sticks.*(s.field);
        rows.push_back(ui::Slider(
            s.label, s.lo, kStickMaxPercent, kPercentStep, "%",
            [&val] { return static_cast<int>(std::lround(val * kPercentF)); },
            [&val, &ov](int p)
            {
                val = static_cast<float>(p) / kPercentF;
                ov.bindings_dirty = true;
            },
            s.help));
    }
}

void AddControlsTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.rows.push_back(ui::Header("Remap"));
    t.rows.push_back(MakeSubRow(ov, "Controller", ui::SubViewKind::GamepadBindings, {},
                                "Remap controller buttons and chords."));
    t.rows.push_back(MakeSubRow(ov, "Keyboard", ui::SubViewKind::KeyboardBindings, {},
                                "Remap keyboard keys and shortcuts."));
    if (!ov.cfg.vanilla)
    {
        t.rows.push_back(MakeSubRow(ov, "Quick Wheel", ui::SubViewKind::RadialSlots, {},
                                    "Assign quick commands and cheats to the 6 wheel slots."));
    }
    t.rows.push_back(ui::Header("Options"));
    AppendSettingRows(t.rows, st, SettingPage::Controls, SettingTier::Basic, ov.cfg.vanilla);
    t.rows.push_back(MakeSubRow(ov, "Sticks & Triggers", ui::SubViewKind::StickSettings, {},
                                "Tune dead zones, diagonals and trigger thresholds."));
    t.rows.push_back(LocalizeAction(ov.localization, "action.reset_controls",
                                    ui::Action(
                                        "Reset Controls", [&ov] { ResetBindings(ov); }, {},
                                        "Reset all key and button bindings to their defaults?",
                                        "Restore default gamepad and keyboard bindings.")));
}

void AddDeveloperTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    static constexpr std::array<const char*, 4> kLogNames = {"error", "warn", "info", "debug"};
    static constexpr CmdRowSpec kConsole{"Open Console (~)", OverlayCommand::OpenConsole, "",
                                         "Open the live log and command console."};
    t.rows.push_back(MakeCommandRow(ov, kConsole));
    t.rows.push_back(ui::Choice(
        "Log Level", {"Error", "Warn", "Info", "Debug"},
        [] { return static_cast<int>(core::Log::GetLevel()); },
        [&st](int idx)
        {
            const auto lvl = static_cast<core::LogLevel>(core::Clamp(idx, 0, 3));
            core::Log::SetLevel(lvl);
            st.log_level = kLogNames[static_cast<std::size_t>(lvl)];
        },
        "Set runtime log verbosity immediately."));
    AppendSettingRows(t.rows, st, SettingPage::Developer, SettingTier::Basic, false);
    t.rows.push_back(ui::Action(
        "Open Config Folder",
        [&ov]
        {
            const std::filesystem::path dir = !ov.cfg.settings_file.empty()
                                                  ? ov.cfg.settings_file.parent_path()
                                                  : ov.cfg.save_dir;
            if (!dir.empty() && !SDL_OpenURL(("file://" + dir.string()).c_str()))
            {
                PushToast(ov, "Could not open config folder", theme::kDanger);
            }
        },
        {}, {}, "Open the folder containing bof3.toml and saves."));
    t.rows.push_back(ui::Action(
        "Run Diagnostics",
        [&ov]
        {
            OpenConsole(ov);
            ui::ExecuteConsoleCommand(ov.console, "status", ov);
        },
        {}, {}, "Open console and print current runtime diagnostic status."));
}

struct MemCardEntry
{
    std::string name;
    int used_blocks = 0;
    bool exists = false;
};

int CountUsedCardBlocks(const std::filesystem::path& path)
{
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes || !psx::IsMemCardImage(*bytes))
    {
        return 0;
    }
    int used = 0;
    for (int slot = 1; std::cmp_less_equal(slot, psx::kMemCardSlotCount); ++slot)
    {
        used += psx::IsMemCardSlotOccupied(*bytes, slot) ? 1 : 0;
    }
    return used;
}

void AddUniqueName(std::vector<std::string>& names, std::string n)
{
    if (!n.empty() && std::ranges::find(names, n) == names.end())
    {
        names.push_back(std::move(n));
    }
}

std::vector<std::string> CollectCardNames(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names;
    AddUniqueName(names, st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1);
    AddUniqueName(names, st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2);
    std::error_code ec;
    if (!dir.empty() && std::filesystem::is_directory(dir, ec))
    {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
        {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".mcr")
            {
                AddUniqueName(names, entry.path().filename().generic_string());
            }
        }
    }
    std::ranges::sort(names);
    return names;
}

std::vector<MemCardEntry> ListMemoryCardImages(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names = CollectCardNames(dir, st);
    std::vector<MemCardEntry> out;
    out.reserve(names.size());
    std::error_code ec;
    for (std::string& name : names)
    {
        const std::filesystem::path full = dir.empty() ? std::filesystem::path{} : (dir / name);
        const bool exists = !full.empty() && std::filesystem::exists(full, ec);
        out.push_back({std::move(name), exists ? CountUsedCardBlocks(full) : 0, exists});
    }
    return out;
}

std::string NextFreeCardName(const std::filesystem::path& dir, std::string_view stem,
                             std::string_view slot1 = {}, std::string_view slot2 = {})
{
    std::error_code ec;
    constexpr int kMaxCards = 99;
    for (int i = 1; i <= kMaxCards; ++i)
    {
        const std::string cand = std::format("{}{}.mcr", stem, i);
        if (cand != slot1 && cand != slot2 &&
            (dir.empty() || !std::filesystem::exists(dir / cand, ec)))
        {
            return cand;
        }
    }
    return std::format("{}_new.mcr", stem);
}

void WriteCardImage(OverlayState& ov, const std::filesystem::path& dir, const std::string& name,
                    std::span<const std::uint8_t> data, const std::string& ok_msg,
                    const std::string& fail_msg)
{
    const bool ok = core::WriteFileAtomic(dir / name, data);
    PushToast(ov, ok ? ok_msg : fail_msg, ok ? ActiveTheme(ov).accent : theme::kDanger);
}

void CreateOrCopyCard(OverlayState& ov, const std::filesystem::path& dir, const Settings& st,
                      const std::string& src_name)
{
    if (dir.empty())
    {
        PushToast(ov, "Memory card directory unavailable", theme::kDanger);
        return;
    }
    SharedDiskWorker().Flush();
    std::vector<std::uint8_t> data;
    std::string dst_name;
    if (src_name.empty())
    {
        dst_name = NextFreeCardName(dir, "card", st.memcard_slot1, st.memcard_slot2);
        psx::FormatBlankMemCard(data);
        WriteCardImage(ov, dir, dst_name, data, std::format("Created {}", dst_name),
                       std::format("Failed to create {}", dst_name));
        return;
    }
    dst_name =
        NextFreeCardName(dir, std::filesystem::path(src_name).stem().generic_string() + "_copy");
    if (const auto bytes = core::ReadFileBytes(dir / src_name))
    {
        if (!psx::IsMemCardImage(*bytes))
        {
            PushToast(ov, std::format("Invalid memory card image {}", src_name), theme::kDanger);
            return;
        }
        data = *bytes;
    }
    else
    {
        psx::FormatBlankMemCard(data);
    }
    WriteCardImage(ov, dir, dst_name, data, std::format("Copied {} -> {}", src_name, dst_name),
                   std::format("Failed to copy {}", src_name));
}

void DeleteCardImage(OverlayState& ov, const std::filesystem::path& dir, Settings& st,
                     const std::string& name)
{
    SharedDiskWorker().Flush();
    std::error_code ec;
    if (dir.empty() || !std::filesystem::remove(dir / name, ec))
    {
        if (!dir.empty())
        {
            PushToast(ov, std::format("Could not delete {}", name), theme::kDanger);
        }
        return;
    }
    st.memcard_slot1 = st.memcard_slot1 == name ? "card1.mcr" : st.memcard_slot1;
    st.memcard_slot2 = st.memcard_slot2 == name ? "card2.mcr" : st.memcard_slot2;
    SaveCurrentSettings(ov);
    PushToast(ov, std::format("Deleted {}", name), ActiveTheme(ov).accent);
}

ui::Row CardSlotPickerRow(std::string label, std::string& slot_field,
                          const std::vector<MemCardEntry>& cards, std::string help)
{
    std::vector<std::string> labels;
    std::vector<std::string> names;
    labels.reserve(cards.size());
    names.reserve(cards.size());
    for (const MemCardEntry& card : cards)
    {
        labels.push_back(std::format("{} ({}/15)", card.name, card.used_blocks));
        names.push_back(card.name);
    }
    return ui::Choice(
        std::move(label), std::move(labels),
        [&slot_field, names]()
        {
            const auto it = std::ranges::find(names, slot_field);
            return it == names.end() ? 0 : static_cast<int>(it - names.begin());
        },
        [&slot_field, names](int idx)
        {
            if (idx >= 0 && std::cmp_less(idx, names.size()))
            {
                slot_field = names[static_cast<std::size_t>(idx)];
            }
        },
        std::move(help));
}

void BuildMemoryCardsSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = "Memory Cards";
    if (!ov.cfg.vanilla && ov.cfg.open_card_save)
    {
        m.sub_rows.push_back(MakeCommandRow(ov, kCardSave));
    }
    const std::filesystem::path dir =
        !ov.cfg.save_dir.empty() ? ov.cfg.save_dir : OverlayDataDir(ov);
    const std::vector<MemCardEntry> cards = ListMemoryCardImages(dir, st);
    m.sub_rows.push_back(CardSlotPickerRow("Slot 1 Card", st.memcard_slot1, cards,
                                           "Active PS1 memory card image in Slot 1."));
    m.sub_rows.push_back(CardSlotPickerRow("Slot 2 Card", st.memcard_slot2, cards,
                                           "Active PS1 memory card image in Slot 2."));
    m.sub_rows.push_back(ui::Action(
        "Create New Card", [&ov, dir, &st] { CreateOrCopyCard(ov, dir, st, {}); }, {}, {},
        "Create a new formatted 128 KB PS1 memory card image."));
    const std::array<std::pair<const char*, std::string>, 2> copy_slots = {{
        {"Copy Slot 1 Card", st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1},
        {"Copy Slot 2 Card", st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2},
    }};
    for (const auto& [label, slot] : copy_slots)
    {
        m.sub_rows.push_back(ui::Action(
            label, [&ov, dir, &st, slot] { CreateOrCopyCard(ov, dir, st, slot); },
            [slot] { return slot; }, std::format("Create a backup copy of {}?", slot),
            "Duplicate this memory card image."));
    }
    m.sub_rows.push_back(ui::Header("Card Images"));
    for (const MemCardEntry& card : cards)
    {
        if (!card.exists)
        {
            continue;
        }
        m.sub_rows.push_back(ui::Action(
            std::format("Delete {}", card.name),
            [&ov, dir, &st, name = card.name] { DeleteCardImage(ov, dir, st, name); },
            [blocks = card.used_blocks] { return std::format("{}/15 blocks", blocks); },
            std::format("Delete memory card '{}'? All saves on it will be lost.", card.name),
            "Remove this memory card file from disk."));
    }
}

void BuildSaveStatesSubView(OverlayState& ov, ui::Model& m)
{
    m.sub_title = "Save States";
    for (std::size_t i = 0U; i < ui::kSaveGridSlots; ++i)
    {
        const SaveSlotCard& card = ov.slots[i];
        const int slot = static_cast<int>(i) + 1;
        m.save_grid[i] = {slot,
                          card.summary.occupied,
                          card.summary.corrupted,
                          slot == ov.active_slot,
                          SlotDetail(ov, slot),
                          card.texture};
    }
    m.save_grid_run = [&ov](int slot, int action)
    {
        static constexpr std::array<void (*)(OverlayState&, int), 3> kOps = {DoLoadSlot, DoSaveSlot,
                                                                             DoDeleteSlot};
        ov.active_slot = slot;
        kOps[static_cast<std::size_t>(core::Clamp(action, 0, 2))](ov, slot);
    };
}

constexpr auto kBindingLabels = std::to_array<std::pair<InputAction, std::string_view>>({
    {InputAction::Up, "D-Pad Up"},
    {InputAction::Down, "D-Pad Down"},
    {InputAction::Left, "D-Pad Left"},
    {InputAction::Right, "D-Pad Right"},
    {InputAction::Cross, "Cross (Confirm)"},
    {InputAction::Circle, "Circle (Cancel)"},
    {InputAction::Square, "Square"},
    {InputAction::Triangle, "Triangle (Menu)"},
    {InputAction::L1, "L1 (Camera Left)"},
    {InputAction::R1, "R1 (Camera Right)"},
    {InputAction::L2, "L2"},
    {InputAction::R2, "R2"},
    {InputAction::L3, "L3"},
    {InputAction::R3, "R3"},
    {InputAction::Start, "Start"},
    {InputAction::Select, "Select"},
    {InputAction::Menu, "Pause Menu"},
    {InputAction::Help, "Controls Shortcut"},
    {InputAction::Radial, "Radial Quick Menu"},
    {InputAction::FastForward, "Fast-Forward"},
    {InputAction::FastForwardHold, "Fast-Forward (Hold)"},
    {InputAction::FastForwardCycle, "Cycle Fast-Forward Speed"},
    {InputAction::QuickSave, "Quick Save"},
    {InputAction::QuickLoad, "Quick Load"},
    {InputAction::PrevSlot, "Previous Save Slot"},
    {InputAction::NextSlot, "Next Save Slot"},
    {InputAction::Rewind, "Rewind Timeline"},
    {InputAction::Fullscreen, "Toggle Fullscreen"},
    {InputAction::Screenshot, "Screenshot"},
    {InputAction::Pause, "Quick Pause"},
    {InputAction::SoftReset, "Soft Reset"},
    {InputAction::MetricsHud, "Cycle Performance HUD"},
});

std::string BindingDisplayName(const ActionSpec& spec)
{
    const std::span labels(kBindingLabels);
    const auto it =
        std::ranges::find(labels, spec.action, &std::pair<InputAction, std::string_view>::first);
    if (it != labels.end())
    {
        return std::string(it->second);
    }
    std::string label(spec.name);
    std::ranges::replace(label, '_', ' ');
    if (!label.empty())
    {
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    }
    return label;
}

std::string FormatBindings(const OverlayState& ov, InputAction action, bool pad)
{
    if (ov.rebind.active && ov.rebind.action == action)
    {
        return "Press a button...";
    }
    const auto i = static_cast<std::size_t>(action);
    const std::vector<std::string>& list = pad ? ov.bindings.pad[i] : ov.bindings.keys[i];
    std::string out;
    for (const std::string& s : list)
    {
        if (!out.empty())
        {
            out += ", ";
        }
        out += s;
    }
    return out.empty() ? std::string("Unbound") : out;
}

void AppendBindingGroup(OverlayState& ov, bool pad, bool ps1_buttons, ui::Model& m)
{
    for (const ActionSpec& spec : ActionRegistry())
    {
        if (spec.is_pad_button != ps1_buttons)
        {
            continue;
        }
        std::string label = BindingDisplayName(spec);
        std::string help = ps1_buttons || spec.source.empty()
                               ? std::string("Confirm to bind, or use Unbind to clear.")
                               : std::format("{} · Confirm to bind, Unbind to clear.", spec.source);

        ui::Row row = ui::Action(
            label, [&ov, spec, pad] { ov.rebind.Begin(spec.action, pad); },
            [&ov, action = spec.action, pad] { return FormatBindings(ov, action, pad); }, {},
            std::move(help));
        row.secondary_label = "Unbind";
        row.secondary_run = [&ov, action = spec.action, pad, label]
        {
            const auto idx = static_cast<std::size_t>(action);
            auto& list = pad ? ov.bindings.pad[idx] : ov.bindings.keys[idx];
            if (!list.empty())
            {
                list.clear();
                SaveCurrentKeybindings(ov);
                PushToast(ov, std::format("Unbound {}", label), ActiveTheme(ov).accent);
            }
        };
        m.sub_rows.push_back(std::move(row));
    }
}

void BuildBindingsSubView(OverlayState& ov, bool pad, ui::Model& m)
{
    m.sub_title = pad ? "Controller" : "Keyboard";
    m.sub_rows.push_back(ui::Header("PS1 Controller"));
    AppendBindingGroup(ov, pad, true, m);
    m.sub_rows.push_back(ui::Header("Overlay & Shortcuts"));
    AppendBindingGroup(ov, pad, false, m);
}

void BuildSearchControls(OverlayState& ov, ui::Model& m)
{
    const auto& text = ov.localization;
    m.sub_title = text.Text("search.title", "Search Settings");
    if (ov.menu.search_typing)
    {
        m.sub_title = ov.last_input_gamepad
                          ? text.Text("search.browse_gamepad", "Confirm to browse results")
                          : text.Text("search.browse_keyboard", "Enter to browse results");
    }
    m.sub_rows.push_back(ui::Action(
        std::string(text.Text("search.edit", "Edit Search")),
        [&ov] { ov.menu.search_typing = true; },
        [&ov]
        {
            return ov.menu.search_query.empty()
                       ? std::string(ov.localization.Text("search.all", "All"))
                       : ov.menu.search_query;
        },
        {},
        std::string(text.Text("search.edit_help",
                              "Find settings by name, description or configuration key."))));
    m.sub_rows.push_back(ui::Action(std::string(text.Text("search.clear", "Clear Search")),
                                    [&ov]
                                    {
                                        ov.menu.search_query.clear();
                                        ov.menu.ShowSubView(ui::SubViewKind::SearchSettings);
                                    }));
}

void BuildSearchSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    BuildSearchControls(ov, m);
    const auto words = core::SplitTrimmed(ov.menu.search_query, ' ');
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == SettingPage::None ||
            (spec.menu_page == SettingPage::Developer && !st.developer_mode) ||
            (ov.cfg.vanilla && spec.vanilla_off) || !HasRealChoice(spec, st))
        {
            continue;
        }
        auto text =
            std::string(spec.label) + " " + std::string(spec.help) + " " + std::string(spec.id);
        if (ov.localization.HasTranslations())
        {
            const auto key = SettingTextId(spec.id);
            text.append(" ").append(ov.localization.Text(key + ".label", {}));
            text.append(" ").append(ov.localization.Text(key + ".help", {}));
        }
        if (std::ranges::all_of(
                words, [&text](std::string_view word)
                { return SDL_strcasestr(text.c_str(), std::string(word).c_str()) != nullptr; }))
        {
            m.sub_rows.push_back(RowForSetting(spec, st));
        }
    }
    if (m.sub_rows.size() == 2U)
    {
        m.sub_rows.push_back(
            ui::Header(std::string(ov.localization.Text("search.empty", "No matching settings"))));
    }
}

bool EditingSearch(const OverlayState& ov) noexcept
{
    return ov.menu.sub_view == ui::SubViewKind::SearchSettings && ov.menu.search_typing;
}

bool UpdateSearchText(OverlayState& ov, bool clicked_cancel)
{
    const ui::TextInputEvent input = ov.active_backend->ConsumeTextInput();
    constexpr std::size_t kMaxSearchBytes = 80U;
    std::size_t pos = 0U;
    while (pos < input.text.size())
    {
        const auto start = pos;
        const auto cp = ui::NextUtf8Codepoint(input.text, pos);
        if (cp >= U' ' && cp != ui::kReplacementCodepoint &&
            ov.menu.search_query.size() + pos - start <= kMaxSearchBytes)
        {
            ov.menu.search_query.append(input.text, start, pos - start);
        }
    }
    if (input.backspace && !ov.menu.search_query.empty())
    {
        std::string_view text = ov.menu.search_query;
        ui::RemoveLastUtf8Codepoint(text);
        ov.menu.search_query.resize(text.size());
    }
    const auto pad = ov.last_input_gamepad ? ov.nav_fired : 0U;
    const bool cancel = input.escape || clicked_cancel ||
                        ov.active_backend->Input().mouse_right_clicked ||
                        (pad & ui::Bit(ui::NavKey::Back)) != 0U;
    const bool submit = input.enter || (pad & ui::Bit(ui::NavKey::Confirm)) != 0U;
    ov.menu.search_typing = !submit && !cancel;
    return submit && !cancel;
}

#if BOF3_FEATURE_CHEATS
[[nodiscard]] bool HasPartyEditor(const OverlayState& ov) noexcept
{
    return !ov.cfg.vanilla && ov.cfg.game != nullptr &&
           ov.cfg.game->gameplay.party_editor.character_count != nullptr &&
           ov.cfg.game->gameplay.party_editor.read_character != nullptr;
}

[[nodiscard]] machine::CharacterEdit EditFromSnapshot(const machine::CharacterSnapshot& s) noexcept
{
    return {
        .base_hp = s.base_hp,
        .base_ap = s.base_ap,
        .base_power = s.base_power,
        .base_defense = s.base_defense,
        .base_agility = s.base_agility,
        .base_intelligence = s.base_intelligence,
        .mentor_id = s.mentor_id,
        .mentor_level = s.mentor_level,
    };
}

void ToastParty(OverlayState& ov, std::string message)
{
    PushToast(ov, std::move(message), ActiveTheme(ov).accent);
}

[[nodiscard]] ui::Row PartyLevelRow(OverlayState& ov, const machine::PartyEditor& pe, int char_idx)
{
    constexpr int kMinLevel = 1;
    constexpr int kMaxLevel = 99;
    return ui::Slider(
        "Level (Recalc Stats & Spells)", kMinLevel, kMaxLevel, 1, "",
        [pe, char_idx]
        {
            machine::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) ? s.level : kMinLevel;
        },
        [&ov, pe, char_idx](int target_lvl)
        {
            machine::CharacterSnapshot s{};
            if (pe.set_character_level(char_idx, target_lvl) && pe.read_character(char_idx, s))
            {
                ToastParty(ov, std::format("{} set to Lv.{}", s.name, s.level));
            }
        },
        "Raising adds level-up growth to the current stats; lowering rebuilds them from Lv.1 "
        "and removes natural abilities above the new level while keeping master and enemy skills.");
}

[[nodiscard]] ui::Row PartyResetDefaultsRow(OverlayState& ov, const machine::PartyEditor& pe,
                                            int char_idx, const std::string& char_name)
{
    return ui::Action(
        "Reset to Defaults",
        [&ov, pe, char_idx, char_name]
        {
            const int rc = pe.reset_character_to_defaults(char_idx);
            if (rc < 0)
            {
                PushToast(
                    ov,
                    std::format("Skill Notes is full — make room before resetting {}", char_name),
                    ActiveTheme(ov).danger);
            }
            else if (rc > 0)
            {
                ToastParty(ov, std::format("Reset {} to starting defaults", char_name));
            }
        },
        {},
        std::format("Reset {} to starting defaults? Non-natural skills will move to Skill Notes, "
                    "equipped items will return to the bag, and level, stats, and master will "
                    "reset.",
                    char_name),
        "Stash non-natural skills in Skill Notes, return equipped items to the bag, and restore "
        "this character's starting level, stats, and master.");
}

[[nodiscard]] ui::Row PartyStashRow(OverlayState& ov, const machine::PartyEditor& pe, int char_idx,
                                    const std::string& char_name)
{
    return ui::Action(
        "Move Skills to Skill Note",
        [&ov, pe, char_idx, char_name]
        {
            const int moved = pe.stash_character_skills(char_idx);
            ToastParty(ov, moved > 0
                               ? std::format("Moved {} {} skill(s) to Skill Note", moved, char_name)
                               : std::format("No stashable skills on {}", char_name));
        },
        [pe, char_idx]
        {
            machine::CharacterSnapshot s{};
            const int n = pe.read_character(char_idx, s) ? s.skill_count : 0;
            return n > 0 ? std::format("{} equipped", n) : std::string("None");
        },
        {}, "Move equipped learned/master skills off this character into the Skill Note.");
}

[[nodiscard]] ui::Row PartyLevelLockRow(OverlayState& ov, int char_idx)
{
    const int bit = 1 << char_idx;
    return ui::Choice(
        "Lock Level (0 EXP)", {"Off", "On"},
        [&ov, bit]
        {
            return ov.cfg.settings != nullptr && (ov.cfg.settings->cheats.level_lock & bit) != 0
                       ? 1
                       : 0;
        },
        [&ov, bit](int locked)
        {
            if (ov.cfg.settings == nullptr)
            {
                return;
            }
            if (locked != 0)
            {
                ov.cfg.settings->cheats.level_lock |= bit;
            }
            else
            {
                ov.cfg.settings->cheats.level_lock &= ~bit;
            }
        },
        "Freeze EXP gains for this character from battles and Bench EXP.");
}

void AppendPartyEditorLevelRows(OverlayState& ov, const machine::PartyEditor& pe, int char_idx,
                                const std::string& char_name, std::vector<ui::Row>& rows)
{
    rows.push_back(ui::Header("Level & Growth"));
    if (pe.set_character_level != nullptr)
    {
        rows.push_back(PartyLevelRow(ov, pe, char_idx));
    }
    constexpr int kMaxLevelLockChars = 8;
    if (ov.cfg.settings != nullptr && char_idx >= 0 && char_idx < kMaxLevelLockChars)
    {
        rows.push_back(PartyLevelLockRow(ov, char_idx));
    }
    if (pe.reset_character_to_defaults != nullptr)
    {
        rows.push_back(PartyResetDefaultsRow(ov, pe, char_idx, char_name));
    }
    if (pe.stash_character_skills != nullptr)
    {
        rows.push_back(PartyStashRow(ov, pe, char_idx, char_name));
    }
}

[[nodiscard]] ui::Row PartyMasterRow(OverlayState& ov, const machine::PartyEditor& pe, int char_idx)
{
    std::vector<std::string> labels{"None"};
    for (int i = 0; i < pe.mentor_count(); ++i)
    {
        labels.emplace_back(pe.mentor_name(i));
    }
    return ui::Choice(
        "Current Master", std::move(labels),
        [pe, char_idx]
        {
            machine::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) && s.mentor_id >= 0 ? s.mentor_id + 1 : 0;
        },
        [&ov, pe, char_idx](int choice)
        {
            machine::CharacterSnapshot s{};
            if (!pe.read_character(char_idx, s))
            {
                return;
            }
            machine::CharacterEdit edit = EditFromSnapshot(s);
            edit.mentor_id = choice - 1;
            if (pe.write_character(char_idx, edit))
            {
                const std::string_view label =
                    choice > 0 ? pe.mentor_name(choice - 1) : std::string_view("None");
                ToastParty(ov, std::format("{} master: {}", s.name, label));
            }
        },
        "Assign or clear this character's Master and apply its level-up growth modifiers.");
}

[[nodiscard]] ui::Row PartyMasterSinceRow(const machine::PartyEditor& pe, int char_idx, int level)
{
    return ui::Slider(
        "Master Since Level", 1, std::max(1, level), 1, "",
        [pe, char_idx]
        {
            machine::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) ? std::max(1, s.mentor_level) : 1;
        },
        [pe, char_idx](int mlvl)
        {
            machine::CharacterSnapshot s{};
            if (!pe.read_character(char_idx, s) || s.mentor_id < 0)
            {
                return;
            }
            machine::CharacterEdit edit = EditFromSnapshot(s);
            edit.mentor_level = mlvl;
            pe.write_character(char_idx, edit);
        },
        "Level when apprenticeship started. Recomputing stats applies Master modifiers for "
        "every level-up from this level onward.");
}

[[nodiscard]] ui::Row PartyRecomputeRow(OverlayState& ov, const machine::PartyEditor& pe,
                                        int char_idx, int level)
{
    return ui::Action(
        "Recompute Stats for Current Level",
        [&ov, pe, char_idx]
        {
            machine::CharacterSnapshot s{};
            if (pe.read_character(char_idx, s) && pe.set_character_level(char_idx, s.level))
            {
                ToastParty(ov, std::format("Recomputed {} stats for Lv.{}", s.name, s.level));
            }
        },
        [level] { return std::format("Lv.{}", level); }, {},
        "Rebuild base and live stats from Lv.1 to current level, applying natural growth and "
        "active Master modifiers from Master Since Level onward.");
}

void AppendPartyEditorMasterRows(OverlayState& ov, const machine::PartyEditor& pe, int char_idx,
                                 const machine::CharacterSnapshot& cur, std::vector<ui::Row>& rows)
{
    if (pe.write_character == nullptr || pe.mentor_count == nullptr || pe.mentor_name == nullptr)
    {
        return;
    }
    rows.push_back(ui::Header("Master"));
    rows.push_back(PartyMasterRow(ov, pe, char_idx));
    if (cur.mentor_id >= 0)
    {
        rows.push_back(PartyMasterSinceRow(pe, char_idx, cur.level));
    }
    if (pe.set_character_level != nullptr)
    {
        rows.push_back(PartyRecomputeRow(ov, pe, char_idx, cur.level));
    }
}

void AppendPartyEditorStatRows(const machine::PartyEditor& pe, int char_idx,
                               const machine::CharacterSnapshot& cur, std::vector<ui::Row>& rows)
{
    if (pe.write_character == nullptr)
    {
        return;
    }
    constexpr int kStatMax = 999;
    const std::string live_help = std::format(
        "Live with equipment: HP {} | AP {} | PWR {} | DEF {} | AGL {} | INT {}", cur.max_hp,
        cur.max_ap, cur.live_power, cur.live_defense, cur.live_agility, cur.live_intelligence);
    rows.push_back(ui::Header("Base Stats"));

    auto add_stat_slider = [&](const char* label, int min_v, int machine::CharacterSnapshot::* r,
                               int machine::CharacterEdit::* w)
    {
        rows.push_back(ui::Slider(
            label, min_v, kStatMax, 1, "",
            [pe, char_idx, r, min_v]
            {
                machine::CharacterSnapshot s{};
                return pe.read_character(char_idx, s) ? s.*r : min_v;
            },
            [pe, char_idx, w](int val)
            {
                machine::CharacterSnapshot s{};
                if (!pe.read_character(char_idx, s))
                {
                    return;
                }
                machine::CharacterEdit edit = EditFromSnapshot(s);
                edit.*w = val;
                pe.write_character(char_idx, edit);
            },
            live_help));
    };

    add_stat_slider("Base Max HP", 1, &machine::CharacterSnapshot::base_hp,
                    &machine::CharacterEdit::base_hp);
    add_stat_slider("Base Max AP", 0, &machine::CharacterSnapshot::base_ap,
                    &machine::CharacterEdit::base_ap);
    add_stat_slider("Base Power", 1, &machine::CharacterSnapshot::base_power,
                    &machine::CharacterEdit::base_power);
    add_stat_slider("Base Defense", 1, &machine::CharacterSnapshot::base_defense,
                    &machine::CharacterEdit::base_defense);
    add_stat_slider("Base Agility", 1, &machine::CharacterSnapshot::base_agility,
                    &machine::CharacterEdit::base_agility);
    add_stat_slider("Base Intelligence", 1, &machine::CharacterSnapshot::base_intelligence,
                    &machine::CharacterEdit::base_intelligence);
}

[[nodiscard]] ui::Row PartyResetAllDefaultsRow(OverlayState& ov, const machine::PartyEditor& pe)
{
    return ui::Action(
        "Reset All Characters to Defaults",
        [&ov, pe]
        {
            const int rc = pe.reset_all_to_defaults();
            if (rc < 0)
            {
                PushToast(ov, "Skill Notes is full — make room before resetting party",
                          ActiveTheme(ov).danger);
            }
            else
            {
                PushToast(ov,
                          rc > 0 ? std::format("Reset {} character(s) to starting defaults", rc)
                                 : std::string("No active characters to reset"),
                          ActiveTheme(ov).accent);
            }
        },
        {},
        "Reset all playable characters to starting defaults? Non-natural skills will move to "
        "Skill Notes, equipped items will return to the bag, and levels, stats, and masters will "
        "reset.",
        "Stash all non-natural skills in Skill Notes, return equipped items to the bag, and "
        "restore every character's starting level, stats, and master.");
}

void AppendPartyEditorPartyRows(OverlayState& ov, const machine::PartyEditor& pe,
                                std::vector<ui::Row>& rows)
{
    rows.push_back(ui::Header("Party"));
    if (pe.reset_all_to_defaults != nullptr)
    {
        rows.push_back(PartyResetAllDefaultsRow(ov, pe));
    }
    if (ov.cfg.open_card_save)
    {
        rows.push_back(
            LocalizeAction(ov.localization, "action.card_save", MakeCommandRow(ov, kCardSave)));
    }
    static constexpr CmdRowSpec kRestoreParty{
        "Restore Party HP / AP", OverlayCommand::RestoreParty, "",
        "Refill active party members' HP and AP immediately."};
    rows.push_back(MakeCommandRow(ov, kRestoreParty));
    if (pe.read_currency != nullptr && pe.write_currency != nullptr)
    {
        constexpr int kMaxCurrency = 9999999;
        constexpr int kCurrencyStep = 10000;
        rows.push_back(ui::Slider(
            "Currency", 0, kMaxCurrency, kCurrencyStep, "",
            [pe] { return static_cast<int>(pe.read_currency()); },
            [pe](int val) { pe.write_currency(static_cast<std::uint32_t>(std::max(0, val))); },
            "Adjust party funds immediately."));
    }
}

struct PartyRoster
{
    std::vector<int> indices;
    std::vector<std::string> labels;
};

[[nodiscard]] PartyRoster ReadPartyRoster(const machine::PartyEditor& pe)
{
    PartyRoster roster;
    for (int i = 0; i < pe.character_count(); ++i)
    {
        machine::CharacterSnapshot snap{};
        if (pe.read_character(i, snap) && snap.valid)
        {
            const std::string_view name =
                snap.name[0] != '\0' ? std::string_view(snap.name) : std::string_view("Character");
            roster.indices.push_back(i);
            roster.labels.push_back(std::format("{} (Lv.{})", name, snap.level));
        }
    }
    return roster;
}

void AppendPartyEditorCharacterRows(OverlayState& ov, const machine::PartyEditor& pe,
                                    PartyRoster roster, std::vector<ui::Row>& rows)
{
    const auto found = std::ranges::find(roster.indices, ov.party_editor_char);
    const int pos =
        found == roster.indices.end() ? 0 : static_cast<int>(found - roster.indices.begin());
    const int char_idx = roster.indices[static_cast<std::size_t>(pos)];
    ov.party_editor_char = char_idx;

    machine::CharacterSnapshot cur{};
    pe.read_character(char_idx, cur);
    const std::string name = cur.name[0] != '\0' ? std::string(cur.name) : "Character";
    rows.push_back(ui::Choice(
        "Character", std::move(roster.labels), [pos] { return pos; },
        [&ov, indices = std::move(roster.indices)](int next)
        {
            if (next >= 0 && std::cmp_less(next, indices.size()))
            {
                ov.party_editor_char = indices[static_cast<std::size_t>(next)];
            }
        },
        std::format("Selected: {} | EXP {} | HP {}/{} | AP {}/{}", name, cur.exp, cur.hp,
                    cur.max_hp, cur.ap, cur.max_ap)));

    AppendPartyEditorLevelRows(ov, pe, char_idx, name, rows);
    AppendPartyEditorMasterRows(ov, pe, char_idx, cur, rows);
    AppendPartyEditorStatRows(pe, char_idx, cur, rows);
    AppendPartyEditorPartyRows(ov, pe, rows);
}

void BuildPartyEditorSubView(OverlayState& ov, ui::Model& m)
{
    m.sub_title = "Party Editor";
    if (!HasPartyEditor(ov))
    {
        ui::Row unavailable = ui::Header("Party editor unavailable");
        unavailable.help = "Party editing is disabled in this mode.";
        m.sub_rows.push_back(std::move(unavailable));
        return;
    }
    const machine::PartyEditor& pe = ov.cfg.game->gameplay.party_editor;
    PartyRoster roster = ReadPartyRoster(pe);
    if (roster.indices.empty())
    {
        ui::Row empty = ui::Header("Load or start a game first");
        empty.help = "Party member stats become editable once a game is active.";
        m.sub_rows.push_back(std::move(empty));
        return;
    }
    AppendPartyEditorCharacterRows(ov, pe, std::move(roster), m.sub_rows);
}

void AppendRowGroup(std::vector<ui::Row>& rows, std::string_view header,
                    std::vector<ui::Row>& group)
{
    if (group.empty())
    {
        return;
    }
    rows.push_back(ui::Header(std::string(header)));
    for (ui::Row& row : group)
    {
        rows.push_back(std::move(row));
    }
}

[[nodiscard]] ui::Row LevelLockAllRow(Settings& st)
{
    constexpr int kAllLevelLockMask = 0xFF;
    return ui::Choice(
        "Level Lock (All)", {"Off", "On"},
        [&st] { return (st.cheats.level_lock & kAllLevelLockMask) == kAllLevelLockMask ? 1 : 0; },
        [&st](int locked) { st.cheats.level_lock = locked != 0 ? kAllLevelLockMask : 0; },
        "Freeze EXP gains for all party members (per-character locks are in Party Editor).");
}

struct CheatGroupSpec
{
    const char* name;
    const char* help;
    std::array<std::string_view, 8> settings;
};

constexpr std::array<CheatGroupSpec, 4> kCheatGroups = {{
    {"Rewards & Multipliers",
     "EXP, Zenny, drop, item, fish multipliers, bench EXP share, Shared Training, and Level Lock.",
     {"cheats.exp_multiplier", "cheats.zenny_multiplier", "cheats.drop_rate_multiplier",
      "cheats.item_multiplier", "cheats.fish_multiplier", "cheats.bench_exp_percent",
      "cheats.shared_training", ""}},
    {"Battle & Combat",
     "Post-battle recovery, Second Wind, AP costs, escape rates, and RNG mode.",
     {"cheats.second_wind", "cheats.post_battle_recovery", "cheats.ap_cost_percent",
      "cheats.dragon_ap_percent", "cheats.escape_rate_mode", "cheats.rng_mode", "", ""}},
    {"Skills, Steal & Masters",
     "Enemy skill learning, stealing, Master lessons and penalties, and Skill Notes.",
     {"cheats.learn_rate_mode", "cheats.steal_rate_mode", "cheats.master_learn_all",
      "cheats.master_penalty_mode", "cheats.master_level_mode", "cheats.free_skill_notes", "", ""}},
    {"Exploration, Fishing & Shops",
     "Random encounters, field regen, fishing line & lure, desert water, and shop prices.",
     {"cheats.no_random_encounters", "cheats.encounter_rate", "cheats.field_step_regen",
      "cheats.fishing_tension_mode", "cheats.keep_fishing_lure", "cheats.desert_water_mode",
      "cheats.shop_buy_percent", "cheats.shop_sell_percent"}},
}};

void BuildBoostersSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    static constexpr std::array<CmdRowSpec, 2> kBoosterCmds = {{
        {"Restore Party HP / AP", OverlayCommand::RestoreParty, "",
         "Refill active party members' HP and AP immediately."},
        {"Grant Max Zenny", OverlayCommand::GrantMaxZenny, "",
         "Set party Zenny to the maximum value."},
    }};
    m.sub_title = "Cheats";
    for (std::size_t i = 0; i < kCheatGroups.size(); ++i)
    {
        const auto& group = kCheatGroups[i];
        bool& open = ov.menu.cheat_groups.at(i);
        m.sub_rows.push_back(ui::Expander(group.name, open, [&open] { open = !open; }, group.help));
        if (open)
        {
            for (const auto id : group.settings)
            {
                if (!id.empty())
                {
                    AppendSettingById(m.sub_rows, st, id, false);
                }
            }
            if (i == 0U)
            {
                m.sub_rows.push_back(LevelLockAllRow(st));
            }
        }
    }
    bool& actions_open = ov.menu.cheat_groups.at(4);
    m.sub_rows.push_back(ui::Expander(
        "Party Actions", actions_open, [&actions_open] { actions_open = !actions_open; },
        "One-shot party restore and currency actions."));
    if (actions_open)
    {
        for (const CmdRowSpec& c : kBoosterCmds)
        {
            m.sub_rows.push_back(MakeCommandRow(ov, c));
        }
    }
    if (HasPartyEditor(ov))
    {
        m.sub_rows.push_back(ui::SubViewRow(
            "Party Editor",
            [&ov] { ov.menu.ShowSubView(ui::SubViewKind::PartyEditor, ui::SubViewKind::Boosters); },
            {}, "Edit character levels, base stats, Masters, and move skills to the Skill Note."));
    }
}
#endif

void BuildQualityOfLifeSubView(Settings& st, ui::Model& m, bool vanilla)
{
    static constexpr std::array<std::string_view, 4> kStartupKeys = {
        "skip_logo",
        "quick_title",
        "intro_fade",
        "title_settings_shortcut",
    };
    static constexpr std::array<std::string_view, 6> kSpeedKeys = {
        "fast_forward_speed", "fast_forward_mode", "battle_fast_forward",
        "mute_fast_forward",  "message_speed",     "fast_cd_load",
    };
    m.sub_title = "Quality of Life";
    std::vector<ui::Row> speed;
    std::vector<ui::Row> world;
    std::vector<ui::Row> startup;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section != "qol" || spec.menu_page == SettingPage::None ||
            (vanilla && spec.vanilla_off) || !HasRealChoice(spec, st))
        {
            continue;
        }
        if (std::ranges::find(kStartupKeys, spec.key) != kStartupKeys.end())
        {
            startup.push_back(RowForSetting(spec, st));
        }
        else if (std::ranges::find(kSpeedKeys, spec.key) != kSpeedKeys.end())
        {
            speed.push_back(RowForSetting(spec, st));
        }
        else
        {
            world.push_back(RowForSetting(spec, st));
        }
    }
    AppendRowGroup(m.sub_rows, "Speed & Loading", speed);
    AppendRowGroup(m.sub_rows, "Movement & World", world);
    AppendRowGroup(m.sub_rows, "Startup & Title", startup);
}

void BuildExperimental(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = "Experimental";
    if (ov.cfg.vanilla || !AppendSettingById(m.sub_rows, st, "video.scene_preset", false))
    {
        return;
    }
    for (std::size_t i = 0; i < kSceneGroups.size(); ++i)
    {
        const auto& group = kSceneGroups[i];
        bool& open = ov.menu.scene_groups.at(i);
        m.sub_rows.push_back(ui::Expander(group.name, open, [&open] { open = !open; }, group.help));
        if (open)
        {
            for (const auto id : group.settings)
            {
                if (!id.empty())
                {
                    AppendSettingById(m.sub_rows, st, id, false);
                }
            }
        }
    }
}

void BuildCategorySubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    using Kind = ui::SubViewKind;

    if (ov.menu.sub_view == Kind::GameFixes)
    {
        m.sub_title = "Game Fixes";
        AppendSectionRows(m.sub_rows, st, "fixes", ov.cfg.vanilla);
        return;
    }
    if (ov.menu.sub_view == Kind::QualityOfLife)
    {
        BuildQualityOfLifeSubView(st, m, ov.cfg.vanilla);
        return;
    }

    if (ov.menu.sub_view == Kind::DisplayExperimental)
    {
        BuildExperimental(ov, st, m);
        return;
    }

    struct CategoryTitle
    {
        Kind kind;
        const char* title;
    };

    static constexpr std::array<CategoryTitle, 7> kTitles = {{
        {Kind::GameplaySettings, "Speed & Loading"},
#if BOF3_FEATURE_REWIND
        {Kind::RecoverySettings, "Autosave & Rewind"},
#else
        {Kind::RecoverySettings, "Autosave"},
#endif
        {Kind::StartupSettings, "Startup & Title"},
        {Kind::DisplayFilters, "Screen Filters"},
        {Kind::TextureSettings, "Rendering & Textures"},
        {Kind::DisplayColor, "Color & Sync"},
        {Kind::DisplayHud, "HUD & Accessibility"},
    }};
    for (const auto& entry : kTitles)
    {
        if (entry.kind == ov.menu.sub_view)
        {
            m.sub_title = entry.title;
            AppendCategoryRows(m.sub_rows, st, entry.kind, ov.cfg.vanilla);
            return;
        }
    }
}

void SetModEnabled(OverlayState& ov, std::size_t index, bool enabled)
{
    if (!CanManageMods(ov) || index >= ov.cfg.mod_count() || ov.cfg.mod_enabled(index) == enabled)
    {
        return;
    }
    const std::string name = ov.cfg.mod_name(index);
    if (!ov.cfg.toggle_mod(index))
    {
        PushToast(ov, std::format("Could not {} {}", enabled ? "enable" : "disable", name),
                  theme::kDanger);
        return;
    }
    ApplyOverlayRuntimeSettings(ov);
}

ui::Row ModSettingRow(OverlayState& ov, std::size_t index, std::size_t setting,
                      const modding::v1::Setting& spec)
{
    auto get = [&ov, index, setting] { return ov.cfg.mod_setting(index, setting); };
    auto set = [&ov, index, setting](int value)
    { (void)ov.cfg.set_mod_setting(index, setting, value); };
    std::string label = spec.label;
    if (spec.type == modding::v1::SettingType::Int)
    {
        return ui::Slider(std::move(label), spec.min, spec.max, spec.step, spec.unit, get, set,
                          spec.help);
    }
    auto options = std::vector<std::string>{"Off", "On"};
    const bool is_choice = spec.type == modding::v1::SettingType::Choice;
    if (is_choice)
    {
        options = spec.labels.empty() ? spec.choices : spec.labels;
    }
    ui::Row row = ui::Choice(std::move(label), std::move(options), get, set, spec.help);
    row.toggle = !is_choice;
    return row;
}

ui::Row ModConsentRow(OverlayState& ov, std::size_t i, std::string help, const std::string& badge)
{
    return ui::Action(
        ov.cfg.mod_name(i),
        [&ov, i]
        {
            if (ov.cfg.consent_mod(i))
            {
                SetModEnabled(ov, i, true);
            }
        },
        [] { return std::string("Disabled"); },
        std::format("{} uses Game internals: it reads and changes the game's internal data and "
                    "functions. This access is unstable, may break when the game updates, and can "
                    "break the game or your save. Enable only mods you trust.",
                    ov.cfg.mod_name(i)),
        std::move(help), badge);
}

void EnterModPage(ui::MenuState& menu, std::size_t index, const std::string& key)
{
    menu.mod_pages.push_back({index, key, menu.sub_focus, menu.sub_scroll});
    menu.sub_focus = 0;
    menu.sub_scroll = 0;
    menu.ClearEdit();
}

void AddModToggle(OverlayState& ov, std::size_t i, std::vector<ui::Row>& rows,
                  const modding::v1::Manifest* info)
{
    std::string help =
        ov.cfg.mod_help ? ov.cfg.mod_help(i) : std::string("Changes take effect immediately.");
    const std::string badge = info && !info->internals.empty() ? "Game internals" : "";
    const bool consent = ov.cfg.mod_needs_consent && ov.cfg.mod_needs_consent(i);
    if (!ov.cfg.mod_enabled(i) && consent)
    {
        rows.push_back(ModConsentRow(ov, i, std::move(help), badge));
        return;
    }
    rows.push_back(ui::Action(
        ov.cfg.mod_name(i), [&ov, i] { SetModEnabled(ov, i, !ov.cfg.mod_enabled(i)); }, [&ov, i]
        { return ov.cfg.mod_enabled(i) ? "Enabled" : "Disabled"; }, {}, std::move(help), badge));
}

void AddModRows(OverlayState& ov, std::size_t i, std::vector<ui::Row>& rows)
{
    const auto* info = ov.cfg.mod_info ? ov.cfg.mod_info(i) : nullptr;
    if (info && !info->settings.empty() && ov.menu.mod_pages.empty())
    {
        rows.push_back(ui::SubViewRow(
            ov.cfg.mod_name(i), [&ov, i] { EnterModPage(ov.menu, i, {}); },
            [&ov, i] { return ov.cfg.mod_enabled(i) ? "Enabled" : "Disabled"; },
            ov.cfg.mod_help ? ov.cfg.mod_help(i) : ""));
        return;
    }
    AddModToggle(ov, i, rows, info);
}

void AddWidget(OverlayState& ov, ui::Model& model, std::size_t i, std::size_t s,
               const modding::v1::Setting& spec)
{
    using Type = modding::v1::SettingType;
    const auto test = [&](const auto& condition)
    { return !condition || ov.cfg.mod_setting(i, condition->index) == condition->value; };
    if (!test(spec.visible_when))
    {
        return;
    }
    auto& rows = model.sub_rows;
    if (!test(spec.enabled_when))
    {
        rows.push_back(ui::Header(spec.label + " (disabled)"));
    }
    else if (spec.type == Type::Section)
    {
        rows.push_back(ui::Header(spec.label));
    }
    else if (spec.type == Type::Page)
    {
        rows.push_back(ui::SubViewRow(
            spec.label, [&ov, i, key = spec.key] { EnterModPage(ov.menu, i, key); }, {},
            spec.help));
    }
    else if (spec.type == Type::Action)
    {
        rows.push_back(ui::Action(
            spec.label,
            [&ov, i, s]
            {
                if (ov.cfg.mod_action)
                {
                    ov.cfg.mod_action(i, s);
                }
            },
            {}, {}, spec.help));
    }
    else
    {
        rows.push_back(ModSettingRow(ov, i, s, spec));
    }
}

void BuildModPage(OverlayState& ov, ui::Model& model)
{
    const auto& page = ov.menu.mod_pages.back();
    const auto i = page.pack;
    if (i >= ov.cfg.mod_count() || !ov.cfg.mod_info)
    {
        return;
    }
    const auto* info = ov.cfg.mod_info(i);
    model.sub_title = ov.cfg.mod_name(i);
    if (page.key.empty())
    {
        AddModRows(ov, i, model.sub_rows);
    }
    if (!info || !ov.cfg.mod_enabled(i))
    {
        return;
    }
    for (std::size_t s = 0; s < info->settings.size(); ++s)
    {
        const auto& spec = info->settings[s];
        if (spec.key == page.key)
        {
            model.sub_title = spec.label;
        }
        if (spec.parent == page.key)
        {
            AddWidget(ov, model, i, s, spec);
        }
    }
    if (page.key.empty() && ov.cfg.reset_mod_settings)
    {
        model.sub_rows.push_back(ui::Action(
            "Reset to defaults", [&ov, i] { ov.cfg.reset_mod_settings(i); }, {},
            "Reset all settings for " + ov.cfg.mod_name(i) + "?"));
    }
}

void RefreshModStoreCatalog(OverlayState& ov)
{
    if (!ov.cfg.mod_store_refresh)
    {
        return;
    }
    ov.mod_store_items.clear();
    ov.mod_store_status = ov.cfg.mod_store_refresh(ov.mod_store_items);
    ov.mod_store_loaded = true;
    if (!ov.mod_store_status.empty())
    {
        PushToast(ov, ov.mod_store_status, ActiveTheme(ov).danger);
    }
    else
    {
        PushToast(ov, std::format("Loaded {} official pack(s)", ov.mod_store_items.size()),
                  ActiveTheme(ov).accent);
    }
}

void BuildModStoreSubView(OverlayState& ov, ui::Model& m)
{
    m.sub_title = "Official Mods (GitHub)";
    m.sub_rows.push_back(ui::Action(
        "Refresh Catalog", [&ov] { RefreshModStoreCatalog(ov); }, {}, "",
        "Fetch the official bof3-mods catalog from GitHub over HTTPS."));
    if (!ov.mod_store_loaded)
    {
        ui::Row hint = ui::Header("Offline until requested");
        hint.help = "Select Refresh Catalog to fetch official packs from GitHub.";
        m.sub_rows.push_back(std::move(hint));
        return;
    }
    if (!ov.mod_store_status.empty())
    {
        ui::Row err = ui::Header(ov.mod_store_status);
        err.help = "Check your connection and try Refresh Catalog again.";
        m.sub_rows.push_back(std::move(err));
        return;
    }
    if (ov.mod_store_items.empty())
    {
        m.sub_rows.push_back(ui::Header("No official packs available"));
        return;
    }
    m.sub_rows.push_back(ui::Header("Available Packs"));
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        const std::string id = item.id;
        const std::string name = item.name;
        const bool installed = item.installed;
        const std::string help = item.description.empty()
                                     ? std::string("Verified official PK4 pack.")
                                     : item.description;
        m.sub_rows.push_back(ui::Action(
            name,
            [&ov, id, name]
            {
                if (!ov.cfg.mod_store_install)
                {
                    return;
                }
                const auto [ok, msg] = ov.cfg.mod_store_install(id);
                PushToast(ov, msg, ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
                if (ok)
                {
                    for (ModStoreItem& entry : ov.mod_store_items)
                    {
                        if (entry.id == id)
                        {
                            entry.installed = true;
                        }
                    }
                }
            },
            [installed] { return installed ? std::string("Update") : std::string("Install"); },
            std::format("{} {} from GitHub? The download is verified against its SHA-256 digest.",
                        installed ? "Update" : "Install", name),
            help));
        if (installed && ov.cfg.mod_store_remove)
        {
            m.sub_rows.push_back(ui::Action(
                std::format("Remove {}", name),
                [&ov, id]
                {
                    const auto [ok, msg] = ov.cfg.mod_store_remove(id);
                    PushToast(ov, msg, ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
                    if (ok)
                    {
                        for (ModStoreItem& entry : ov.mod_store_items)
                        {
                            if (entry.id == id)
                            {
                                entry.installed = false;
                            }
                        }
                    }
                },
                {}, std::format("Remove {}.pk4 from the mods folder?", id),
                "Delete the downloaded .pk4 file from the mods folder."));
        }
    }
}

void BuildModsSubView(OverlayState& ov, ui::Model& m)
{
    if (!ov.menu.mod_pages.empty())
    {
        BuildModPage(ov, m);
        return;
    }
    m.sub_title = "Mods";
    if (ov.cfg.mod_store_refresh && ov.cfg.mod_store_install)
    {
        m.sub_rows.push_back(ui::SubViewRow(
            "Browse Official Mods (GitHub)",
            [&ov]
            {
                ov.menu.ShowSubView(ui::SubViewKind::ModStore, ui::SubViewKind::Mods);
                if (!ov.mod_store_loaded)
                {
                    RefreshModStoreCatalog(ov);
                }
            },
            {}, "Download and verify official packs from GitHub (connects only when opened)."));
    }
    const std::size_t count = ov.cfg.mod_count();
    if (count == 0U)
    {
        ui::Row empty = ui::Header("No mods installed");
        empty.help = "Place .pk4 files in the mods folder next to the executable, then restart.";
        m.sub_rows.push_back(std::move(empty));
        return;
    }

    for (std::size_t i = 0U; i < count; ++i)
    {
        AddModRows(ov, i, m.sub_rows);
    }
}

void BuildSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title.clear();
    m.sub_rows.clear();
    switch (ov.menu.sub_view)
    {
    case ui::SubViewKind::SaveStates:
        BuildSaveStatesSubView(ov, m);
        break;
    case ui::SubViewKind::Boosters:
#if BOF3_FEATURE_CHEATS
        BuildBoostersSubView(ov, st, m);
#endif
        break;
    case ui::SubViewKind::PartyEditor:
#if BOF3_FEATURE_CHEATS
        BuildPartyEditorSubView(ov, m);
#endif
        break;
    case ui::SubViewKind::GamepadBindings:
    case ui::SubViewKind::KeyboardBindings:
        BuildBindingsSubView(ov, ov.menu.sub_view == ui::SubViewKind::GamepadBindings, m);
        break;
    case ui::SubViewKind::MemoryCards:
        BuildMemoryCardsSubView(ov, st, m);
        break;
    case ui::SubViewKind::Mods:
        BuildModsSubView(ov, m);
        break;
    case ui::SubViewKind::ModStore:
        BuildModStoreSubView(ov, m);
        break;
    case ui::SubViewKind::RadialSlots:
        m.sub_title = "Quick Wheel";
        AppendSectionRows(m.sub_rows, st, "radial");
        break;
    case ui::SubViewKind::SearchSettings:
        BuildSearchSubView(ov, st, m);
        break;
    case ui::SubViewKind::StickSettings:
        m.sub_title = "Sticks & Triggers";
        AddStickSliders(ov, m.sub_rows);
        break;
    default:
        BuildCategorySubView(ov, st, m);
        break;
    }
    m.sub_title =
        std::string(ov.localization.Text(SubViewTextId(ov.menu.sub_view) + ".label", m.sub_title));
}

void LocalizeSubView(const OverlayState& ov, ui::Model& model)
{
    if (!model.sub_title.empty() && ov.menu.sub_view != ui::SubViewKind::SearchSettings)
    {
        const std::string key = SubViewTextId(ov.menu.sub_view) + ".label";
        const auto title = ov.localization.Text(key, {});
        if (!title.empty())
        {
            model.sub_title.assign(title);
        }
    }
    if (ov.localization.HasTranslations())
    {
        LocalizeSettingRows(ov.localization, model.sub_rows);
    }
}

}

ui::Row MakeSettingRow(const SettingSpec& spec, Settings& settings)
{
    return RowForSetting(spec, settings);
}

void EnsureSkinAtlasLoaded(OverlayState& ov)
{
    ov.skin_idle_sec = 0.0F;
    if (ov.skin_atlas.Loaded() || ov.skin_atlas.Attempted())
    {
        return;
    }
    const std::filesystem::path base = !ExecutableDir().empty() ? ExecutableDir() : ov.cfg.data_dir;
    const machine::IUiSkinProvider* provider =
        ov.cfg.game != nullptr ? ov.cfg.game->ui_skin : nullptr;
    (void)ov.skin_atlas.EnsureLoaded(ov.active_backend, ov.cfg.disc, provider,
                                     base.empty() ? std::filesystem::path{} : (base / "cache"));
}

void TickSkinIdleEviction(OverlayState& ov, float dt_sec)
{
    constexpr float kSkinIdleReleaseSec = 30.0F;
    if (!ov.skin_atlas.Loaded())
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    const Settings* st = ov.cfg.settings;
    const bool busy = ov.mode != OverlayMode::Hidden || !ov.toasts.empty() ||
                      !ov.cfg.initial_surface.empty() ||
                      (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display));
    if (busy)
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    ov.skin_idle_sec += dt_sec;
    if (ov.skin_idle_sec >= kSkinIdleReleaseSec)
    {
        ov.skin_atlas.Release(ov.active_backend);
        ov.skin_idle_sec = 0.0F;
    }
}

void PlayUiSfx(OverlayState& ov, machine::SkinSfxId id)
{
    const Settings* st = ov.cfg.settings;
    if (!ov.skin_atlas.Loaded() || ov.cfg.offscreen ||
        (st != nullptr && (st->muted || st->mute_output)))
    {
        return;
    }
    ov.skin_atlas.PlaySfx(ov.cfg.audio, id,
                          st != nullptr ? core::Clamp(st->volume * st->sfx_volume, 0.0F, 1.0F)
                                        : 1.0F);
}

theme::UiTheme ActiveTheme(const OverlayState& ov)
{
    if (const auto mod = theme::ActiveModTheme())
    {
        return *mod;
    }
    return theme::MakeGameTheme(&ov.skin_atlas, true, ov.ui_anim_sec);
}

struct MenuTabDef
{
    const char* id;
    const char* name;
    const char* help;
    void (*build)(OverlayState&, Settings&, ui::Tab&);
};

constexpr std::array<MenuTabDef, ui::kMaxMenuTabs> kMenuTabs = {{
    {"play", "Play", "Resume, quick save/load, rewind, soft reset and exit.", AddPlayTab},
    {"game", "Gameplay", "Pacing, saves, memory cards, fixes, mods, language and system.",
     AddGameplayTab},
    {"display", "Display", "Fullscreen, look preset, widescreen, rendering, filters and HUD.",
     AddDisplayTab},
    {"sound", "Sound", "Volume sliders, output device, latency and focus audio behavior.",
     AddSoundTab},
    {"controls", "Controls", "Button prompt style, bindings, stick tuning and radial slots.",
     AddControlsTab},
    {"developer", "Developer", "Debug console, log verbosity, VRAM inspection, and diagnostics.",
     AddDeveloperTab},
}};

void BuildMenuModel(OverlayState& ov, ui::Model& model)
{
    static Settings s_fallback;
    Settings& st = ov.cfg.settings != nullptr ? *ov.cfg.settings : s_fallback;
    if ((ov.menu.sub_view == ui::SubViewKind::Mods ||
         ov.menu.sub_view == ui::SubViewKind::ModStore) &&
        !CanManageMods(ov))
    {
        ov.menu.ShowSubView(ui::SubViewKind::None);
    }
    model.localization = &ov.localization;
    model.vanilla = ov.cfg.vanilla;
    model.tab_count = st.developer_mode ? static_cast<int>(ui::kMaxMenuTabs)
                                        : static_cast<int>(ui::kDefaultMenuTabs);
    model.open_search = [&ov]()
    {
        ov.menu.ShowSubView(ui::SubViewKind::SearchSettings);
        ov.menu.search_typing = !ov.last_input_gamepad;
    };
    for (int i = 0; i < model.tab_count; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const auto key = std::string("tab.") + kMenuTabs[idx].id;
        model[idx].name = ov.localization.Text(key + ".label", kMenuTabs[idx].name);
        model[idx].help = ov.localization.Text(key + ".help", kMenuTabs[idx].help);
        model[idx].rows.clear();
        kMenuTabs[idx].build(ov, st, model[idx]);
        if (ov.localization.HasTranslations())
        {
            LocalizeSettingRows(ov.localization, model[idx].rows);
        }
    }
    BuildSubView(ov, st, model);
    LocalizeSubView(ov, model);
}

void ApplyMenuChanges(OverlayState& ov)
{
#if BOF3_FEATURE_CHEATS
    if (ov.cfg.cheats != nullptr && ov.cfg.settings != nullptr)
    {
        ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
    }
#endif
    SaveCurrentSettings(ov);
    if (std::exchange(ov.bindings_dirty, false))
    {
        SaveCurrentKeybindings(ov);
    }
}

ui::Device ActiveDevice(const OverlayState& ov)
{
    if (!ov.last_input_gamepad)
    {
        return ui::Device::Keyboard;
    }
    constexpr std::array<ui::Device, 3> kForced = {ui::Device::PlayStation, ui::Device::Xbox,
                                                   ui::Device::Switch};
    const int style = ov.cfg.settings != nullptr ? ov.cfg.settings->glyph_style : 0;
    return style >= 1 && std::cmp_less_equal(style, kForced.size())
               ? kForced[static_cast<std::size_t>(style - 1)]
               : ov.pad_device;
}

ui::Rect GameViewportRect(const ui::Vec2& disp, float dpi, SDL_Window* window)
{
    ui::Rect game_rect{0.0F, 0.0F, disp.x, disp.y};
    const frontend::DisplayViewport vp = frontend::GetDisplayViewport();
    if (vp.w <= 0 || vp.h <= 0)
    {
        return game_rect;
    }
    float sx = dpi > 0.0F ? dpi : 1.0F;
    float sy = sx;
    if (window != nullptr && disp.x > 0.0F && disp.y > 0.0F)
    {
        int px_w = 0;
        int px_h = 0;
        SDL_GetWindowSizeInPixels(window, &px_w, &px_h);
        if (px_w > 0 && px_h > 0)
        {
            sx = static_cast<float>(px_w) / disp.x;
            sy = static_cast<float>(px_h) / disp.y;
        }
    }
    const float x0 = static_cast<float>(vp.x) / sx;
    const float y0 = static_cast<float>(vp.y) / sy;
    return ui::Rect{x0, y0, x0 + (static_cast<float>(vp.w) / sx),
                    y0 + (static_cast<float>(vp.h) / sy)};
}

ui::Rect WindowSafeArea(ui::Vec2 disp, const frontend::SafeFraction& f)
{
    return ui::Rect{f.x0 * disp.x, f.y0 * disp.y, f.x1 * disp.x, f.y1 * disp.y};
}

ui::UiFrame CurrentFrame(const OverlayState& ov)
{
    const ui::Vec2 disp = ov.active_backend != nullptr
                              ? ov.active_backend->Input().display_size
                              : ui::Vec2{ui::kDefaultDisplayW, ui::kDefaultDisplayH};
    const float dpi = ov.window != nullptr ? SDL_GetWindowDisplayScale(ov.window) : 1.0F;
    return ui::MakeFrame(disp, dpi, GameViewportRect(disp, dpi, ov.window),
                         WindowSafeArea(disp, frontend::WindowSafeFraction()));
}

void ExecuteSoftReset(OverlayState& ov)
{
    if (!ov.cfg.reset_machine)
    {
        return;
    }
    if (machine::Machine* next = ov.cfg.reset_machine(); next != nullptr)
    {
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->Flush();
            ov.cfg.audio->ArmSmoothRamp();
        }
        ClearRewindHistory(ov, 0U);
        CloseAllMenus(ov);
        return;
    }
    ov.cfg.machine = nullptr;
    PushToast(ov, "Soft Reset failed", theme::kDanger);
}

void ExecuteReturnToTitle(OverlayState& ov)
{
    const auto reset = ov.cfg.reset_to_title ? ov.cfg.reset_to_title : ov.cfg.reset_machine;
    if (!reset)
    {
        return;
    }
    if (machine::Machine* next = reset(); next != nullptr)
    {
        next->SetSkipLogo(true);
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->Flush();
            ov.cfg.audio->ArmSmoothRamp();
        }
        ClearRewindHistory(ov, 0U);
        CloseAllMenus(ov);
        return;
    }
    ov.cfg.machine = nullptr;
    PushToast(ov, "Return to title failed", theme::kDanger);
}

void OpenSoftResetDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, OverlayTab::Play);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
    ov.menu.dialog_run = [&ov] { DispatchCommand(ov, OverlayCommand::SoftReset); };
}

void OpenReturnToTitleDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, OverlayTab::Play);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Return to the title screen? Unsaved progress is lost.";
    ov.menu.dialog_run = [&ov] { DispatchCommand(ov, OverlayCommand::ReturnToTitle); };
}

void OpenConsole(OverlayState& ov)
{
    EnsureSkinAtlasLoaded(ov);
    SetMode(ov, OverlayMode::Console);
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(true);
    }
}

void DrawConsoleMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::Console || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    if (ui::UpdateConsole(ov.console, ov.active_backend->ConsumeTextInput(), ov.nav_fired, ov))
    {
        CloseAllMenus(ov);
        return;
    }
    ui::DrawConsole(ui::Canvas(ov.active_backend, CurrentFrame(ov)), ov.console, ActiveDevice(ov),
                    ov.bindings, ActiveTheme(ov));
}

static void PlayMenuResultSfx(OverlayState& ov, machine::SkinSfxId sfx, ui::Result result,
                              bool title_settings_open)
{
    const bool title_close =
        title_settings_open && (result == ui::Result::Close || ov.mode == OverlayMode::Hidden);
    if (sfx != machine::SkinSfxId::Count && !title_close)
    {
        PlayUiSfx(ov, sfx);
    }
}

static void UpdateMenuFromInput(OverlayState& ov, const ui::Canvas& canvas, ui::Model& model,
                                const theme::UiTheme& ui_theme)
{
    const ui::InputState in = canvas.Input();
    const ui::Mouse mouse{in.mouse_pos, in.mouse_left_clicked, in.mouse_right_clicked,
                          in.mouse_wheel, in.mouse_press_pos};
    machine::SkinSfxId sfx = machine::SkinSfxId::Count;
    const auto previous_view = ov.menu.sub_view;
    const bool had_dialog = ov.menu.dialog;
    const bool title_settings_open = ov.title_settings.opened;
    const int previous_language = ov.cfg.language_index ? ov.cfg.language_index() : 0;
    const ui::Result res = ui::Update(canvas, model, ov.menu, ov.nav_fired, mouse, ui_theme, &sfx);
    const bool changed_view = previous_view != ov.menu.sub_view;
    if (changed_view || had_dialog != ov.menu.dialog)
    {
        ov.nav.Rearm();
    }
    PlayMenuResultSfx(ov, sfx, res, title_settings_open);
    if (res == ui::Result::Close)
    {
        CloseAllMenus(ov);
    }
    else if (changed_view || res == ui::Result::Changed)
    {
        const bool changed_language =
            ov.cfg.language_index && ov.cfg.language_index() != previous_language;
        // Language selection handles its own persistence.
        if (!changed_view && !changed_language && previous_view != ui::SubViewKind::Mods &&
            previous_view != ui::SubViewKind::ModStore)
        {
            ApplyMenuChanges(ov);
        }
        BuildMenuModel(ov, model);
    }
}

static void FocusFirstSearchResult(ui::MenuState& menu, const ui::Model& model)
{
    const auto first = std::ranges::find(model.sub_rows, ui::Row::Kind::Value, &ui::Row::kind);
    if (first != model.sub_rows.end())
    {
        menu.sub_focus = static_cast<int>(first - model.sub_rows.begin());
    }
}

void DrawMainMenuShell(OverlayState& ov)
{
    if (ov.menu_alpha <= kMinVisibleAlpha || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::Canvas canvas(ov.active_backend, CurrentFrame(ov));
    const bool typing = ov.mode == OverlayMode::MainMenu && EditingSearch(ov);
    ui::Model model;
    bool clicked_cancel = false;
    if (typing && canvas.Input().mouse_left_clicked)
    {
        BuildMenuModel(ov, model);
        const ui::Layout lay = ui::ComputeLayout(canvas, model, ov.menu, ActiveTheme(ov));
        clicked_cancel = lay.back.Contains(canvas.Input().mouse_pos);
    }
    const bool submitted = typing && UpdateSearchText(ov, clicked_cancel);
    BuildMenuModel(ov, model);
    if (submitted)
    {
        FocusFirstSearchResult(ov.menu, model);
    }
    else if (ov.mode == OverlayMode::MainMenu && !typing)
    {
        UpdateMenuFromInput(ov, canvas, model, ActiveTheme(ov));
    }
    if (ov.mode == OverlayMode::MainMenu)
    {
        ov.active_backend->SetTextInputActive(EditingSearch(ov));
    }
    ui::Draw(canvas, model, ov.menu, ActiveDevice(ov), ov.bindings, ov.menu_alpha,
             ov.localization.Text("title.settings", "Settings"), ActiveTheme(ov));
}

}
