#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{

[[nodiscard]] runtime::CharacterEdit EditFromSnapshot(const runtime::CharacterSnapshot& s) noexcept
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

[[nodiscard]] ui::Row PartyLevelRow(OverlayState& ov, const runtime::PartyEditor& pe, int char_idx)
{
    constexpr int kMinLevel = 1;
    constexpr int kMaxLevel = 99;
    constexpr int kHardMaxLevel = 255; // Character.level is u8
    ui::Row row = ui::Slider(
        "Level (Recalc Stats & Spells)", kMinLevel, kMaxLevel, 1, "",
        [pe, char_idx]
        {
            runtime::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) ? s.level : kMinLevel;
        },
        [&ov, pe, char_idx](int target_lvl)
        {
            runtime::CharacterSnapshot s{};
            if (pe.set_character_level(char_idx, target_lvl) && pe.read_character(char_idx, s))
            {
                ToastParty(ov, std::format("{} set to Lv.{}", s.name, s.level));
            }
        },
        "Raising adds level-up growth to the current stats; lowering rebuilds them from Lv.1 "
        "and removes natural abilities above the new level while keeping master and enemy skills.");
    row.has_hard_bounds = true;
    row.hard_min = kMinLevel;
    row.hard_max = kHardMaxLevel;
    return row;
}

[[nodiscard]] ui::Row PartyResetDefaultsRow(OverlayState& ov, const runtime::PartyEditor& pe,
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
                    std::format("Skill Notes is full: make room before resetting {}", char_name),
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

[[nodiscard]] ui::Row PartyStashRow(OverlayState& ov, const runtime::PartyEditor& pe, int char_idx,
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
            runtime::CharacterSnapshot s{};
            const int n = pe.read_character(char_idx, s) ? s.skill_count : 0;
            return n > 0 ? std::format("{} equipped", n) : std::string("None");
        },
        {}, "Move equipped learned/master skills off this character into the Skill Note.");
}

[[nodiscard]] ui::Row PartyLevelLockRow(OverlayState& ov, int char_idx)
{
    const unsigned bit = 1U << static_cast<unsigned>(char_idx);
    return ui::Choice(
        "Lock Level (0 EXP)", {"Off", "On"},
        [&ov, bit]
        {
            return ov.cfg.host.settings != nullptr &&
                           (static_cast<unsigned>(ov.cfg.host.settings->cheats.level_lock) & bit) !=
                               0U
                       ? 1
                       : 0;
        },
        [&ov, bit](int locked)
        {
            if (ov.cfg.host.settings == nullptr)
            {
                return;
            }
            const auto cur = static_cast<unsigned>(ov.cfg.host.settings->cheats.level_lock);
            ov.cfg.host.settings->cheats.level_lock =
                static_cast<int>(locked != 0 ? (cur | bit) : (cur & ~bit));
        },
        "Hold EXP at next level - 1 for this character until unlocked (safe for waiting on "
        "Masters).");
}

void AppendPartyEditorLevelRows(OverlayState& ov, const runtime::PartyEditor& pe, int char_idx,
                                const std::string& char_name, std::vector<ui::Row>& rows)
{
    rows.push_back(ui::Header("Level & Growth"));
    if (pe.set_character_level != nullptr)
    {
        rows.push_back(PartyLevelRow(ov, pe, char_idx));
    }
    constexpr int kMaxLevelLockChars = 8;
    if (ov.cfg.host.settings != nullptr && char_idx >= 0 && char_idx < kMaxLevelLockChars)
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

[[nodiscard]] ui::Row PartyMasterRow(OverlayState& ov, const runtime::PartyEditor& pe, int char_idx)
{
    std::vector<std::string> labels{std::string(ov.localization.Text("value.none", "None"))};
    for (int i = 0; i < pe.mentor_count(); ++i)
    {
        const std::string key = std::format("master.{}", i);
        labels.emplace_back(ov.localization.Text(key, pe.mentor_name(i)));
    }
    return ui::Choice(
        "Current Master", std::move(labels),
        [pe, char_idx]
        {
            runtime::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) && s.mentor_id >= 0 ? s.mentor_id + 1 : 0;
        },
        [&ov, pe, char_idx](int choice)
        {
            runtime::CharacterSnapshot s{};
            if (!pe.read_character(char_idx, s))
            {
                return;
            }
            runtime::CharacterEdit edit = EditFromSnapshot(s);
            edit.mentor_id = choice - 1;
            if (pe.write_character(char_idx, edit))
            {
                const std::string_view label =
                    choice > 0 ? ov.localization.Text(std::format("master.{}", choice - 1),
                                                      pe.mentor_name(choice - 1))
                               : ov.localization.Text("value.none", "None");
                ToastParty(ov, std::format("{} master: {}", s.name, label));
            }
        },
        "Assign or clear this character's Master and apply its level-up growth modifiers.");
}

