#include "games/bof3/qol/hud.h"

#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"
#include "common/util.h"
#include "games/bof3/cheats/rewards.h"
#include "games/bof3/mods/record_name.h"

#include <cstdint>
#include <optional>
extern "C"
{
#include "game/records.h"

#include "area/fishing.h"
#include "engine/party/item/item.h"
#include "match/bss_aliases.h"
#include "scenario/flags.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "sys/sched.h"
}
#include "menu/save_data.h"
#include "slus/data.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <utility>

namespace
{

enum : std::uint16_t
{
    kBattleUpdateStep = 2,
    kDesertAreaID = 189,
    kDesertWaterMax = 0xF0,
    kDesertDuskClock = 0x1E0,
    kDesertCompassCount = 16,
    kDesertOasisTargetX = 22,
    kDesertOasisTargetY = 16,
    kDesertReturnOasisX = 23,
    kDesertReturnOasisY = 14,
    kItemNameBytes = 12
};

constexpr int kCompassDirMask = 0xF;
constexpr int kCompassHeadingOffset = 0x12;
constexpr int kCompassAngleRound = 0x80;
constexpr unsigned kTileCoordShift = 24U;
constexpr unsigned kDesertOasisClearedBit = 4U;

constexpr std::array<const char*, kDesertCompassCount> kDesertCompassNames = {
    "NW", "NNW", "N", "NNE", "NE", "ENE", "E", "ESE",
    "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW",
};

constexpr std::array<std::array<const char*, 3>, 3> kTargetDirectionNames = {{
    {{"NW", "N", "NE"}},
    {{"W", "HERE (Oasis)", "E"}},
    {{"SW", "S", "SE"}},
}};

int s_desert_compass_enabled = 0;
uint8_t s_master_lessons[MASTER_COUNT][MASTER_SKILL_COUNT][2];
int s_master_lessons_ready = 0;
uint32_t s_master_alerted[CHAR_INDEX_COUNT][ARRAY_COUNT(g_SaveData.learned_abilities)];

int DirectionBucket(int delta) noexcept
{
    if (delta < -1)
    {
        return 0;
    }
    return delta > 1 ? 2 : 1;
}

void DecodeItemCode(uint16_t packed, char* dst, size_t dst_cap)
{
    const auto cat = static_cast<s32>(packed >> 8U);
    const auto item_id = static_cast<s32>(packed & 0xFFU);
    if (packed == 0 || item_id == 0 || cat < ITEM_CATEGORY_ITEM || cat > ITEM_CATEGORY_VITAL)
    {
        dst[0] = '\0';
        return;
    }
    bof3::DecodeRecordName(Item_GetRecord(cat, item_id), kItemNameBytes, dst, dst_cap);
}

constexpr u16 kPartyUnableStatusMask = 0x4944U;
constexpr u16 kEnemyUnableStatusMask =
    STATUS_PARALYZED | STATUS_SLEEPING | STATUS_PETRIFIED | STATUS_KO;

bool CanPartyMemberAct(const PartyMember& member) noexcept
{
    if ((member.header.flags & 1U) == 0U || member.character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    if (member.chr.hp == 0 || HAS_STATUS(member, kPartyUnableStatusMask))
    {
        return false;
    }
    if (g_Battle.action_lock != 0U &&
        (member.u.turn.action_flags.value & BATTLER_ACTION_SUPPRESSION_EXEMPT) == 0U)
    {
        return false;
    }
    return g_Battle.outcome.surprise != 2U && g_Battle.outcome.surprise != 3U;
}

std::optional<int> ReadPartyLeadAgility(bool& any_preemptive_flagged)
{
    any_preemptive_flagged = false;
    std::optional<int> best;
    for (int slot = 0;
         std::cmp_less(slot, g_Game.party_size) && std::cmp_less(slot, ARRAY_COUNT(g_Game.members));
         ++slot)
    {
        const PartyMember& member = g_Game.members[slot];
        if (!CanPartyMemberAct(member))
        {
            continue;
        }
        if ((member.u.turn.action_flags.value & BATTLER_ACTION_PREEMPTIVE_TURN) != 0U)
        {
            any_preemptive_flagged = true;
        }
        const int agl = static_cast<int>(member.chr.stats.agility);
        best = best.has_value() ? std::max(*best, agl) : agl;
    }
    return best;
}

void FormatEnemyElemTag(const u8 resistances[RES_INDEX_COUNT], char* dst, size_t dst_cap)
{
    constexpr int kElemCount = 6;
    constexpr std::array<const char*, kElemCount> kElemNames = {"Fire",  "Frost", "Elec",
                                                                "Earth", "Wind",  "Holy"};
    constexpr int kWeakThreshold = 5;
    constexpr int kResistThreshold = 7;
    int weak_idx = -1;
    int weak_val = kWeakThreshold;
    int res_idx = -1;
    int res_val = kResistThreshold - 1;
    for (int i = 0; i < kElemCount; ++i)
    {
        const int v = static_cast<int>(resistances[i]);
        if (v < weak_val)
        {
            weak_val = v;
            weak_idx = i;
        }
        if (v > res_val)
        {
            res_val = v;
            res_idx = i;
        }
    }
    if (weak_idx >= 0)
    {
        snprintf(dst, dst_cap, "Wk:%s", kElemNames[static_cast<std::size_t>(weak_idx)]);
    }
    else if (res_idx >= 0)
    {
        snprintf(dst, dst_cap, "Rs:%s", kElemNames[static_cast<std::size_t>(res_idx)]);
    }
    else
    {
        dst[0] = '\0';
    }
}

void PopulateEnemyRow(const EnemyBattler* enemy, QolEnemyRow* row)
{
    row->alive = (enemy->hp > 0 && !(enemy->status & STATUS_KO)) ? 1 : 0;
    bof3::DecodeRecordName(enemy->name, sizeof(enemy->name), row->name, sizeof(row->name));
    row->hp = enemy->hp;
    row->max_hp = enemy->stats.max_hp;
    row->level = enemy->level;
    row->exp = enemy->exp;
    row->zenny = enemy->zenny;
    row->agility = enemy->stats.agility;
    FormatEnemyElemTag(enemy->stats.resistances, row->elem_tag, sizeof(row->elem_tag));
    if (enemy->drops[0].item != 0 && enemy->drops[0].rate != 0)
    {
        row->has_steal = 1;
        DecodeItemCode(enemy->drops[0].item, row->steal_item, sizeof(row->steal_item));
    }
    if (enemy->drops[1].item != 0 && enemy->drops[1].rate != 0)
    {
        row->has_drop = 1;
        DecodeItemCode(enemy->drops[1].item, row->drop_item, sizeof(row->drop_item));
    }
}

bool IsBattleInspectReady() noexcept
{
    const bool has_battle = g_GameMode == GAME_MODE_BATTLE &&
                            g_GameEntrySubstate <= kBattleUpdateStep &&
                            g_Battle.phase.mode <= BATTLE_MODE_RESULT;
    return has_battle && g_Battle.phase.mode >= BATTLE_MODE_COMMANDS && g_Battle.enemy_count != 0;
}

struct EnemyAgilitySummary
{
    int able_count = 0;
    int avg_agility = 0;
    int max_agility = 0;
};

EnemyAgilitySummary PopulateBattleEnemies(QolBattleInspect* out)
{
    int total_agl = 0;
    int able_count = 0;
    int max_agl = 0;
    for (unsigned slot = 0; slot < ARRAY_COUNT(g_BattleEnemyBattlers); ++slot)
    {
        const EnemyBattler* enemy = &g_BattleEnemyBattlers[slot];
        const bool able =
            (enemy->header.flags & 1U) != 0U && (enemy->status & kEnemyUnableStatusMask) == 0U;
        if (able)
        {
            const int agl = static_cast<int>(enemy->stats.agility);
            total_agl += agl;
            max_agl = std::max(max_agl, agl);
            ++able_count;
        }
        if (slot < g_Battle.enemy_count && out->enemy_count < kQolEnemyMax &&
            enemy->header.flags != 0U && enemy->stats.max_hp != 0)
        {
            QolEnemyRow* row = &out->enemies[out->enemy_count++];
            PopulateEnemyRow(enemy, row);
        }
    }
    return EnemyAgilitySummary{
        .able_count = able_count,
        .avg_agility = able_count > 0 ? (total_agl / able_count) : 0,
        .max_agility = max_agl,
    };
}

int TeachesSkills(u8 master) noexcept
{
    return master < MASTER_COUNT && master != MASTER_BAIS && master != MASTER_LANG &&
           master != MASTER_LEE && master != MASTER_WYNN;
}

bool PollCharacterMasterAlert(u8 index, QolMasterAlert* out)
{
    const Character* chr = &g_SaveData.characters[index];
    if (!TeachesSkills(chr->master_id) || chr->level < chr->master_level)
    {
        return false;
    }
    const auto diff = static_cast<u8>(chr->level - chr->master_level);
    for (int i = 0; i < MASTER_SKILL_COUNT; ++i)
    {
        const u8 ability = s_master_lessons[chr->master_id][i][1];
        if (ability == 0U || ability == BYTE_MASK ||
            diff < Rewards_MasterLevels(s_master_lessons[chr->master_id][i][0]) ||
            BIT_ARRAY_TEST(g_SaveData.learned_abilities, ability) ||
            BIT_ARRAY_TEST(s_master_alerted[index], ability))
        {
            continue;
        }
        BIT_ARRAY_SET(s_master_alerted[index], ability);
        out->master[0] = '\0';
        bof3::DecodeRecordName(chr->name, sizeof(chr->name), out->character,
                               sizeof(out->character));
        return true;
    }
    return false;
}

int FormatBattlePanelLines(const QolBattleInspect* battle,
                           char lines[kQolPanelLines][kQolPanelLineBytes])
{
    int count = 0;
    for (int i = 0; i < battle->enemy_count && count < kQolPanelLines; ++i)
    {
        const QolEnemyRow* e = &battle->enemies[i];
        const char* ex_tag = (e->alive && battle->ex_turn_active) ? " [EX]" : "";
        const char* steal = e->has_steal ? e->steal_item : "-";
        const char* drop = e->has_drop ? e->drop_item : "-";
        if (e->elem_tag[0] != '\0')
        {
            snprintf(lines[count++], kQolPanelLineBytes, "%s %d/%d%s %s  S:%s D:%s", e->name, e->hp,
                     e->max_hp, ex_tag, e->elem_tag, steal, drop);
        }
        else
        {
            snprintf(lines[count++], kQolPanelLineBytes, "%s %d/%d%s  Steal %s  Drop %s", e->name,
                     e->hp, e->max_hp, ex_tag, steal, drop);
        }
    }
    return count;
}

int FormatDesertLines(const QolFieldTelemetry& field,
                      char lines[kQolPanelLines][kQolPanelLineBytes], int count)
{
    snprintf(lines[count++], kQolPanelLineBytes, "Water %d/%d  Day %d %s", field.desert_water,
             field.desert_water_max, field.desert_days + 1, field.desert_night ? "night" : "day");
    if (s_desert_compass_enabled && count + 1 < kQolPanelLines)
    {
        snprintf(lines[count++], kQolPanelLineBytes, "Compass: %s  Go %s  (%d,%d)",
                 QolCompassName(field.desert_heading_idx),
                 QolDesertTargetHint(field.desert_tile_x, field.desert_tile_y,
                                     field.desert_oasis_cleared),
                 field.desert_tile_x, field.desert_tile_y);
        snprintf(lines[count++], kQolPanelLineBytes,
                 "Route: N (red star gone) -> E 2 nights -> N (Oasis)");
    }
    return count;
}

} // namespace

void QolSetDesertCompass(int enabled)
{
    s_desert_compass_enabled = enabled != 0 ? 1 : 0;
}

const char* QolCompassName(int dir_idx)
{
    return kDesertCompassNames[static_cast<std::size_t>(dir_idx & kCompassDirMask)];
}

const char* QolDesertTargetHint(int tile_x, int tile_y, int oasis_cleared)
{
    const int target_x = oasis_cleared ? kDesertReturnOasisX : kDesertOasisTargetX;
    const int target_y = oasis_cleared ? kDesertReturnOasisY : kDesertOasisTargetY;
    const int dx = target_x - tile_x;
    const int dy = target_y - tile_y;
    if (dx == 0 && dy == 0)
    {
        return "HERE (Oasis)";
    }
    int row = 1;
    if (dy < 0)
    {
        row = 0;
    }
    else if (dy > 0)
    {
        row = 2;
    }
    int col = DirectionBucket(dx);
    if (row == 1)
    {
        col = dx > 0 ? 2 : 0;
    }
    return kTargetDirectionNames[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
}

int QolReadBattleInspect(QolBattleInspect* out)
{
    if (out == nullptr)
    {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!IsBattleInspectReady())
    {
        return 0;
    }
    out->in_battle = 1;
    out->dragon_trial_baseline = Rewards_GetBaselineWorldTier();
    out->dragon_trial_effective = Rewards_GetEffectiveWorldTier();
    out->director_phase = Rewards_GetDirectorPhase();
    out->director_stomp_streak = Rewards_GetDirectorStompStreak();
    out->director_struggle_streak = Rewards_GetDirectorStruggleStreak();
    out->director_cooldown = Rewards_GetDirectorCooldown();
    bool any_preemptive_flagged = false;
    const std::optional<int> party_lead = ReadPartyLeadAgility(any_preemptive_flagged);
    out->party_lead_agility = party_lead.value_or(0);
    const EnemyAgilitySummary enemy_agl = PopulateBattleEnemies(out);
    // Match retail Battle_FlagPreemptiveTurns / Battle_IsPartyAgilityHigh:
    // live party agility >= 2 * floor(enemy_avg) AND >= enemy_max (or already flagged),
    // requiring at least one eligible acting party member when relying on the agility threshold.
    if (any_preemptive_flagged ||
        (party_lead.has_value() && enemy_agl.able_count > 0 &&
         *party_lead >= (enemy_agl.avg_agility * 2) && *party_lead >= enemy_agl.max_agility))
    {
        out->ex_turn_active = 1;
    }
    return out->enemy_count > 0 ? 1 : 0;
}

int QolReadFieldTelemetry(QolFieldTelemetry* out)
{
    if (out == nullptr)
    {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (g_GameMode != GAME_MODE_FIELD)
    {
        return 0;
    }
    out->in_field = 1;
    out->area_id = g_GameArea.area_id;
    out->encounter_steps = g_EncounterSteps > 0 ? g_EncounterSteps : 0;
    out->encounter_threshold = g_EncounterStepThreshold;
    out->in_desert = g_GameArea.area_id == kDesertAreaID ? 1 : 0;
    out->desert_water = g_SaveData.desert.reserve;
    out->desert_water_max = kDesertWaterMax;
    out->desert_clock = g_SaveData.desert.clock;
    out->desert_days = g_SaveData.desert.days;
    out->desert_night = g_SaveData.desert.clock >= kDesertDuskClock ? 1 : 0;
    out->desert_heading_idx =
        (kCompassHeadingOffset -
         ((((int)(u16)g_AreaCamera.angle.vz + kCompassAngleRound) >> BYTE_WIDTH) &
          kCompassDirMask)) &
        kCompassDirMask;
    out->desert_tile_x = static_cast<int>(g_AreaCamera.scroll_x.fixed >> kTileCoordShift);
    out->desert_tile_y = static_cast<int>(g_AreaCamera.scroll_y.fixed >> kTileCoordShift);
    out->desert_oasis_cleared = (g_SaveData.scene_flag_rows[SCENARIO_DESERT_OF_DEATH][0] &
                                 (1U << kDesertOasisClearedBit)) != 0U
                                    ? 1
                                    : 0;
    out->chests_opened = static_cast<int>(g_SaveData.chests_opened);
    out->search_spots_found = static_cast<int>(g_SaveData.search_spots_found);
    return 1;
}

int QolSetMasterLessons(const uint8_t* rows, size_t size)
{
    s_master_lessons_ready = (rows != nullptr && size == sizeof(s_master_lessons)) ? 1 : 0;
    if (s_master_lessons_ready != 0)
    {
        memcpy(s_master_lessons, rows, sizeof(s_master_lessons));
    }
    memset(s_master_alerted, 0, sizeof(s_master_alerted));
    return s_master_lessons_ready;
}

int QolPollMasterAlert(QolMasterAlert* out)
{
    if (!s_master_lessons_ready || out == nullptr)
    {
        return 0;
    }
    for (int slot = 0;
         std::cmp_less(slot, g_Game.party_size) && std::cmp_less(slot, ARRAY_COUNT(g_Game.members));
         ++slot)
    {
        const u8 index = g_Game.members[slot].character_index;
        if (index < CHAR_INDEX_COUNT && PollCharacterMasterAlert(index, out))
        {
            return 1;
        }
    }
    return 0;
}

void QolResetTelemetry(void)
{
    memset(s_master_alerted, 0, sizeof(s_master_alerted));
}

int QolFormatPanel(char lines[kQolPanelLines][kQolPanelLineBytes])
{
    QolBattleInspect battle{};
    if (QolReadBattleInspect(&battle))
    {
        return FormatBattlePanelLines(&battle, lines);
    }
    QolFieldTelemetry field{};
    if (!QolReadFieldTelemetry(&field))
    {
        return 0;
    }
    int count = 0;
    snprintf(lines[count++], kQolPanelLineBytes, "Encounter %d/%d", field.encounter_steps,
             field.encounter_threshold);
    if (field.in_desert)
    {
        count = FormatDesertLines(field, lines, count);
    }
    return count;
}
