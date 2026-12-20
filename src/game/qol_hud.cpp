#include "qol_hud.h"

#include "game/character.h"
#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"
#include "cheats/rewards.h"
#include "common/util.h"

#include <cstdint>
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
#include <cstdio>
#include <cstring>
#include <utility>

enum : std::uint16_t
{
    kBattleUpdateStep = 2,
    kDesertAreaId = 189,
    kDesertWaterMax = 0xF0,
    kDesertDuskClock = 0x1E0,
    kDesertCompassCount = 16,
    kDesertOasisTargetX = 22,
    kDesertOasisTargetY = 16,
    kDesertReturnOasisX = 23,
    kDesertReturnOasisY = 14,
    kBestiaryTotal = 256,
    kGeneTotal = 18,
    kItemNameBytes = 12
};

static int s_desert_compass_enabled = 0;

static const char* const kDesertCompassNames[kDesertCompassCount] = {
    "NW", "NNW", "N", "NNE", "NE", "ENE", "E", "ESE",
    "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW",
};

void Bof3QolSetDesertCompass(int enabled)
{
    s_desert_compass_enabled = enabled != 0 ? 1 : 0;
}

int Bof3QolDesertCompassEnabled(void)
{
    return s_desert_compass_enabled;
}

constexpr int kCompassDirMask = 0xF;
constexpr int kCompassHeadingOffset = 0x12;
constexpr int kCompassAngleRound = 0x80;
constexpr unsigned kTileCoordShift = 24U;
constexpr unsigned kDesertOasisClearedBit = 4U;
constexpr u8 kBoF3SpaceByte = 0xFFU;
constexpr u8 kAsciiPrintableMin = 0x20U;
constexpr u8 kAsciiPrintableMax = 0x7EU;