[[nodiscard]] ui::Row PartyMasterSinceRow(const runtime::PartyEditor& pe, int char_idx, int level)
{
    return ui::Slider(
        "Master Since Level", 1, std::max(1, level), 1, "",
        [pe, char_idx]
        {
            runtime::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) ? std::max(1, s.mentor_level) : 1;
        },
        [pe, char_idx](int mlvl)
        {
            runtime::CharacterSnapshot s{};
            if (!pe.read_character(char_idx, s) || s.mentor_id < 0)
            {
                return;
            }
            runtime::CharacterEdit edit = EditFromSnapshot(s);
            edit.mentor_level = mlvl;
            pe.write_character(char_idx, edit);
        },
        "Level when apprenticeship started. Recomputing stats applies Master modifiers for "
        "every level-up from this level onward.");
}

[[nodiscard]] ui::Row PartyRecomputeRow(OverlayState& ov, const runtime::PartyEditor& pe,
                                        int char_idx, int level)
{
    return ui::Action(
        "Recompute Stats for Current Level",
        [&ov, pe, char_idx]
        {
            runtime::CharacterSnapshot s{};
            if (pe.read_character(char_idx, s) && pe.set_character_level(char_idx, s.level))
            {
                ToastParty(ov, std::format("Recomputed {} stats for Lv.{}", s.name, s.level));
            }
        },
        [level] { return std::format("Lv.{}", level); }, {},
        "Rebuild base and live stats from Lv.1 to current level, applying natural growth and "
        "active Master modifiers from Master Since Level onward.");
}

constexpr std::size_t kMaxMasterSkills = 5U;

struct MasterInfoSpec
{
    int hp;
    int ap;
    int pwr;
    int def;
    int agl;
    int intl;
    std::array<int, kMaxMasterSkills> skill_levels;
    int skill_count;
};

constexpr std::array<MasterInfoSpec, 17> kMasterInfo = {{
    {2, -2, 2, 1, 0, -3, {3, 5, 8, 0, 0}, 3}, // Bunyan
    {0, 1, -1, -1, 0, 2, {2, 4, 0, 0, 0}, 2}, // Mygas
    {-1, 1, -2, 1, 0, 2, {2, 5, 0, 0, 0}, 2}, // Yggdrasil
    {-1, -2, 1, 0, 1, 0, {3, 5, 0, 0, 0}, 2}, // D'lonzo
    {4, 0, 1, 3, -3, -3, {2, 4, 6, 0, 0}, 3}, // Fahl
    {0, 0, 0, 0, 0, 0, {4, 7, 0, 0, 0}, 2}, // Durandal
    {4, 3, -1, -1, -1, -1, {3, 5, 8, 0, 0}, 3}, // Giotto
    {0, 1, -2, 0, 0, 1, {2, 5, 0, 0, 0}, 2}, // Hondara
    {0, 4, -2, -2, 0, 4, {2, 4, 6, 0, 0}, 3}, // Emitai
    {-3, 3, 1, -3, 1, 3, {3, 5, 8, 12, 15}, 5}, // Deis
    {2, -2, 2, 1, -1, -1, {3, 6, 0, 0, 0}, 2}, // Hachio
    {0, 0, 1, 0, 0, 0, {0, 0, 0, 0, 0}, 0}, // Bais
    {0, 0, 0, 1, 0, 0, {0, 0, 0, 0, 0}, 0}, // Lang
    {0, 0, 0, 0, 0, 1, {0, 0, 0, 0, 0}, 0}, // Lee
    {1, 0, 0, 0, 0, 0, {0, 0, 0, 0, 0}, 0}, // Wynn
    {-6, -6, 2, 2, 1, 2, {3, 6, 9, 0, 0}, 3}, // Ladon
    {-1, 0, -1, -1, 2, 0, {2, 5, 8, 0, 0}, 3}, // Meryleep
}};

[[nodiscard]] int FloorZero(int delta) noexcept
{
    return std::max(0, delta);
}

[[nodiscard]] std::string FormatNextSkill(const MasterInfoSpec& info, int current_level,
                                          int master_since_level)
{
    if (info.skill_count <= 0)
    {
        return "No skills (stat only)";
    }
    const int gained = std::max(0, current_level - std::max(1, master_since_level));
    for (int i = 0; i < info.skill_count; ++i)
    {
        const int req = info.skill_levels[static_cast<std::size_t>(i)];
        if (gained < req)
        {
            const int rem = req - gained;
            return std::format("Next skill in {} lv", rem);
        }
    }
    return "All learned";
}

