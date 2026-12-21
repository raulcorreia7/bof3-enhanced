#include "mod_records.h"

#include "game/cheats/rewards.h"

#include "data_tables.h"
#include "features/mods/v1/records.h"

#include <cstdint>

extern "C"
{
#include "game/ability.h"
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/gene.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "area/area.h"
#include "area/fishing.h"
#include "battle/functions.h"
#include "battle/records.h"
#include "common/geometry.h"
#include "common/util.h"
#include "engine/area/encounter/encounter.h"
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/inventory.h"
#include "menu/save_data.h"
#include "scenario/flags.h"
#include "scenario/state.h"
#include "slus/data.h"
#include "slus/sound.h"
#include "sys/actor.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "sys/sched.h"
}

#include <cstring>
#include <utility>

#define FIELD(key, member, low, high)                                                              \
    do                                                                                             \
    {                                                                                              \
        static_assert(sizeof(member) <= sizeof(uint32_t), "record fields must be scalar");         \
        if (out->count < MOD_MAX_FIELDS)                                                           \
            out->fields[out->count++] = (ModField){key, &(member), low, high, sizeof(member)};     \
    } while (0)
#define READ(key, member) FIELD(key, member, 1, 0)
#define BYTE(key, member) FIELD(key, member, 0, UINT8_MAX)
#define WORD(key, member) FIELD(key, member, 0, UINT16_MAX)

constexpr unsigned kHalfWordBits = 16U;
constexpr int kEncounterFormationCount = 8;
constexpr int kMaxWarpDirection = 7;
constexpr int kSectionSoundCount = 24;