const char* Bof3QolCompassName(int dir_idx)
{
    return kDesertCompassNames[dir_idx & kCompassDirMask];
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
const char* Bof3QolDesertTargetHint(int tile_x, int tile_y, int oasis_cleared)
{
    const int target_x = oasis_cleared ? kDesertReturnOasisX : kDesertOasisTargetX;
    const int target_y = oasis_cleared ? kDesertReturnOasisY : kDesertOasisTargetY;
    const int dx = target_x - tile_x;
    const int dy = target_y - tile_y;
    if (dx == 0 && dy == 0)
    {
        return "HERE (Oasis)";
    }
    if (dy < 0)
    {
        if (dx > 1)
        {
            return "NE";
        }
        if (dx < -1)
        {
            return "NW";
        }
        return "N";
    }
    if (dy > 0)
    {
        if (dx > 1)
        {
            return "SE";
        }
        if (dx < -1)
        {
            return "SW";
        }
        return "S";
    }
    return dx > 0 ? "E" : "W";
}

static int PopCount32(uint32_t v)
{
    int count = 0;
    while (v != 0U)
    {
        v &= v - 1U;
        ++count;
    }
    return count;
}

static void DecodeName(const u8* src, size_t max_in, char* dst, size_t dst_cap)
{
    size_t i;
    size_t out_len = 0;
    if (dst_cap == 0)
    {
        return;
    }
    if (src == nullptr)
    {
        dst[0] = '\0';
        return;
    }
    for (i = 0; i < max_in && out_len + 1 < dst_cap; ++i)
    {
        const u8 ch = src[i];
        if (ch == 0)
        {
            break;
        }
        if (ch == kBoF3SpaceByte)
        {
            dst[out_len++] = ' ';
        }
        else if (ch >= kAsciiPrintableMin && ch <= kAsciiPrintableMax)
        {
            dst[out_len++] = (char)ch;
        }
    }
    while (out_len > 0 && dst[out_len - 1] == ' ')
    {
        --out_len;
    }
    dst[out_len] = '\0';
}

static void DecodeItemCode(uint16_t packed, char* dst, size_t dst_cap)
{
    const s32 cat = (s32)(packed >> 8);
    const s32 item_id = (s32)(packed & 0xFFU);
    if (packed == 0 || item_id == 0 || cat < ITEM_CATEGORY_ITEM || cat > ITEM_CATEGORY_VITAL)
    {
        dst[0] = '\0';
        return;
    }
    DecodeName(Item_GetRecord(cat, item_id), kItemNameBytes, dst, dst_cap);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
int Bof3QolReadBattleInspect(Bof3QolBattleInspect* out)
{
    int has_battle;
    int live_battlers;
    unsigned slot;
    if (out == nullptr)
    {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    has_battle = g_GameMode == GAME_MODE_BATTLE && g_GameEntrySubstate <= kBattleUpdateStep &&
                 g_Battle.phase.mode <= BATTLE_MODE_RESULT;
    live_battlers = has_battle && g_Battle.phase.mode >= BATTLE_MODE_COMMANDS;
    if (!live_battlers || g_Battle.enemy_count == 0)
    {
        return 0;
    }
    out->in_battle = 1;
    for (slot = 0; slot < g_Battle.enemy_count && out->enemy_count < kBof3QolEnemyMax; ++slot)
    {
        const EnemyBattler* enemy = &g_BattleEnemyBattlers[slot];
        Bof3QolEnemyRow* row;
        if (!enemy->header.flags || enemy->stats.max_hp == 0)
        {
            continue;
        }
        row = &out->enemies[out->enemy_count++];
        row->alive = (enemy->hp > 0 && !(enemy->status & STATUS_KO)) ? 1 : 0;
        DecodeName(enemy->name, sizeof(enemy->name), row->name, sizeof(row->name));
        row->hp = enemy->hp;
        row->max_hp = enemy->stats.max_hp;
        row->level = enemy->level;
        row->exp = enemy->exp;
        row->zenny = enemy->zenny;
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
    return out->enemy_count > 0 ? 1 : 0;
}

int Bof3QolReadFieldTelemetry(Bof3QolFieldTelemetry* out)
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
    out->in_desert = g_GameArea.area_id == kDesertAreaId ? 1 : 0;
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
    out->desert_tile_x = (int)(g_AreaCamera.scroll_x.fixed >> kTileCoordShift);
    out->desert_tile_y = (int)(g_AreaCamera.scroll_y.fixed >> kTileCoordShift);
    out->desert_oasis_cleared = (g_SaveData.scene_flag_rows[SCENARIO_DESERT_OF_DEATH][0] &
                                 (1U << kDesertOasisClearedBit)) != 0U
                                    ? 1
                                    : 0;
    out->chests_opened = (int)g_SaveData.chests_opened;
    out->search_spots_found = (int)g_SaveData.search_spots_found;
    return 1;
}

int Bof3QolReadCompletion(Bof3QolCompletion* out)
{
    unsigned i;
    if (out == nullptr)
    {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->bestiary_total = kBestiaryTotal;
    out->genes_total = kGeneTotal;
    out->masters_total = MASTER_COUNT;
    out->fish_total = FISHING_RECORD_COUNT;
    for (i = 0; i < BESTIARY_FLAG_WORDS; ++i)
    {
        out->bestiary_seen += PopCount32(g_SaveData.encountered_enemies[i]);
        out->skills_learned += PopCount32(g_SaveData.learned_abilities[i]);
    }
    out->genes_found = PopCount32(g_SaveData.found_genes & ((1U << kGeneTotal) - 1U));
    for (i = 0; i < MASTER_FLAG_BYTES; ++i)
    {
        out->masters_met += PopCount32(g_SaveData.masters_met[i]);
    }
    out->masters_met = std::min(out->masters_met, MASTER_COUNT);
    for (i = 0; i < FISHING_RECORD_COUNT; ++i)
    {
        if (g_SaveData.fish_best_catch[i] != 0)
        {
            out->fish_caught++;
        }
    }
    out->chests_opened = (int)g_SaveData.chests_opened;
    out->search_spots_found = (int)g_SaveData.search_spots_found;
    out->battle_count = (int)g_SaveData.battle_count;
    return 1;
}

static uint8_t s_master_lessons[MASTER_COUNT][MASTER_SKILL_COUNT][2];
static int s_master_lessons_ready;
static uint32_t s_master_alerted[CHAR_INDEX_COUNT][ARRAY_COUNT(g_SaveData.learned_abilities)];

int Bof3QolSetMasterLessons(const uint8_t* rows, size_t size)
{
    s_master_lessons_ready = rows != nullptr && size == sizeof(s_master_lessons);
    if (s_master_lessons_ready)
    {
        memcpy(s_master_lessons, rows, sizeof(s_master_lessons));
    }
    memset(s_master_alerted, 0, sizeof(s_master_alerted));
    return s_master_lessons_ready;
}

static int TeachesSkills(u8 master)
{
    return master < MASTER_COUNT && master != MASTER_BAIS && master != MASTER_LANG &&
           master != MASTER_LEE && master != MASTER_WYNN;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
int Bof3QolPollMasterAlert(Bof3QolMasterAlert* out)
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
        if (index >= CHAR_INDEX_COUNT)
        {
            continue;
        }
        const Character* chr = &g_SaveData.characters[index];
        if (!TeachesSkills(chr->master_id))
        {
            continue;
        }
        const u8 diff = (u8)(chr->level - chr->master_level);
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
            out->master[0] = 0;
            DecodeName(chr->name, sizeof(chr->name), out->character, sizeof(out->character));
            return 1;
        }
    }
    return 0;
}

void Bof3QolResetTelemetry(void)
{
    memset(s_master_alerted, 0, sizeof(s_master_alerted));
    s_desert_compass_enabled = 0;
}

/* The info panel: each enemy's HP, steal and drop in battle; encounter danger and desert water on
 * the field. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
int Bof3QolFormatPanel(char lines[kBof3QolPanelLines][kBof3QolPanelLineBytes])
{
    Bof3QolBattleInspect battle;
    Bof3QolFieldTelemetry field;
    int count = 0;
    if (Bof3QolReadBattleInspect(&battle))
    {
        for (int i = 0; i < battle.enemy_count && count < kBof3QolPanelLines; ++i)
        {
            const Bof3QolEnemyRow* e = &battle.enemies[i];
            snprintf(lines[count++], kBof3QolPanelLineBytes, "%s %d/%d  Steal %s  Drop %s", e->name,
                     e->hp, e->max_hp, e->has_steal ? e->steal_item : "-",
                     e->has_drop ? e->drop_item : "-");
        }
        return count;
    }
    if (!Bof3QolReadFieldTelemetry(&field))
    {
        return 0;
    }
    snprintf(lines[count++], kBof3QolPanelLineBytes, "Encounter %d/%d", field.encounter_steps,
             field.encounter_threshold);
    if (field.in_desert)
    {
        snprintf(lines[count++], kBof3QolPanelLineBytes, "Water %d/%d  Day %d %s",
                 field.desert_water, field.desert_water_max, field.desert_days + 1,
                 field.desert_night ? "night" : "day");
        if (s_desert_compass_enabled && count + 1 < kBof3QolPanelLines)
        {
            snprintf(lines[count++], kBof3QolPanelLineBytes, "Compass: %s  Go %s  (%d,%d)",
                     Bof3QolCompassName(field.desert_heading_idx),
                     Bof3QolDesertTargetHint(field.desert_tile_x, field.desert_tile_y,
                                             field.desert_oasis_cleared),
                     field.desert_tile_x, field.desert_tile_y);
            snprintf(lines[count++], kBof3QolPanelLineBytes,
                     "Route: N (red star gone) -> E 2 nights -> N (Oasis)");
        }
    }
    return count;
}