void AppendPartyEditorMasterRows(OverlayState& ov, const runtime::PartyEditor& pe, int char_idx,
                                 const runtime::CharacterSnapshot& cur, std::vector<ui::Row>& rows)
{
    if (pe.write_character == nullptr || pe.mentor_count == nullptr || pe.mentor_name == nullptr)
    {
        return;
    }
    rows.push_back(ui::Header("Master"));
    rows.push_back(PartyMasterRow(ov, pe, char_idx));
    if (cur.mentor_id >= 0)
    {
        const MasterGrowthPreview preview =
            FormatMasterGrowthPreview(cur.mentor_id, cur.level, cur.mentor_level);
        if (!preview.stat_deltas.empty())
        {
            ui::Row delta_row = ui::Header(preview.stat_deltas);
            delta_row.id = "party_editor.master_delta";
            delta_row.help = "BOF3 floors each level-up stat gain at 0, so negative Master "
                             "modifiers never decrease a stat.";
            delta_row.badges.push_back(preview.next_skill);
            rows.push_back(std::move(delta_row));
        }
        rows.push_back(PartyMasterSinceRow(pe, char_idx, cur.level));
    }
    if (pe.set_character_level != nullptr)
    {
        rows.push_back(PartyRecomputeRow(ov, pe, char_idx, cur.level));
    }
}

struct StatSliderSpec
{
    const char* label;
    int min_v;
    int hard_max_v;
    int runtime::CharacterSnapshot::* read_field;
    int runtime::CharacterEdit::* write_field;
};

[[nodiscard]] ui::Row MakePartyStatSlider(const runtime::PartyEditor& pe, int char_idx, int max_v,
                                          const StatSliderSpec& spec, const std::string& live_help)
{
    ui::Row row = ui::Slider(
        spec.label, spec.min_v, max_v, 1, "",
        [pe, char_idx, r = spec.read_field, min_v = spec.min_v]
        {
            runtime::CharacterSnapshot s{};
            return pe.read_character(char_idx, s) ? s.*r : min_v;
        },
        [pe, char_idx, w = spec.write_field](int val)
        {
            runtime::CharacterSnapshot s{};
            if (!pe.read_character(char_idx, s))
            {
                return;
            }
            runtime::CharacterEdit edit = EditFromSnapshot(s);
            edit.*w = val;
            pe.write_character(char_idx, edit);
        },
        live_help);
    row.has_hard_bounds = true;
    row.hard_min = spec.min_v;
    row.hard_max = spec.hard_max_v;
    return row;
}

void AppendPartyEditorStatRows(const runtime::PartyEditor& pe, int char_idx,
                               const runtime::CharacterSnapshot& cur, std::vector<ui::Row>& rows)
{
    if (pe.write_character == nullptr)
    {
        return;
    }
    constexpr int kStatMax = 999;
    constexpr int kPoolStatHardMax = 65534; // u16, 65535 is sentinel
    constexpr int kCombatStatHardMax = 32767; // s16 battle limit
    const std::string live_help = std::format(
        "Live with equipment: HP {} | AP {} | PWR {} | DEF {} | AGL {} | INT {}", cur.max_hp,
        cur.max_ap, cur.live_power, cur.live_defense, cur.live_agility, cur.live_intelligence);
    rows.push_back(ui::Header("Base Stats"));
    constexpr std::array<StatSliderSpec, 6> kSpecs = {{
        {"Base Max HP", 1, kPoolStatHardMax, &runtime::CharacterSnapshot::base_hp,
         &runtime::CharacterEdit::base_hp},
        {"Base Max AP", 0, kPoolStatHardMax, &runtime::CharacterSnapshot::base_ap,
         &runtime::CharacterEdit::base_ap},
        {"Base Power", 1, kCombatStatHardMax, &runtime::CharacterSnapshot::base_power,
         &runtime::CharacterEdit::base_power},
        {"Base Defense", 1, kCombatStatHardMax, &runtime::CharacterSnapshot::base_defense,
         &runtime::CharacterEdit::base_defense},
        {"Base Agility", 1, kCombatStatHardMax, &runtime::CharacterSnapshot::base_agility,
         &runtime::CharacterEdit::base_agility},
        {"Base Intelligence", 1, kCombatStatHardMax, &runtime::CharacterSnapshot::base_intelligence,
         &runtime::CharacterEdit::base_intelligence},
    }};
    for (const StatSliderSpec& spec : kSpecs)
    {
        rows.push_back(MakePartyStatSlider(pe, char_idx, kStatMax, spec, live_help));
    }
}