enum : std::uint8_t
{
    kVictoryKnockedOut = 0,
    kVictoryInjured = 1,
    kVictoryRound = 2,
    kVictoryBattleCount = 3,
    kVictoryEnemyCount = 4,
    kVictoryPartyCount = 5,
};

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void StatsView(ModRecord* out, Stats* stats)
{
    WORD("max_hp", stats->max_hp);
    WORD("max_ap", stats->max_ap);
    WORD("power", stats->power);
    WORD("defense", stats->defense);
    WORD("agility", stats->agility);
    WORD("intelligence", stats->intelligence);
    BYTE("willpower", stats->willpower);
    BYTE("critical", stats->critical_chance);
    BYTE("reprisal", stats->reprisal_chance);
    BYTE("evasion", stats->evasion);
    BYTE("accuracy", stats->accuracy);
    BYTE("fire", stats->resistances[RES_INDEX_FIRE]);
    BYTE("frost", stats->resistances[RES_INDEX_FROST]);
    BYTE("electric", stats->resistances[RES_INDEX_ELECTRIC]);
    BYTE("earth", stats->resistances[RES_INDEX_EARTH]);
    BYTE("wind", stats->resistances[RES_INDEX_WIND]);
    BYTE("holy", stats->resistances[RES_INDEX_HOLY]);
    BYTE("psionic", stats->resistances[RES_INDEX_PSIONIC]);
    BYTE("ailment", stats->resistances[RES_INDEX_STATUS]);
    BYTE("death", stats->resistances[RES_INDEX_DEATH]);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void CharacterView(ModRecord* out, Character* member)
{
    READ("id", member->character_id);
    FIELD("level", member->level, 1, 99);
    FIELD("exp", member->exp, 0, 9999999);
    WORD("hp", member->hp);
    WORD("ap", member->ap);
    WORD("status", member->status);
    BYTE("party_flags", member->party_flags);
    FIELD("weapon", member->equip.weapon, 0, WEAPON_COUNT - 1);
    FIELD("armor", member->equip.armor, 0, ARMOR_COUNT - 1);
    FIELD("helmet", member->equip.helmet, 0, ARMOR_COUNT - 1);
    FIELD("shield", member->equip.shield, 0, ARMOR_COUNT - 1);
    FIELD("accessory1", member->equip.accessories[0], 0, ACCESSORY_COUNT - 1);
    FIELD("accessory2", member->equip.accessories[1], 0, ACCESSORY_COUNT - 1);
    FIELD("master", member->master_id, 0, MASTER_COUNT - 1);
    FIELD("master_level", member->master_level, 0, 99);
    FIELD("fatigue", member->fatigue, 0, CHARACTER_FATIGUE_MAX);
    WORD("base_hp", member->base.max_hp);
    WORD("base_ap", member->base.max_ap);
    WORD("base_power", member->base.power);
    WORD("base_defense", member->base.defense);
    WORD("base_agility", member->base.agility);
    WORD("base_intelligence", member->base.intelligence);
    StatsView(out, &member->stats);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void EnemyView(ModRecord* out, EnemyBattler* enemy)
{
    READ("id", enemy->enemy_id.value);
    WORD("hp", enemy->hp);
    WORD("ap", enemy->ap);
    WORD("level", enemy->level);
    WORD("status", enemy->status);
    WORD("exp", enemy->exp);
    WORD("zenny", enemy->zenny);
    READ("ai", enemy->choice_ai);
    READ("steal", enemy->drops[0].item);
    READ("drop", enemy->drops[1].item);
    FIELD("steal_rate", enemy->drops[0].rate, 0, 7);
    FIELD("drop_rate", enemy->drops[1].rate, 0, 7);
    StatsView(out, &enemy->stats);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void BattleView(ModRecord* out)
{
    READ("mode", g_GameMode);
    READ("turn", g_Battle.round);
    READ("formation", g_Battle.encounter);
    READ("boss", g_Battle.boss_flags);
    READ("acting", g_Battle.active_battler);
    READ("action_type", g_Battle.action_type);
    READ("action_id", g_Battle.action_id);
    READ("target", g_Battle.target_selector);
    READ("enemy_count", g_Battle.enemy_count);
    READ("party_count", g_Battle.party_count);
    READ("battle_count", g_SaveData.battle_count);
    READ("turn_count", g_Battle.turn_count);
    READ("turn_cursor", g_Battle.turn_cursor);
}

static void PositionView(ModRecord* out, WorldPos& pos, std::uint8_t& facing,
                         int last_x = UINT16_MAX, int last_y = UINT16_MAX)
{
    FIELD("x", pos.x.part.integer, 0, last_x);
    FIELD("y", pos.y.part.integer, 0, last_y);
    FIELD("z", pos.z.part.integer, INT16_MIN, INT16_MAX);
    FIELD("facing", facing, 0, kMaxWarpDirection);
}

static void ActorView(ModRecord* out, Actor* actor)
{
    READ("flags", actor->header.flags);
    PositionView(out, actor->pos, actor->direction);
}

static bool IdleField()
{
    return g_GameMode == GAME_MODE_FIELD && g_GameRequest == GAME_REQUEST_IDLE;
}

// Field movement and battle setup use the party leader. The adjacent script
// actors are independent, and battle reuses the same PartyMember storage.
static void LeaderView(ModRecord* out)
{
    auto& leader = g_Game.members[0];
    READ("flags", leader.header.flags);
    const auto start = out->count;
    const auto* map =
        IdleField() && !(g_Game.walk_flags & AREA_WALK_TRANSITION) ? &g_AreaMapBundle : nullptr;
    // Integer writes preserve the fraction, so a partial step needs its far cell too.
    const int last_x = map ? map->width - 1 - (leader.pos.x.part.fraction != 0) : -1;
    const int last_y = map ? map->height - 1 - (leader.pos.y.part.fraction != 0) : -1;
    PositionView(out, leader.pos, leader.facing, last_x, last_y);
    if (!map)
    {
        // An empty range is read-only. Keep the signed Z decoding intact.
        for (auto i = start; i < out->count; ++i)
        {
            auto& field = out->fields[i];
            field.maximum = field.minimum - 1;
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void AreaView(ModRecord* out)
{
    READ("area", g_GameArea.area_id);
    READ("previous", g_GameArea.last_area_id);
    READ("mode", g_GameMode);
    READ("request", g_GameRequest);
    READ("scenario", g_ScenarioState.scenario_id);
    READ("step", g_ScenarioState.step);
    READ("controls", g_Game.flags);
    READ("walk_flags", g_Game.walk_flags);
    READ("bgm", g_SaveData.snd_bgm_id);
    FIELD("muted", g_SaveData.bgm_muted, 0, 1);
    FIELD("steps", g_EncounterSteps, 0, INT16_MAX);
    BYTE("water", g_SaveData.desert.reserve);
    LeaderView(out);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void StockView(ModRecord* out, ShopStock* stock)
{
    static const char* const s_types[] = {"category1", "category2",  "category3", "category4",
                                          "category5", "category6",  "category7", "category8",
                                          "category9", "category10", "category11"};
    static const char* const s_items[] = {"item1", "item2", "item3", "item4",  "item5", "item6",
                                          "item7", "item8", "item9", "item10", "item11"};
    FIELD("count", stock->item_count, 0, SHOP_STOCK_MAX);
    for (int i = 0; i < SHOP_STOCK_MAX; ++i)
    {
        FIELD(s_types[i], stock->slots[i].item_type, 0, ITEM_CATEGORY_VITAL);
        BYTE(s_items[i], stock->slots[i].item_index);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
static int TableView(ModRecord* out, const char* name, int index)
{
    static const struct
    {
        const char* name;
        uint16_t id;
    } s_tables[] = {{"items", HOOK_ROW_ITEMS},          {"weapons", HOOK_ROW_WEAPONS},
                    {"armor", HOOK_ROW_ARMORS},         {"accessories", HOOK_ROW_ACCESSORIES},
                    {"spells", HOOK_ROW_ABILITIES},     {"shops", HOOK_ROW_SHOP_STOCKS},
                    {"growth", HOOK_ROW_LEVEL_GROWTHS}, {"vital_items", HOOK_ROW_VITAL_ITEMS}};

    const DataTable* table = nullptr;
    for (auto i : s_tables)
    {
        if (strcmp(name, i.name) == 0)
        {
            table = DataTables_Find(i.id);
            break;
        }
    }
    if (!table || !table->base || std::cmp_greater_equal(index, table->count))
    {
        return 0;
    }
    out->row = (uint8_t*)table->base +
               static_cast<std::size_t>(table->size) * static_cast<std::size_t>(index);
    out->size = table->size;
    out->valid = table->valid;
    switch (table->row)
    {
    case HOOK_ROW_ITEMS:
    {
        auto* row = static_cast<Item*>(out->row);
        WORD("price", row->price);
        BYTE("flags", row->flags);
        READ("description", row->description);
        break;
    }
    case HOOK_ROW_WEAPONS:
    {
        auto* row = static_cast<Weapon*>(out->row);
        WORD("price", row->price);
        BYTE("weight", row->weight);
        BYTE("power", row->power);
        BYTE("element", row->element);
        BYTE("equipability", row->header.equipability);
        BYTE("flags", row->header.flags);
        break;
    }
    case HOOK_ROW_ARMORS:
    {
        auto* row = static_cast<Armor*>(out->row);
        WORD("price", row->price);
        BYTE("weight", row->weight);
        BYTE("power", row->power);
        BYTE("equipability", row->header.equipability);
        BYTE("flags", row->header.flags);
        break;
    }
    case HOOK_ROW_ACCESSORIES:
    {
        auto* row = static_cast<Accessory*>(out->row);
        WORD("price", row->price);
        BYTE("weight", row->weight);
        BYTE("equipability", row->header.equipability);
        BYTE("flags", row->header.flags);
        break;
    }
    case HOOK_ROW_ABILITIES:
    {
        auto* row = static_cast<Ability*>(out->row);
        BYTE("power", row->power);
        BYTE("cost", row->cost);
        BYTE("element", row->element);
        BYTE("targeting", row->targeting_flags);
        BYTE("flags", row->ability_flags);
        READ("description", row->description);
        break;
    }
    case HOOK_ROW_SHOP_STOCKS:
        StockView(out, static_cast<ShopStock*>(out->row));
        break;
    case HOOK_ROW_LEVEL_GROWTHS:
    {
        auto* row = static_cast<LevelGrowth*>(out->row);
        WORD("exp", row->exp);
        BYTE("hp", row->hp);
        BYTE("ap", row->ap);
        BYTE("power_defense", row->power_defense);
        BYTE("agility_intelligence", row->agility_intelligence);
        FIELD("ability", row->ability, 0, ABILITY_COUNT - 1);
        FIELD("extra_ability", row->extra_ability, 0, ABILITY_COUNT - 1);
        break;
    }
    case HOOK_ROW_VITAL_ITEMS:
        READ("description", ((VitalItem*)out->row)->description);
        break;
    default:
        break;
    }
    return out->count != 0;
}

static u8 s_lesson_levels[MASTER_COUNT][MASTER_SKILL_COUNT];

int Bof3ModLesson(int master, int skill)
{
    if (master < 0 || master >= MASTER_COUNT || skill < 0 || skill >= MASTER_SKILL_COUNT)
    {
        return 0;
    }
    return s_lesson_levels[master][skill];
}

constexpr int kEncounterBlockBytes = 0x800;
constexpr int kEncounterEnemiesOffset = 0x48;

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static int EncounterView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "enemies") == 0 &&
        index < (kEncounterBlockBytes - kEncounterEnemiesOffset) / ENEMY_STRIDE)
    {
        Enemy* row = &ENCOUNTER_ENEMIES[index];
        WORD("hp", row->hp);
        WORD("ap", row->ap);
        WORD("power", row->power);
        WORD("defense", row->defense);
        WORD("agility", row->agility);
        WORD("intelligence", row->intelligence);
        WORD("exp", row->exp);
        WORD("zenny", row->zenny);
        WORD("level", row->level);
        BYTE("status", row->status);
        READ("id", row->enemy_id.value);
    }
    else if (strcmp(name, "formations") == 0 && index < kEncounterFormationCount)
    {
        EncounterFormation* row = &ENCOUNTER_FORMATIONS[index];
        static const char* const s_slots[] = {"enemy1", "enemy2", "enemy3", "enemy4",
                                              "enemy5", "enemy6", "enemy7", "enemy8"};
        for (int i = 0; i < ENCOUNTER_ENEMY_COUNT; ++i)
        {
            READ(s_slots[i], row->enemies[i]);
        }
        BYTE("weight", row->weight);
    }
    else if (strcmp(name, "masters") == 0 && index < MASTER_COUNT)
    {
        static const char* const s_lessons[] = {"lesson1", "lesson2", "lesson3",
                                                "lesson4", "lesson5", "lesson6"};
        for (int i = 0; i < MASTER_SKILL_COUNT; ++i)
        {
            FIELD(s_lessons[i], s_lesson_levels[index][i], 0, 99);
        }
    }
    else if (strcmp(name, "genes") == 0 && index < GENE_ID_COUNT)
    {
        BYTE("cost", g_GeneAPCosts[index]);
    }
    else if (strcmp(name, "encounters") == 0 && index < BATTLE_ENC_COUNT)
    {
        BattleEncounter* row = &s_BattleEncounters[index];
        BYTE("options", row->options);
        READ("group", row->enemy_group);
        READ("boss", row->boss_slot);
    }
    return out->count != 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
static int SaveView(ModRecord* out, const char* name, int index)
{
    out->capability = "party.write";
    if (strcmp(name, "party") == 0 && index < CHAR_INDEX_COUNT)
    {
        CharacterView(out, &g_SaveData.characters[index]);
    }
    else if (strcmp(name, "skills") == 0 && index < CHAR_INDEX_COUNT * CHARACTER_ABILITY_COUNT)
    {
        AbilitySet* row = &g_SaveData.characters[index / CHARACTER_ABILITY_COUNT].abilities;
        int i = index % CHARACTER_ABILITY_COUNT;
        FIELD("skill", row->skill[i], 0, ABILITY_COUNT - 1);
        FIELD("attack", row->attack[i], 0, ABILITY_COUNT - 1);
        FIELD("assist", row->assist[i], 0, ABILITY_COUNT - 1);
        FIELD("healing", row->healing[i], 0, ABILITY_COUNT - 1);
    }
    else if (strcmp(name, "wallet") == 0 && index == 0)
    {
        out->capability = "wallet.write";
        FIELD("zenny", g_SaveData.zenny, 0, 9999999);
    }
    else if (strcmp(name, "time") == 0 && index == 0)
    {
        FIELD("hours", g_SaveData.play_clock.hours, 0, 99);
        FIELD("minutes", g_SaveData.play_clock.minutes, 0, 59);
        FIELD("seconds", g_SaveData.play_clock.seconds, 0, 59);
        FIELD("ticks", g_SaveData.play_clock.thirtieths, 0, 29);
    }
    else if (strcmp(name, "lineup") == 0 && index < PARTY_ORDER_COUNT)
    {
        READ("first", g_SaveData.party.order[index][0]);
        READ("second", g_SaveData.party.order[index][1]);
        READ("third", g_SaveData.party.order[index][2]);
    }
    else if (strcmp(name, "flags") == 0 &&
             std::cmp_less(index, sizeof(g_SaveData.scene_event_flags)))
    {
        BYTE("bits", g_SaveData.scene_event_flags[index]);
    }
    else if (strcmp(name, "chests") == 0 && std::cmp_less(index, sizeof(g_SaveData.chest_flags)))
    {
        BYTE("bits", g_SaveData.chest_flags[index]);
    }
    else if (strcmp(name, "story") == 0 && std::cmp_less(index, sizeof(g_SaveData.scene_flag_rows)))
    {
        BYTE(
            "bits",
            g_SaveData.scene_flag_rows[index / SCENE_FLAG_ROW_BYTES][index % SCENE_FLAG_ROW_BYTES]);
    }
    else if (strcmp(name, "dragon") == 0 && index == 0)
    {
        FIELD("bits", g_SaveData.found_genes, 0, (1 << GENE_ID_COUNT) - 1);
    }
    else if (strcmp(name, "master_flags") == 0 && index < MASTER_FLAG_BYTES)
    {
        BYTE("met", g_SaveData.masters_met[index]);
        BYTE("apprenticed", g_SaveData.masters_apprenticed[index]);
    }
    else if (strcmp(name, "fishing") == 0 && index < FISHING_RECORD_COUNT)
    {
        BYTE("record", g_SaveData.fish_best_catch[index]);
    }
    else if (strcmp(name, "notes") == 0 && index < ABILITY_STOCK_SLOT_COUNT)
    {
        out->capability = "inventory.write";
        FIELD("ability", g_SaveData.ability_stock[index], 0, ABILITY_COUNT - 1);
    }
    else if (strcmp(name, "fairy") == 0 && index == 0)
    {
        READ("count", g_SaveData.fairy_count);
        FIELD("culture", g_SaveData.fairy_culture, 0, 7);
        BYTE("progress", g_SaveData.fairy_job_progress);
    }
    else if (strcmp(name, "field") == 0 && index == 0)
    {
        AreaView(out);
    }
    else if (strcmp(name, "actors") == 0 && index < ACTOR_COUNT && g_GameMode == GAME_MODE_FIELD)
    {
        ActorView(out, &g_Actors[index]);
    }
    if (out->count == 0)
    {
        out->capability = nullptr;
    }
    return out->count != 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
int Bof3ModView(const char* name, int index, ModRecord* out)
{
    if (name == nullptr || out == nullptr || index < 0)
    {
        return 0;
    }
    if (TableView(out, name, index) || EncounterView(out, name, index))
    {
        return 1;
    }
    if (SaveView(out, name, index))
    {
        return 1;
    }
    out->capability = "battle.write";
    if (strcmp(name, "battle") == 0 && index == 0)
    {
        BattleView(out);
    }
    else if (g_GameMode != GAME_MODE_BATTLE)
    {
        out->capability = nullptr;
        return 0;
    }
    else if (strcmp(name, "slots") == 0 && index < BATTLE_PARTY_CHARACTERS_COUNT &&
             std::cmp_less(index, g_Battle.party_count))
    {
        CharacterView(out, &g_Game.members[index].chr);
    }
    else if (strcmp(name, "slots") == 0 && index >= BATTLE_PARTY_CHARACTERS_COUNT &&
             index < BATTLE_TURN_SLOT_COUNT &&
             index - BATTLE_PARTY_CHARACTERS_COUNT < g_Battle.enemy_count)
    {
        EnemyView(out, &g_BattleEnemyBattlers[index - BATTLE_PARTY_CHARACTERS_COUNT]);
    }
    else if (strcmp(name, "order") == 0 && index < BATTLE_TURN_SLOT_COUNT &&
             std::cmp_less(index, g_Battle.turn_count))
    {
        READ("slot", g_Battle.turn_order[index]);
    }
    if (out->count == 0)
    {
        out->capability = nullptr;
    }
    return out->count != 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
int Bof3ModInventory(int category, int item, int count)
{
    static const int s_limits[] = {ITEM_COUNT, WEAPON_COUNT, ARMOR_COUNT, ACCESSORY_COUNT,
                                   VITAL_ITEM_COUNT};
    if (category < 0 || category > ITEM_CATEGORY_VITAL || item <= 0 || item >= s_limits[category] ||
        count > ITEM_STACK_MAX)
    {
        return -1;
    }
    int vital = category == ITEM_CATEGORY_VITAL;
    if (vital && count > 1)
    {
        return -1;
    }
    int slots = vital ? INV_VITAL_ITEM_SLOTS : INV_SLOTS_PER_CATEGORY;
    u8* ids = vital ? g_SaveData.vital_item_ids : g_SaveData.inventory_ids[category];
    u8* counts = vital ? nullptr : g_SaveData.inventory_counts[category];
    int empty = -1;
    for (int i = 0; i < slots; ++i)
    {
        if (std::cmp_equal(ids[i], item))
        {
            if (count < 0)
            {
                return vital ? 1 : counts[i];
            }
            if (!count)
            {
                ids[i] = 0;
            }
            if (counts)
            {
                counts[i] = (u8)count;
            }
            return count;
        }
        if (!ids[i] && empty < 0)
        {
            empty = i;
        }
    }
    if (count <= 0)
    {
        return 0;
    }
    if (empty < 0)
    {
        return -1;
    }
    ids[empty] = (u8)item;
    if (counts)
    {
        counts[empty] = (u8)count;
    }
    return count;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static int Lineup(int a, int b, int c, int execute)
{
    int ids[] = {a, b, c};
    for (int i = 0; i < PARTY_SLOT_COUNT; ++i)
    {
        if (i > 0 && ids[i] == GAME_NONE)
        {
            continue;
        }
        if (ids[i] < 0 || ids[i] > CHAR_ID_NINA_ADULT || (i > 0 && ids[i - 1] == GAME_NONE))
        {
            return 0;
        }
        for (int j = 0; j < i; ++j)
        {
            if (g_CharSlot[ids[i]] == g_CharSlot[ids[j]])
            {
                return 0;
            }
        }
    }
    if (execute)
    {
        for (int i = 0; i < PARTY_SLOT_COUNT; ++i)
        {
            g_SaveData.party.order[0][i] = g_SaveData.party.order[1][i] = (u8)ids[i];
            if (ids[i] != GAME_NONE)
            {
                g_SaveData.characters[g_CharSlot[ids[i]]].party_flags |= PARTY_FLAG_JOINED;
            }
        }
    }
    return 1;
}

static u8 s_level_locks[CHAR_INDEX_COUNT];

void Bof3ModReset(void)
{
    memset(s_level_locks, 0, sizeof(s_level_locks));
    memset(s_lesson_levels, 0, sizeof(s_lesson_levels));
}

int Bof3ModLocked(int slot)
{
    if (slot < 0 || slot >= PARTY_SLOT_COUNT)
    {
        return 0;
    }
    int index = g_Game.members[slot].character_index;
    return index >= 0 && index < CHAR_INDEX_COUNT &&
           (s_level_locks[index] != 0 || Rewards_LevelLocked(index));
}

void Bof3ModVictory(int* values)
{
    if (values == nullptr)
    {
        return;
    }
    for (int i = 0; std::cmp_less(i, g_Battle.party_count) && i < PARTY_SLOT_COUNT; ++i)
    {
        const Character* member = &g_Game.members[i].chr;
        values[kVictoryKnockedOut] += member->stats.max_hp > 0 && member->hp == 0;
        values[kVictoryInjured] += member->hp > 0 && member->hp <= member->stats.max_hp / 2;
    }
    values[kVictoryRound] = static_cast<int>(g_Battle.round);
    values[kVictoryBattleCount] = (int)g_SaveData.battle_count;
    values[kVictoryEnemyCount] = g_Battle.enemy_count;
    values[kVictoryPartyCount] = g_Battle.party_count;
}

static void Restore(int hp, int ap)
{
    for (int i = 0; i < CHAR_INDEX_COUNT + PARTY_SLOT_COUNT; ++i)
    {
        Character* member = i < CHAR_INDEX_COUNT ? &g_SaveData.characters[i]
                                                 : &g_Game.members[i - CHAR_INDEX_COUNT].chr;
        int max_hp = member->stats.max_hp;
        int max_ap = member->stats.max_ap;
        int next_hp = member->hp + (max_hp * hp / PERCENT_FULL);
        int next_ap = member->ap + (max_ap * ap / PERCENT_FULL);
        member->hp = (u16)(next_hp < max_hp ? next_hp : max_hp);
        member->ap = (u16)(next_ap < max_ap ? next_ap : max_ap);
    }
}

using ModCommandFn = int (*)(int a, int b, int c, int d, int execute);

static int CmdMode(int a, int b, int c, int d, int execute)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)execute;
    return g_GameMode;
}

static int CmdLock(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    if (a < 0 || a >= CHAR_INDEX_COUNT)
    {
        return 0;
    }
    if (execute)
    {
        s_level_locks[a] = (u8)(b != 0);
        Rewards_SetLevelLocked(a, b != 0);
    }
    return s_level_locks[a] != 0 || Rewards_LevelLocked(a);
}

static int CmdRestore(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    if (a < 0 || a > PERCENT_FULL || b < 0 || b > PERCENT_FULL)
    {
        return 0;
    }
    if (execute)
    {
        Restore(a, b);
    }
    return 1;
}

static int CmdFlag(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    if (a < 0 || a >= (int)sizeof(g_SaveData.scene_event_flags) * BYTE_WIDTH)
    {
        return 0;
    }
    if (execute)
    {
        u8* value = &g_SaveData.scene_event_flags[a / BYTE_WIDTH];
        u8 mask = (u8)(1u << (a % BYTE_WIDTH));
        *value = b ? *value | mask : *value & ~mask;
    }
    return 1;
}

static int CmdRecalculate(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    if (a < 0 || a >= CHAR_INDEX_COUNT)
    {
        return 0;
    }
    if (execute)
    {
        Char_RebuildStats(&g_SaveData.characters[a]);
    }
    return 1;
}

static int CmdLineup(int a, int b, int c, int d, int execute)
{
    (void)d;
    return Lineup(a, b, c, execute);
}

static int CmdSfx(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    if (a < 0 || a >= kSectionSoundCount)
    {
        return 0;
    }
    if (execute)
    {
        SND_PlaySectionSE((u16)a);
    }
    return 1;
}

static int CmdSwapTurns(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    if (g_GameMode != GAME_MODE_BATTLE || a < 0 || a >= BATTLE_TURN_SLOT_COUNT || b < 0 ||
        b >= BATTLE_TURN_SLOT_COUNT || std::cmp_greater_equal(a, g_Battle.turn_count) ||
        std::cmp_greater_equal(b, g_Battle.turn_count))
    {
        return 0;
    }
    if (execute)
    {
        u8 prior = g_Battle.turn_order[a];
        g_Battle.turn_order[a] = g_Battle.turn_order[b];
        g_Battle.turn_order[b] = prior;
    }
    return 1;
}

static int CmdWarp(int a, int b, int c, int d, int execute)
{
    if (a < 0 || a >= AREA_COUNT || b < 0 || b > INT16_MAX || c < 0 || c > INT16_MAX || d < 0 ||
        d > kMaxWarpDirection)
    {
        return 0;
    }
    if (execute)
    {
        Game_RequestAreaChange((u16)a, (u32)b << kHalfWordBits, (u32)c << kHalfWordBits, (u8)d);
    }
    return 1;
}

static int CmdEncounter(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    if (a <= 0 || a >= BATTLE_ENC_COUNT)
    {
        return 0;
    }
    if (execute)
    {
        const auto& leader = g_Game.members[0].pos;
        Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, a);
        Game_BattleStartScripted((u8)a);
    }
    return 1;
}

using ModCommandEntry = struct ModCommandEntry
{
    const char* name;
    int field_idle_only;
    ModCommandFn handler;
};

static const ModCommandEntry kModCommands[] = {
    {"mode", 0, CmdMode},
    {"lock", 0, CmdLock},
    {"restore", 0, CmdRestore},
    {"flag", 0, CmdFlag},
    {"recalculate", 0, CmdRecalculate},
    {"lineup", 0, CmdLineup},
    {"sfx", 0, CmdSfx},
    {"swap_turns", 0, CmdSwapTurns},
    {"warp", 1, CmdWarp},
    {"encounter", 1, CmdEncounter},
};

int Bof3ModCommand(const char* action, int a, int b, int c, int d, int execute)
{
    if (action == nullptr)
    {
        return 0;
    }
    for (const auto& mod_command : kModCommands)
    {
        if (strcmp(action, mod_command.name) == 0)
        {
            if (mod_command.field_idle_only && !IdleField())
            {
                return 0;
            }
            return mod_command.handler(a, b, c, d, execute);
        }
    }
    return 0;
}

int Bof3ModOriginal(int id, const int64_t* args)
{
    switch (id)
    {
    case HOOK_FUNC_BATTLE_CALC_DAMAGE:
        return args ? Battle_CalcDamage((u8)args[0], (u8)args[1], (u16)args[2]) : 1;
    case HOOK_FUNC_ITEM_ADD:
        return args ? Item_Add((s32)args[0], (u8)args[1], (s32)args[2], 0) : 1;
    case HOOK_FUNC_CHAR_APPLY_LEVEL_UPS:
        if (!args)
        {
            return 1;
        }
        Char_ApplyLevelUps((s32)args[0]);
        return 0;
    case HOOK_FUNC_AREA_ENCOUNTER_CAN_RUN:
        return args ? Area_EncounterCanStart() : 1;
    default:
        return 0;
    }
}
