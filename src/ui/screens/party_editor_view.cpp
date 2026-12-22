#include "runtime/gameplay.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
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
    return ui::Slider(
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
            return ov.cfg.settings != nullptr &&
                           (static_cast<unsigned>(ov.cfg.settings->cheats.level_lock) & bit) != 0U
                       ? 1
                       : 0;
        },
        [&ov, bit](int locked)
        {
            if (ov.cfg.settings == nullptr)
            {
                return;
            }
            const auto cur = static_cast<unsigned>(ov.cfg.settings->cheats.level_lock);
            ov.cfg.settings->cheats.level_lock =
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
        rows.push_back(PartyMasterSinceRow(pe, char_idx, cur.level));
    }
    if (pe.set_character_level != nullptr)
    {
        rows.push_back(PartyRecomputeRow(ov, pe, char_idx, cur.level));
    }
}

void AppendPartyEditorStatRows(const runtime::PartyEditor& pe, int char_idx,
                               const runtime::CharacterSnapshot& cur, std::vector<ui::Row>& rows)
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

    auto add_stat_slider = [&](const char* label, int min_v, int runtime::CharacterSnapshot::* r,
                               int runtime::CharacterEdit::* w)
    {
        rows.push_back(ui::Slider(
            label, min_v, kStatMax, 1, "",
            [pe, char_idx, r, min_v]
            {
                runtime::CharacterSnapshot s{};
                return pe.read_character(char_idx, s) ? s.*r : min_v;
            },
            [pe, char_idx, w](int val)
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
            live_help));
    };

    add_stat_slider("Base Max HP", 1, &runtime::CharacterSnapshot::base_hp,
                    &runtime::CharacterEdit::base_hp);
    add_stat_slider("Base Max AP", 0, &runtime::CharacterSnapshot::base_ap,
                    &runtime::CharacterEdit::base_ap);
    add_stat_slider("Base Power", 1, &runtime::CharacterSnapshot::base_power,
                    &runtime::CharacterEdit::base_power);
    add_stat_slider("Base Defense", 1, &runtime::CharacterSnapshot::base_defense,
                    &runtime::CharacterEdit::base_defense);
    add_stat_slider("Base Agility", 1, &runtime::CharacterSnapshot::base_agility,
                    &runtime::CharacterEdit::base_agility);
    add_stat_slider("Base Intelligence", 1, &runtime::CharacterSnapshot::base_intelligence,
                    &runtime::CharacterEdit::base_intelligence);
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

void AppendPartyEditorPartyRows(OverlayState& ov, const runtime::PartyEditor& pe,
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

void AppendPartyEditorCharacterRows(OverlayState& ov, const runtime::PartyEditor& pe,
                                    PartyRoster roster, std::vector<ui::Row>& rows)
{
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

[[nodiscard]] bool HasPartyEditor(const OverlayState& ov) noexcept
{
    return !AssistsLocked(ov) && ov.cfg.game != nullptr &&
           ov.cfg.game->gameplay.party_editor.character_count != nullptr &&
           ov.cfg.game->gameplay.party_editor.read_character != nullptr;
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
    const runtime::PartyEditor& pe = ov.cfg.game->gameplay.party_editor;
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