[[nodiscard]] ui::Row PartyResetAllDefaultsRow(OverlayState& ov, const runtime::PartyEditor& pe)
{
    return ui::Action(
        "Reset All Characters to Defaults",
        [&ov, pe]
        {
            const int rc = pe.reset_all_to_defaults();
            if (rc < 0)
            {
                PushToast(ov, "Skill Notes is full: make room before resetting party",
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

void AppendPartyEditorPartyRows(OverlayState& ov, const runtime::PartyEditor& pe,
                                std::vector<ui::Row>& rows)
{
    rows.push_back(ui::Header("Party"));
    if (pe.reset_all_to_defaults != nullptr)
    {
        rows.push_back(PartyResetAllDefaultsRow(ov, pe));
    }
    if (ov.cfg.host.open_card_save)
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
        ui::Row currency_row = ui::Slider(
            "Currency", 0, kMaxCurrency, kCurrencyStep, "",
            [pe]
            {
                const std::uint32_t raw = pe.read_currency();
                return static_cast<int>(std::min<std::uint32_t>(
                    raw, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
            },
            [pe](int val) { pe.write_currency(static_cast<std::uint32_t>(std::max(0, val))); },
            "Adjust party funds immediately.");
        currency_row.has_hard_bounds = true;
        currency_row.hard_min = 0;
        currency_row.hard_max = std::numeric_limits<int>::max();
        rows.push_back(std::move(currency_row));
    }
}

struct PartyRoster
{
    std::vector<int> indices;
    std::vector<std::string> labels;
};

[[nodiscard]] PartyRoster ReadPartyRoster(const runtime::PartyEditor& pe)
{
    PartyRoster roster;
    for (int i = 0; i < pe.character_count(); ++i)
    {
        runtime::CharacterSnapshot snap{};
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

struct PartySwapChoices
{
    std::vector<int> indices;
    std::vector<std::string> labels;
};

[[nodiscard]] std::string_view PartySwapEraLabel(int char_id) noexcept
{
    switch (char_id)
    {
    case 0:
    case 1:
        return "Young";
    case 7:
    case 8:
        return "Adult";
    case 9:
        return "Pajama";
    case 10:
        return "Whelp";
    default:
        return {};
    }
}

[[nodiscard]] std::string_view FallbackNameForCharId(int char_id) noexcept
{
    switch (char_id)
    {
    case 0:
    case 7:
    case 9:
        return "Ryu";
    case 1:
    case 8:
        return "Nina";
    case 2:
        return "Garr";
    case 3:
        return "Teepo";
    case 4:
        return "Rei";
    case 5:
        return "Momo";
    case 6:
        return "Peco";
    case 10:
        return "Whelp";
    default:
        return "Character";
    }
}

[[nodiscard]] std::string FormatPartySwapLabel(std::string_view name, int char_id)
{
    const std::string_view display_name = name.empty() ? FallbackNameForCharId(char_id) : name;
    const std::string_view era = PartySwapEraLabel(char_id);
    if (!era.empty())
    {
        return std::format("{} ({}, #{})", display_name, era, char_id);
    }
    return std::format("{} (#{})", display_name, char_id);
}

PartySwapChoices BuildPartySwapChoices(const runtime::PartyEditor& pe, const PartyRoster& roster,
                                       bool allow_all)
{
    PartySwapChoices out{};
    for (std::size_t i = 0U; i < roster.indices.size(); ++i)
    {
        runtime::CharacterSnapshot snap{};
        if (!pe.read_character(roster.indices[i], snap) || !snap.valid)
        {
            continue;
        }
        if (allow_all || snap.joined)
        {
            const int cid = snap.character_id >= 0 ? snap.character_id : roster.indices[i];
            if (std::ranges::find(out.indices, cid) != out.indices.end())
            {
                continue;
            }
            const std::string_view name =
                snap.name[0] != '\0' ? std::string_view(snap.name) : FallbackNameForCharId(cid);
            out.indices.push_back(cid);
            out.labels.push_back(FormatPartySwapLabel(name, cid));
        }
    }
    return out;
}

void HandlePartySlotSwapChoice(OverlayState& ov, const runtime::PartyEditor& pe, int slot,
                               const std::vector<int>& choices, int next)
{
    if (next < 0 || std::cmp_greater_equal(next, choices.size()))
    {
        return;
    }
    if (pe.swap_party_slot(slot, choices[static_cast<std::size_t>(next)]))
    {
        ToastParty(ov, std::format("Swapped active slot {}", slot + 1));
    }
}

void AppendActivePartySwapRows(OverlayState& ov, const runtime::PartyEditor& pe,
                               const PartyRoster& roster, std::vector<ui::Row>& rows)
{
    if (pe.read_party_slot == nullptr || pe.swap_party_slot == nullptr || roster.indices.empty())
    {
        return;
    }
    const bool allow_all =
        ov.cfg.host.settings != nullptr &&
        ov.cfg.host.settings->cheats.party_change_anywhere == runtime::kPartyChangeAll;
    const PartySwapChoices choices = BuildPartySwapChoices(pe, roster, allow_all);
    if (choices.indices.empty())
    {
        return;
    }
    static constexpr std::array<std::string_view, 3> kSlotLabels = {
        "Active Slot 1 (Lead)",
        "Active Slot 2",
        "Active Slot 3",
    };
    for (std::size_t idx = 0U; idx < kSlotLabels.size(); ++idx)
    {
        const int slot = static_cast<int>(idx);
        const int cur_id = pe.read_party_slot(slot);
        std::vector<int> slot_ids = choices.indices;
        std::vector<std::string> slot_labels = choices.labels;
        if (slot > 0)
        {
            slot_ids.push_back(-1);
            slot_labels.emplace_back("Empty");
        }
        auto found = std::ranges::find(slot_ids, cur_id);
        if (found == slot_ids.end())
        {
            slot_ids.push_back(cur_id);
            slot_labels.push_back(
                cur_id < 0 ? std::string("Empty")
                           : FormatPartySwapLabel(FallbackNameForCharId(cur_id), cur_id));
            found = slot_ids.end() - 1;
        }
        const int cur_pos = static_cast<int>(found - slot_ids.begin());
        const std::string help = std::format(
            "Current: {}. Swap active party slot immediately (keeps field order and actors "
            "synchronized).",
            slot_labels[static_cast<std::size_t>(cur_pos)]);
        rows.push_back(ui::Choice(
            std::string(kSlotLabels[idx]), std::move(slot_labels), [cur_pos] { return cur_pos; },
            [&ov, pe, slot, ids = std::move(slot_ids)](int next)
            { HandlePartySlotSwapChoice(ov, pe, slot, ids, next); }, help));
    }
}

void AppendPartyEditorCharacterRows(OverlayState& ov, const runtime::PartyEditor& pe,
                                    PartyRoster roster, std::vector<ui::Row>& rows)
{
    AppendActivePartySwapRows(ov, pe, roster, rows);
    const auto found = std::ranges::find(roster.indices, ov.party_editor_char);
    const int pos =
        found == roster.indices.end() ? 0 : static_cast<int>(found - roster.indices.begin());
    const int char_idx = roster.indices[static_cast<std::size_t>(pos)];
    ov.party_editor_char = char_idx;

    runtime::CharacterSnapshot cur{};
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

}

MasterGrowthPreview FormatMasterGrowthPreview(int master_id, int current_level,
                                              int master_since_level)
{
    if (master_id < 0 || std::cmp_greater_equal(master_id, kMasterInfo.size()))
    {
        return {};
    }
    const MasterInfoSpec& info = kMasterInfo[static_cast<std::size_t>(master_id)];
    return {
        .stat_deltas =
            std::format("0-floor: HP +{} | AP +{} | PWR +{} | DEF +{} | AGL +{} | INT +{}",
                        FloorZero(info.hp), FloorZero(info.ap), FloorZero(info.pwr),
                        FloorZero(info.def), FloorZero(info.agl), FloorZero(info.intl)),
        .next_skill = FormatNextSkill(info, current_level, master_since_level),
    };
}

[[nodiscard]] bool HasPartyEditor(const OverlayState& ov) noexcept
{
    return !AssistsLocked(ov) && ov.cfg.host.game != nullptr &&
           ov.cfg.host.game->gameplay.party_editor.character_count != nullptr &&
           ov.cfg.host.game->gameplay.party_editor.read_character != nullptr;
}

void BuildPartyEditorPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    if (!HasPartyEditor(ov))
    {
        builder.Empty("Party editor unavailable", "Party editing is disabled in this mode.");
        return;
    }
    const runtime::PartyEditor& pe = ov.cfg.host.game->gameplay.party_editor;
    PartyRoster roster = ReadPartyRoster(pe);
    if (roster.indices.empty())
    {
        builder.Empty("Load or start a game first",
                      "Party member stats become editable once a game is active.");
        return;
    }
    AppendPartyEditorCharacterRows(ov, pe, std::move(roster), builder.Rows());
}

}
