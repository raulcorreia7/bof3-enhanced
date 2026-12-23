#include "mod_records.h"

#include "game/cheats/rewards.h"
#include "game/mod_dispatch.h"

#include "data_tables.h"
#include "descriptor.h"
#include "features/mods/script/records.h"
#include "inventory_edit.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C"
{
#include "game/ability.h"
#include "game/character.h"
#include "game/enemy.h"
#include "game/fairy.h"
#include "game/game.h"
#include "game/gene.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "area/area.h"
#include "area/fishing.h"
#include "audio/bgm.h"
#include "battle/functions.h"
#include "battle/handlers.h"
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
#include "menu/save_data.h"
#include "scenario/flags.h"
#include "scenario/state.h"
#include "slus/data.h"
#include "slus/sound.h"
#include "sys/actor.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "sys/sched.h"

    // NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier)
    u8 Char_CanUseAbility(s32 item_category, s32 character_index, s32 ability_type);
    s32 Party_AddZenny(s32 amount, s32 skip_earned);
    bool Party_SpendZenny(u32 amount, s32 unused);
    void Battle_ChooseEnemyAction(u8 battler);
    void Battle_RebuildFormBattler(void);
    s32 Actor_SpawnAt(s32 raw_id, s32 vx, s32 selection, s32 x, s32 y, s32 z);
    void Camera_Update(void);
    s32 Script_ReadValue(u32 type);
    u8 Battle_FlagPreemptiveTurns(void);
    s32 Battle_CalcHeal(u8 unused, u8 battler_index);
    u8 Battle_CanPartyReprisal(void);
    void Fairy_SumClearBuildPower(void);
    void Shop_BuyOpen(void);
    void Battle_BuildTurnOrder__emi_battle_battle_03(void);
    s32 Battle_GivePartyExp__emi_battle_battle_03(s32 exp_gain);
    void Battle_RescaleStats__emi_battle_battle_15(u8 slot);
    s32 Battle_LearnSkill__emi_battle_battle_15(void);

    constexpr int kFishingRodCount = 10;
    constexpr int kBattleLearnOddsCount = 4;
    constexpr int kFairyGiftCount = 20;

    extern DragonFormStats g_DragonFormStats[DRAGON_FORM_STATS_COUNT];
    extern u8 g_BattleFormAbilityIds[DRAGON_FORM_STATS_COUNT][DRAGON_FORM_ABILITY_SLOTS];
    extern FishingRod g_FishingRods[kFishingRodCount];
    extern u8 g_BattleLearnOdds[kBattleLearnOddsCount];
    extern const FairyGift g_FairyGifts[kFairyGiftCount];
    extern ManilloTrade g_FishingTrades__emi_world00_area030_04[MANILLO_TRADE_ROW_COUNT];
    // NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)
}

#include <cstring>
#include <utility>

static void AddField(ModRecord* out, const char* key, void* address, int64_t low, int64_t high,
                     uint8_t width) noexcept
{
    if (out->count < MOD_MAX_FIELDS)
    {
        out->fields[out->count++] = ModField{key, address, low, high, width};
    }
}

template <typename T>
static void RecordField(ModRecord* out, const char* key, T& member, int64_t low,
                        int64_t high) noexcept
{
    static_assert(sizeof(T) <= sizeof(uint32_t), "record fields must be scalar");
    AddField(out, key, &member, low, high, static_cast<uint8_t>(sizeof(T)));
}

template <typename T>
static void RecordReadConst(ModRecord* out, const char* key, const T& member) noexcept
{
    static_assert(sizeof(T) <= sizeof(uint32_t), "record fields must be scalar");
    AddField(out, key, const_cast<void*>(static_cast<const void*>(&member)), 1, 0,
             static_cast<uint8_t>(sizeof(T)));
}

#define FIELD(key, member, low, high) RecordField(out, key, member, low, high)
#define READ(key, member) FIELD(key, member, 1, 0)
#define READ_CONST(key, member) RecordReadConst(out, key, member)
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

static std::int64_t DynamicCap(const char* name, std::int64_t floor_val, std::int64_t type_max)
{
    return std::clamp<std::int64_t>(bof3::ModHookCap(name, floor_val), floor_val, type_max);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void StatsView(ModRecord* out, Stats* stats)
{
    const auto hp_cap = DynamicCap("hp", 9999, UINT16_MAX - 1);
    const auto ap_cap = DynamicCap("ap", 9999, UINT16_MAX - 1);
    const auto stat_cap = DynamicCap("stat", 999, INT16_MAX);
    FIELD("max_hp", stats->max_hp, 0, hp_cap);
    FIELD("max_ap", stats->max_ap, 0, ap_cap);
    FIELD("power", stats->power, 0, stat_cap);
    FIELD("defense", stats->defense, 0, stat_cap);
    FIELD("agility", stats->agility, 0, stat_cap);
    FIELD("intelligence", stats->intelligence, 0, stat_cap);
    FIELD("willpower", stats->willpower, 0, std::min<std::int64_t>(stat_cap, UINT8_MAX));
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
    const auto level_cap = DynamicCap("level", 99, UINT8_MAX);
    const auto exp_cap = DynamicCap("exp", 9999999, INT32_MAX);
    READ("id", member->character_id);
    FIELD("level", member->level, 1, level_cap);
    FIELD("exp", member->exp, 0, exp_cap);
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
    FIELD("level", enemy->level, 0, DynamicCap("enemy_level", 99, 9999));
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
    FIELD("turn", g_Battle.round, 0, UINT16_MAX);
    READ("formation", g_Battle.encounter);
    BYTE("boss", g_Battle.boss_flags);
    BYTE("acting", g_Battle.active_battler);
    BYTE("action_type", g_Battle.action_type);
    WORD("action_id", g_Battle.action_id);
    BYTE("target", g_Battle.target_selector);
    READ("enemy_count", g_Battle.enemy_count);
    READ("party_count", g_Battle.party_count);
    READ("battle_count", g_SaveData.battle_count);
    READ("turn_count", g_Battle.turn_count);
    BYTE("turn_cursor", g_Battle.turn_cursor);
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
    BYTE("flags", actor->header.flags);
    BYTE("active_flags", actor->active_flags);
    BYTE("interaction_flags", actor->interaction_flags);
    BYTE("option_flags", actor->option_flags);
    BYTE("mode", actor->header.mode);
    BYTE("sheet_page", actor->sheet_page);
    BYTE("sheet_row", actor->sheet_row);
    BYTE("clut", actor->clut_select);
    BYTE("palette_mode", actor->palette_8bit);
    BYTE("draw_layer", actor->draw_layer);
    BYTE("mirror", actor->mirror);
    BYTE("rotation", actor->rotation);
    WORD("script_section", actor->script_section);
    BYTE("script_record", actor->script_record);
    BYTE("script_index", actor->script_index);
    BYTE("callback_index", actor->callback_index);
    WORD("message_id", actor->message_id);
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
    READ("map_width", g_AreaMapBundle.width);
    READ("map_height", g_AreaMapBundle.height);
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

const char* ModCanonicalTableName(const char* name)
{
    if (name == nullptr)
    {
        return nullptr;
    }

    static constexpr struct
    {
        const char* alias;
        const char* canonical;
    } kAliases[] = {
        {"abilities", "spells"},
        {"armors", "armor"},
        {"level_growth", "growth"},
    };

    const std::string_view raw(name);
    const std::string_view bare = raw.starts_with("data.") ? raw.substr(5U) : raw;
    for (const auto& entry : kAliases)
    {
        if (bare == entry.alias)
        {
            return entry.canonical;
        }
    }
    return bare.data();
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

    const char* canonical = ModCanonicalTableName(name);
    const DataTable* table = nullptr;
    if (canonical != nullptr)
    {
        for (auto i : s_tables)
        {
            if (strcmp(canonical, i.name) == 0)
            {
                table = DataTables_Find(i.id);
                break;
            }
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

int ModLesson(int master, int skill)
{
    if (master < 0 || master >= MASTER_COUNT || skill < 0 || skill >= MASTER_SKILL_COUNT)
    {
        return 0;
    }
    return s_lesson_levels[master][skill];
}

constexpr int kEncounterBlockBytes = 0x800;
constexpr int kEncounterEnemiesOffset = 0x48;

static void EncounterEnemyView(ModRecord* out, Enemy* row)
{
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
    BYTE("ai", row->choice_ai);
    WORD("event_flags", row->event_flags);
    WORD("scene_id", row->scene_id);
    BYTE("reach", row->reach);
    BYTE("height", row->height);
    BYTE("steal", row->drops[0].item);
    BYTE("drop", row->drops[1].item);
    FIELD("steal_rate", row->drops[0].rate, 0, 7);
    FIELD("drop_rate", row->drops[1].rate, 0, 7);
    BYTE("fire", row->resistances[RES_INDEX_FIRE]);
    BYTE("frost", row->resistances[RES_INDEX_FROST]);
    BYTE("electric", row->resistances[RES_INDEX_ELECTRIC]);
    BYTE("earth", row->resistances[RES_INDEX_EARTH]);
    BYTE("wind", row->resistances[RES_INDEX_WIND]);
    BYTE("holy", row->resistances[RES_INDEX_HOLY]);
    BYTE("psionic", row->resistances[RES_INDEX_PSIONIC]);
    BYTE("ailment", row->resistances[RES_INDEX_STATUS]);
    BYTE("death", row->resistances[RES_INDEX_DEATH]);
    READ("id", row->enemy_id.value);
}

static void EncounterDragonFormView(ModRecord* out, DragonFormStats* row)
{
    BYTE("hp_mul", row->multipliers[0]);
    BYTE("ap_mul", row->multipliers[1]);
    BYTE("power_mul", row->multipliers[2]);
    BYTE("defense_mul", row->multipliers[3]);
    BYTE("agility_mul", row->multipliers[4]);
    BYTE("fire", row->resistances[RES_INDEX_FIRE]);
    BYTE("frost", row->resistances[RES_INDEX_FROST]);
    BYTE("electric", row->resistances[RES_INDEX_ELECTRIC]);
    BYTE("earth", row->resistances[RES_INDEX_EARTH]);
    BYTE("wind", row->resistances[RES_INDEX_WIND]);
    BYTE("holy", row->resistances[RES_INDEX_HOLY]);
    BYTE("psionic", row->resistances[RES_INDEX_PSIONIC]);
    BYTE("ailment", row->resistances[RES_INDEX_STATUS]);
    BYTE("death", row->resistances[RES_INDEX_DEATH]);
}

static void EncounterFishingRodView(ModRecord* out, FishingRod* row)
{
    BYTE("cast_power_speed", row->cast_power_speed);
    BYTE("cast_sweep_direction", row->cast_sweep_direction);
    BYTE("max_distance", row->max_distance);
    BYTE("reel_cursor_size", row->reel_cursor_size);
    FIELD("cursor_return_speed", row->cursor_return_speed, INT8_MIN, INT8_MAX);
    FIELD("cursor_left_speed", row->cursor_left_speed, INT8_MIN, INT8_MAX);
    FIELD("cursor_right_speed", row->cursor_right_speed, INT8_MIN, INT8_MAX);
    FIELD("cursor_fast_return_speed", row->cursor_fast_return_speed, INT8_MIN, INT8_MAX);
    BYTE("snap_left_tension", row->snap_left_tension);
    BYTE("snap_right_tension", row->snap_right_tension);
}

static void EncounterFishingTradeView(ModRecord* out, ManilloTrade* row)
{
    BYTE("item", row->item_index);
    BYTE("category", row->item_type);
    BYTE("fish1", row->fish_indexes[0]);
    BYTE("fish2", row->fish_indexes[1]);
    BYTE("fish3", row->fish_indexes[2]);
    BYTE("qty1", row->fish_quantities[0]);
    BYTE("qty2", row->fish_quantities[1]);
    BYTE("qty3", row->fish_quantities[2]);
}

static bool EncounterCoreView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "enemies") == 0 &&
        index < (kEncounterBlockBytes - kEncounterEnemiesOffset) / ENEMY_STRIDE)
    {
        EncounterEnemyView(out, &ENCOUNTER_ENEMIES[index]);
        return true;
    }
    if (strcmp(name, "formations") == 0 && index < kEncounterFormationCount)
    {
        EncounterFormation* row = &ENCOUNTER_FORMATIONS[index];
        static const char* const s_slots[] = {"enemy1", "enemy2", "enemy3", "enemy4",
                                              "enemy5", "enemy6", "enemy7", "enemy8"};
        for (int i = 0; i < ENCOUNTER_ENEMY_COUNT; ++i)
        {
            BYTE(s_slots[i], row->enemies[i]);
        }
        BYTE("weight", row->weight);
        return true;
    }
    if (strcmp(name, "masters") == 0 && index < MASTER_COUNT)
    {
        static const char* const s_lessons[] = {"lesson1", "lesson2", "lesson3",
                                                "lesson4", "lesson5", "lesson6"};
        for (int i = 0; i < MASTER_SKILL_COUNT; ++i)
        {
            FIELD(s_lessons[i], s_lesson_levels[index][i], 0, 99);
        }
        return true;
    }
    return false;
}

static bool EncounterDragonView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "genes") == 0 && index < GENE_ID_COUNT)
    {
        BYTE("cost", g_GeneAPCosts[index]);
        return true;
    }
    if (strcmp(name, "dragon_forms") == 0 && index < DRAGON_FORM_STATS_COUNT)
    {
        EncounterDragonFormView(out, &g_DragonFormStats[index]);
        return true;
    }
    if (strcmp(name, "dragon_recipes") == 0 && index < DRAGON_FORM_RECIPE_COUNT)
    {
        BYTE("gene1", g_DragonFormRecipes[index][0]);
        BYTE("gene2", g_DragonFormRecipes[index][1]);
        BYTE("gene3", g_DragonFormRecipes[index][2]);
        return true;
    }
    if (strcmp(name, "dragon_form_abilities") == 0 && index < DRAGON_FORM_STATS_COUNT)
    {
        static const char* const s_ab[] = {"ab1", "ab2", "ab3", "ab4", "ab5", "ab6", "ab7", "ab8"};
        for (int i = 0; i < DRAGON_FORM_ABILITY_SLOTS; ++i)
        {
            BYTE(s_ab[i], g_BattleFormAbilityIds[index][i]);
        }
        return true;
    }
    return false;
}

static bool EncounterFishingView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "fishing_rods") == 0 && index < kFishingRodCount)
    {
        EncounterFishingRodView(out, &g_FishingRods[index]);
        return true;
    }
    if (strcmp(name, "fishing_trades") == 0 && index < MANILLO_TRADE_ROW_COUNT)
    {
        EncounterFishingTradeView(out, &g_FishingTrades__emi_world00_area030_04[index]);
        return true;
    }
    return false;
}

static bool EncounterExtraDataView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "fairy_gifts") == 0 && index < kFairyGiftCount)
    {
        const auto* row = &g_FairyGifts[index];
        READ_CONST("battles", row->num_battles);
        READ_CONST("item", row->item_index);
        READ_CONST("category", row->item_type);
        return true;
    }
    if (strcmp(name, "battle_learn_odds") == 0 && index < kBattleLearnOddsCount)
    {
        BYTE("odds", g_BattleLearnOdds[index]);
        return true;
    }
    if (strcmp(name, "encounters") == 0 && index < BATTLE_ENC_COUNT)
    {
        BattleEncounter* row = &s_BattleEncounters[index];
        BYTE("options", row->options);
        WORD("group", row->enemy_group);
        BYTE("boss", row->boss_slot);
        return true;
    }
    return false;
}

static int EncounterView(ModRecord* out, const char* name, int index)
{
    if (!EncounterCoreView(out, name, index) && !EncounterDragonView(out, name, index) &&
        !EncounterFishingView(out, name, index))
    {
        EncounterExtraDataView(out, name, index);
    }
    return out->count != 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool SavePartyView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "party") == 0 && index < CHAR_INDEX_COUNT)
    {
        CharacterView(out, &g_SaveData.characters[index]);
        return true;
    }
    if (strcmp(name, "skills") == 0 && index < CHAR_INDEX_COUNT * CHARACTER_ABILITY_COUNT)
    {
        AbilitySet* row = &g_SaveData.characters[index / CHARACTER_ABILITY_COUNT].abilities;
        int i = index % CHARACTER_ABILITY_COUNT;
        FIELD("skill", row->skill[i], 0, ABILITY_COUNT - 1);
        FIELD("attack", row->attack[i], 0, ABILITY_COUNT - 1);
        FIELD("assist", row->assist[i], 0, ABILITY_COUNT - 1);
        FIELD("healing", row->healing[i], 0, ABILITY_COUNT - 1);
        return true;
    }
    if (strcmp(name, "lineup") == 0 && index < PARTY_ORDER_COUNT)
    {
        READ("first", g_SaveData.party.order[index][0]);
        READ("second", g_SaveData.party.order[index][1]);
        READ("third", g_SaveData.party.order[index][2]);
        return true;
    }
    if (strcmp(name, "notes") == 0 && index < ABILITY_STOCK_SLOT_COUNT)
    {
        out->capability = "inventory.write";
        FIELD("ability", g_SaveData.ability_stock[index], 0, ABILITY_COUNT - 1);
        return true;
    }
    return false;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool SaveFlagsView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "flags") == 0 && std::cmp_less(index, sizeof(g_SaveData.scene_event_flags)))
    {
        BYTE("bits", g_SaveData.scene_event_flags[index]);
        return true;
    }
    if (strcmp(name, "chests") == 0 && std::cmp_less(index, sizeof(g_SaveData.chest_flags)))
    {
        BYTE("bits", g_SaveData.chest_flags[index]);
        return true;
    }
    if (strcmp(name, "search_spots") == 0 &&
        std::cmp_less(index, sizeof(g_SaveData.search_spot_flags)))
    {
        BYTE("bits", g_SaveData.search_spot_flags[index]);
        return true;
    }
    if (strcmp(name, "story") == 0 && std::cmp_less(index, sizeof(g_SaveData.scene_flag_rows)))
    {
        BYTE(
            "bits",
            g_SaveData.scene_flag_rows[index / SCENE_FLAG_ROW_BYTES][index % SCENE_FLAG_ROW_BYTES]);
        return true;
    }
    if (strcmp(name, "dragon") == 0 && index == 0)
    {
        FIELD("bits", g_SaveData.found_genes, 0, (1 << GENE_ID_COUNT) - 1);
        return true;
    }
    if (strcmp(name, "master_flags") == 0 && index < MASTER_FLAG_BYTES)
    {
        BYTE("met", g_SaveData.masters_met[index]);
        BYTE("apprenticed", g_SaveData.masters_apprenticed[index]);
        return true;
    }
    return false;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool SaveMiscView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "wallet") == 0 && index == 0)
    {
        out->capability = "wallet.write";
        FIELD("zenny", g_SaveData.zenny, 0, DynamicCap("zenny", 9999999, INT32_MAX));
        return true;
    }
    if (strcmp(name, "time") == 0 && index == 0)
    {
        FIELD("hours", g_SaveData.play_clock.hours, 0, 99);
        FIELD("minutes", g_SaveData.play_clock.minutes, 0, 59);
        FIELD("seconds", g_SaveData.play_clock.seconds, 0, 59);
        FIELD("ticks", g_SaveData.play_clock.thirtieths, 0, 29);
        return true;
    }
    if (strcmp(name, "fishing") == 0 && index < FISHING_RECORD_COUNT)
    {
        BYTE("record", g_SaveData.fish_best_catch[index]);
        return true;
    }
    if (strcmp(name, "fairy") == 0 && index == 0)
    {
        READ("count", g_SaveData.fairy_count);
        FIELD("culture", g_SaveData.fairy_culture, 0, 7);
        BYTE("progress", g_SaveData.fairy_job_progress);
        return true;
    }
    return false;
}

static int SaveView(ModRecord* out, const char* name, int index)
{
    out->capability = "party.write";
    if (!SavePartyView(out, name, index) && !SaveFlagsView(out, name, index) &&
        !SaveMiscView(out, name, index))
    {
        if (strcmp(name, "field") == 0 && index == 0)
        {
            out->capability = "field.write";
            AreaView(out);
        }
        else if (strcmp(name, "camera") == 0 && index == 0)
        {
            out->capability = "field.write";
            FIELD("x", g_AreaCamera.x, INT32_MIN, INT32_MAX);
            FIELD("y", g_AreaCamera.y, 0, UINT32_MAX);
            FIELD("height", g_AreaCamera.height, INT32_MIN, INT32_MAX);
            FIELD("scroll_x", g_AreaCamera.scroll_x.part.integer, 0, UINT16_MAX);
            FIELD("scroll_y", g_AreaCamera.scroll_y.part.integer, 0, UINT16_MAX);
            FIELD("angle_x", g_AreaCamera.angle.vx, INT16_MIN, INT16_MAX);
            FIELD("angle_y", g_AreaCamera.angle.vy, INT16_MIN, INT16_MAX);
            FIELD("angle_z", g_AreaCamera.angle.vz, INT16_MIN, INT16_MAX);
        }
        else if (strcmp(name, "scenario") == 0 && index == 0)
        {
            FIELD("scenario_id", g_ScenarioState.scenario_id, INT8_MIN, INT8_MAX);
            BYTE("flags", g_ScenarioState.flags_01);
            BYTE("mode", g_ScenarioState.mode);
            BYTE("staged_actor", g_ScenarioState.staged_actor_slot);
            FIELD("step", g_ScenarioState.step, INT8_MIN, INT8_MAX);
            BYTE("sub_step", g_ScenarioState.sub_step);
            WORD("timer", g_ScenarioState.timer);
            WORD("last_encounter_steps", g_ScenarioState.last_encounter_steps);
        }
        else if (strcmp(name, "actors") == 0 && index < ACTOR_COUNT &&
                 g_GameMode == GAME_MODE_FIELD)
        {
            out->capability = "field.write";
            ActorView(out, &g_Actors[index]);
        }
    }
    if (out->count == 0)
    {
        out->capability = nullptr;
    }
    return out->count != 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void BattleRecordView(ModRecord* out, const char* name, int index)
{
    if (strcmp(name, "battle") == 0 && index == 0)
    {
        BattleView(out);
        return;
    }
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    if (strcmp(name, "slots") == 0 && index < BATTLE_TURN_SLOT_COUNT)
    {
        if (index < BATTLE_PARTY_CHARACTERS_COUNT && std::cmp_less(index, g_Battle.party_count))
        {
            CharacterView(out, &g_Game.members[index].chr);
        }
        else if (index >= BATTLE_PARTY_CHARACTERS_COUNT &&
                 index - BATTLE_PARTY_CHARACTERS_COUNT < g_Battle.enemy_count)
        {
            EnemyView(out, &g_BattleEnemyBattlers[index - BATTLE_PARTY_CHARACTERS_COUNT]);
        }
    }
    else if (strcmp(name, "order") == 0 && index < BATTLE_TURN_SLOT_COUNT &&
             std::cmp_less(index, g_Battle.turn_count))
    {
        READ("slot", g_Battle.turn_order[index]);
    }
}

int ModView(const char* name, int index, ModRecord* out)
{
    if (name == nullptr || out == nullptr || index < 0)
    {
        return 0;
    }
    if (TableView(out, name, index) || EncounterView(out, name, index) ||
        SaveView(out, name, index))
    {
        return 1;
    }
    out->capability = "battle.write";
    BattleRecordView(out, name, index);
    if (out->count == 0)
    {
        out->capability = nullptr;
    }
    return out->count != 0;
}

int ModInventory(int category, int item, int count)
{
    return InventoryEdit(category, item, count);
}

static void SyncLineupMembers(const int* ids)
{
    int count = 0;
    const bool in_battle = g_GameMode == GAME_MODE_BATTLE;
    if (!in_battle)
    {
        for (unsigned i = 0; i < PARTY_SLOT_COUNT && i < g_Game.party_size; ++i)
        {
            const u8 prev_idx = g_Game.members[i].character_index;
            if (prev_idx < CHAR_INDEX_COUNT)
            {
                g_SaveData.characters[prev_idx] = g_Game.members[i].chr;
            }
        }
    }
    for (int i = 0; i < PARTY_SLOT_COUNT; ++i)
    {
        g_SaveData.party.order[PARTY_ORDER_FIELD][i] = static_cast<u8>(ids[i]);
        g_SaveData.party.order[PARTY_ORDER_BATTLE][i] = static_cast<u8>(ids[i]);
        if (ids[i] != GAME_NONE)
        {
            const u8 char_idx = g_CharSlot[ids[i]];
            if (char_idx < CHAR_INDEX_COUNT)
            {
                g_SaveData.characters[char_idx].party_flags |= PARTY_FLAG_JOINED;
                if (!in_battle)
                {
                    g_Game.members[i].character_index = char_idx;
                    g_Game.members[i].chr = g_SaveData.characters[char_idx];
                    g_Game.members[i].chr.character_id = static_cast<u8>(ids[i]);
                }
            }
            ++count;
        }
        else if (!in_battle)
        {
            g_Game.members[i].character_index = GAME_NONE;
            g_Game.members[i].chr.character_id = GAME_NONE;
        }
    }
    if (!in_battle)
    {
        g_Game.party_size = static_cast<u8>(count);
    }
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
        SyncLineupMembers(ids);
    }
    return 1;
}

static u8 s_level_locks[CHAR_INDEX_COUNT];

void ModReset(void)
{
    memset(s_level_locks, 0, sizeof(s_level_locks));
    memset(s_lesson_levels, 0, sizeof(s_lesson_levels));
}

int ModLocked(int slot)
{
    if (slot < 0 || slot >= PARTY_SLOT_COUNT)
    {
        return 0;
    }
    int index = g_Game.members[slot].character_index;
    return index >= 0 && index < CHAR_INDEX_COUNT &&
           (s_level_locks[index] != 0 || Rewards_LevelLocked(index));
}

void ModVictory(int* values)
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

static int CmdSe(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    if (a < 0 || a > UINT16_MAX)
    {
        return 0;
    }
    if (execute)
    {
        SND_SEPlay((u16)a); // NOLINT(misc-include-cleaner)
    }
    return 1;
}

static int CmdBgm(int a, int b, int c, int d, int execute)
{
    (void)d;
    if (a < 0 || a >= BGM_TRACK_COUNT)
    {
        return 0;
    }
    if (execute)
    {
        const int level = (b > 0 && b <= 255) ? b : BGM_CUE_LEVEL_DEFAULT;
        const int shape = (c > 0 && c <= 255) ? c : BGM_CUE_SHAPE_DEFAULT;
        SND_BGMPlay(a, level, shape); // NOLINT(misc-include-cleaner)
    }
    return 1;
}

static int CmdBgmStop(int a, int b, int c, int d, int execute)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    if (execute && g_SaveData.snd_bgm_id != BGM_NONE)
    {
        // NOLINTNEXTLINE(misc-include-cleaner)
        SND_BGMFadeOut(g_SaveData.snd_bgm_id, 0, BGM_CUE_SHAPE_DEFAULT);
        g_SaveData.snd_bgm_id = BGM_NONE;
    }
    return 1;
}

static int CmdBgmMute(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    if (execute)
    {
        g_SaveData.bgm_muted = a != 0 ? 1 : 0;
    }
    return 1;
}

static int CmdLearnAbility(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.learn_ability && (!execute || dev.learn_ability(a, b)) ? 1 : 0;
}

static int CmdEquipAbility(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.equip_ability && (!execute || dev.equip_ability(a, b)) ? 1 : 0;
}

static int CmdClearAbilities(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.clear_abilities && (!execute || dev.clear_abilities(a)) ? 1 : 0;
}

static int CmdSetLevel(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.set_level && (!execute || dev.set_level(a, b)) ? 1 : 0;
}

static int CmdSetMaster(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.set_master && (!execute || dev.set_master(a, b)) ? 1 : 0;
}

static int CmdLearnMasterSkills(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.learn_master_skills && (!execute || dev.learn_master_skills(a, b)) ? 1 : 0;
}

static int CmdJoinChar(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.join_character && (!execute || dev.join_character(a)) ? 1 : 0;
}

static int CmdRemoveChar(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.remove_character && (!execute || dev.remove_character(a)) ? 1 : 0;
}

static int CmdEncounterFormation(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.fight_formation && (!execute || dev.fight_formation(a, b)) ? 1 : 0;
}

static int CmdBattleEnd(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        return 0;
    }
    if (execute)
    {
        if (a == 1)
        {
            Battle_EndVictory();
        }
        else if (a == 2)
        {
            Battle_EndDefeat();
        }
        else
        {
            Battle_EndToArea();
        }
    }
    return 1;
}

static int CmdRefillAp(int a, int b, int c, int d, int execute)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.refill_party_ap && (!execute || dev.refill_party_ap()) ? 1 : 0;
}

static int CmdActorSpawn(int a, int b, int c, int d, int execute)
{
    if (execute)
    {
        Actor_SpawnAt(a, 0, 0, (s32)((u32)b << kHalfWordBits), (s32)((u32)c << kHalfWordBits),
                      (s32)((u32)d << kHalfWordBits));
    }
    return 1;
}

static int CmdActorHide(int a, int b, int c, int d, int execute)
{
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.set_actor_hidden && (!execute || dev.set_actor_hidden(a, b != 0)) ? 1 : 0;
}

static int CmdActorInteract(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.trigger_actor_interaction && (!execute || dev.trigger_actor_interaction(a)) ? 1 : 0;
}

static int CmdActorWarpTo(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.warp_party_to_actor && (!execute || dev.warp_party_to_actor(a)) ? 1 : 0;
}

static int CmdActorBring(int a, int b, int c, int d, int execute)
{
    (void)b;
    (void)c;
    (void)d;
    const auto dev = bof3::DevRoomServices();
    return dev.bring_actor_to_party && (!execute || dev.bring_actor_to_party(a)) ? 1 : 0;
}

static const ModCommandEntry kModCommands[] = {
    {"mode", 0, CmdMode},
    {"lock", 0, CmdLock},
    {"restore", 0, CmdRestore},
    {"flag", 0, CmdFlag},
    {"recalculate", 0, CmdRecalculate},
    {"lineup", 0, CmdLineup},
    {"sfx", 0, CmdSfx},
    {"se", 0, CmdSe},
    {"bgm", 0, CmdBgm},
    {"bgm_stop", 0, CmdBgmStop},
    {"bgm_mute", 0, CmdBgmMute},
    {"swap_turns", 0, CmdSwapTurns},
    {"warp", 1, CmdWarp},
    {"encounter", 1, CmdEncounter},
    {"encounter_formation", 1, CmdEncounterFormation},
    {"battle_end", 0, CmdBattleEnd},
    {"refill_ap", 0, CmdRefillAp},
    {"learn_ability", 0, CmdLearnAbility},
    {"equip_ability", 0, CmdEquipAbility},
    {"clear_abilities", 0, CmdClearAbilities},
    {"set_level", 0, CmdSetLevel},
    {"set_master", 0, CmdSetMaster},
    {"learn_master_skills", 0, CmdLearnMasterSkills},
    {"join_char", 0, CmdJoinChar},
    {"remove_char", 0, CmdRemoveChar},
    {"actor_spawn", 1, CmdActorSpawn},
    {"actor_hide", 0, CmdActorHide},
    {"actor_interact", 0, CmdActorInteract},
    {"actor_warp_to", 0, CmdActorWarpTo},
    {"actor_bring", 0, CmdActorBring},
};

int ModCommand(const char* action, int a, int b, int c, int d, int execute)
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

static bool IsModOriginalSupported(int id) noexcept
{
    switch (id)
    {
    case HOOK_FUNC_BATTLE_CALC_DAMAGE:
    case HOOK_FUNC_BATTLE_LEARN_SKILL:
    case HOOK_FUNC_ITEM_ADD:
    case HOOK_FUNC_CHAR_APPLY_LEVEL_UPS:
    case HOOK_FUNC_AREA_ENCOUNTER_CAN_RUN:
    case HOOK_FUNC_CHAR_ABILITY_GET_COST:
    case HOOK_FUNC_CHAR_CAN_USE_ABILITY:
    case HOOK_FUNC_ITEM_REMOVE:
    case HOOK_FUNC_PARTY_ADD_ZENNY:
    case HOOK_FUNC_PARTY_SPEND_ZENNY:
    case HOOK_FUNC_BATTLE_BUILD_TURN_ORDER:
    case HOOK_FUNC_BATTLE_CHOOSE_ENEMY_ACTION:
    case HOOK_FUNC_BATTLE_GIVE_PARTY_EXP:
    case HOOK_FUNC_BATTLE_REBUILD_FORM_BATTLER:
    case HOOK_FUNC_AREA_ENCOUNTER_BUILD:
    case HOOK_FUNC_GAME_AREA_LOAD:
    case HOOK_FUNC_ACTOR_SPAWN_AT:
    case HOOK_FUNC_GAME_REQUEST_AREA_CHANGE:
    case HOOK_FUNC_CAMERA_UPDATE:
    case HOOK_FUNC_SCRIPT_READ_VALUE:
    case HOOK_FUNC_BATTLE_RESCALE_STATS:
    case HOOK_FUNC_BATTLE_FLAG_PREEMPTIVE_TURNS:
    case HOOK_FUNC_BATTLE_CALC_HEAL:
    case HOOK_FUNC_BATTLE_CAN_PARTY_REPRISAL:
    case HOOK_FUNC_FAIRY_SUM_BUILD_POWER:
    case HOOK_FUNC_SHOP_OPEN_BUY:
        return true;
    default:
        // HOOK_FUNC_BATTLE_ROLL_DROPS and HOOK_FUNC_BATTLE_TRY_ESCAPE are static in decomp;
        // HOOK_FUNC_CHAR_REBUILD_STATS is host-only/internal.
        return false;
    }
}

enum : std::uint8_t
{
    kHookArg0 = 0,
    kHookArg1 = 1,
    kHookArg2 = 2,
    kHookArg3 = 3,
    kHookArg4 = 4,
    kHookArg5 = 5,
};

static bool CallModOriginalBattle(int id, const int64_t* args, int& result)
{
    switch (id)
    {
    case HOOK_FUNC_BATTLE_CALC_DAMAGE:
        result = Battle_CalcDamage((u8)args[kHookArg0], (u8)args[kHookArg1], (u16)args[kHookArg2]);
        return true;
    case HOOK_FUNC_BATTLE_LEARN_SKILL:
        result = Battle_LearnSkill__emi_battle_battle_15();
        return true;
    case HOOK_FUNC_BATTLE_BUILD_TURN_ORDER:
        Battle_BuildTurnOrder__emi_battle_battle_03();
        return true;
    case HOOK_FUNC_BATTLE_CHOOSE_ENEMY_ACTION:
        Battle_ChooseEnemyAction((u8)args[kHookArg0]);
        return true;
    case HOOK_FUNC_BATTLE_GIVE_PARTY_EXP:
        result = Battle_GivePartyExp__emi_battle_battle_03((s32)args[kHookArg0]);
        return true;
    case HOOK_FUNC_BATTLE_REBUILD_FORM_BATTLER:
        Battle_RebuildFormBattler();
        return true;
    case HOOK_FUNC_BATTLE_RESCALE_STATS:
        Battle_RescaleStats__emi_battle_battle_15((u8)args[kHookArg0]);
        return true;
    case HOOK_FUNC_BATTLE_FLAG_PREEMPTIVE_TURNS:
        result = Battle_FlagPreemptiveTurns();
        return true;
    case HOOK_FUNC_BATTLE_CALC_HEAL:
        result = Battle_CalcHeal(0, (u8)args[kHookArg0]);
        return true;
    case HOOK_FUNC_BATTLE_CAN_PARTY_REPRISAL:
        result = Battle_CanPartyReprisal();
        return true;
    default:
        return false;
    }
}

static int CallModOriginalWorld(int id, const int64_t* args)
{
    switch (id)
    {
    case HOOK_FUNC_ITEM_ADD:
        return Item_Add((s32)args[kHookArg0], (u8)args[kHookArg1], (s32)args[kHookArg2], 0);
    case HOOK_FUNC_CHAR_APPLY_LEVEL_UPS:
        Char_ApplyLevelUps((s32)args[kHookArg0]);
        return 0;
    case HOOK_FUNC_AREA_ENCOUNTER_CAN_RUN:
        return Area_EncounterCanStart();
    case HOOK_FUNC_CHAR_ABILITY_GET_COST:
        return Char_AbilityGetCost((u8)args[kHookArg0], (u8)args[kHookArg1], (u8)args[kHookArg2]);
    case HOOK_FUNC_CHAR_CAN_USE_ABILITY:
        return Char_CanUseAbility((s32)args[kHookArg0], (s32)args[kHookArg1], (s32)args[kHookArg2]);
    case HOOK_FUNC_ITEM_REMOVE:
        return Item_Remove((s32)args[kHookArg0], (u8)args[kHookArg1], (s32)args[kHookArg2], 0);
    case HOOK_FUNC_PARTY_ADD_ZENNY:
        return Party_AddZenny((s32)args[kHookArg0], (s32)args[kHookArg1]);
    case HOOK_FUNC_PARTY_SPEND_ZENNY:
        return Party_SpendZenny((u32)args[kHookArg0], 0) ? 1 : 0;
    case HOOK_FUNC_AREA_ENCOUNTER_BUILD:
        return Area_EncounterBuild((u8)args[kHookArg0], (s32)args[kHookArg1]);
    case HOOK_FUNC_GAME_AREA_LOAD:
        Game_EnterArea((u16)args[kHookArg0], (u32)args[kHookArg1], (u32)args[kHookArg2],
                       (u8)args[kHookArg3]);
        return 0;
    case HOOK_FUNC_ACTOR_SPAWN_AT:
        return Actor_SpawnAt((s32)args[kHookArg0], (s32)args[kHookArg1], (s32)args[kHookArg2],
                             (s32)args[kHookArg3], (s32)args[kHookArg4], (s32)args[kHookArg5]);
    case HOOK_FUNC_GAME_REQUEST_AREA_CHANGE:
        Game_RequestAreaChange((u16)args[kHookArg0], (u32)args[kHookArg1], (u32)args[kHookArg2],
                               (u8)args[kHookArg3]);
        return 0;
    case HOOK_FUNC_CAMERA_UPDATE:
        Camera_Update();
        return 0;
    case HOOK_FUNC_SCRIPT_READ_VALUE:
        return Script_ReadValue((u32)args[kHookArg0]);
    case HOOK_FUNC_FAIRY_SUM_BUILD_POWER:
        Fairy_SumClearBuildPower();
        return 0;
    case HOOK_FUNC_SHOP_OPEN_BUY:
        Shop_BuyOpen();
        return 0;
    default:
        return 0;
    }
}

int ModOriginal(int id, const int64_t* args)
{
    if (args == nullptr)
    {
        return IsModOriginalSupported(id) ? 1 : 0;
    }
    int result = 0;
    if (CallModOriginalBattle(id, args, result))
    {
        return result;
    }
    return CallModOriginalWorld(id, args);
}

int ModNamedGlobalAt(int index, const char** out_name, void** out_ptr, size_t* out_size)
{
    struct GlobalEntry
    {
        const char* name;
        void* ptr;
        size_t size;
    };

    static const GlobalEntry s_globals[] = {
        {"g_SaveData", &g_SaveData, sizeof(g_SaveData)},
        {"g_Game", &g_Game, sizeof(g_Game)},
        {"g_Battle", &g_Battle, sizeof(g_Battle)},
        {"g_BattleEnemyBattlers", g_BattleEnemyBattlers, sizeof(g_BattleEnemyBattlers)},
        {"g_Actors", g_Actors, sizeof(g_Actors)},
        {"g_AreaMapBundle", &g_AreaMapBundle, sizeof(g_AreaMapBundle)},
        {"g_AreaCamera", &g_AreaCamera, sizeof(g_AreaCamera)},
        {"g_ScenarioState", &g_ScenarioState, sizeof(g_ScenarioState)},
        {"g_DragonFormStats", g_DragonFormStats, sizeof(g_DragonFormStats)},
        {"g_DragonFormRecipes", g_DragonFormRecipes,
         static_cast<size_t>(DRAGON_FORM_RECIPE_COUNT) * DRAGON_GENE_SLOTS},
        {"g_BattleFormAbilityIds", g_BattleFormAbilityIds, sizeof(g_BattleFormAbilityIds)},
        {"g_GeneAPCosts", g_GeneAPCosts, sizeof(g_GeneAPCosts)},
        {"g_BattleLearnOdds", g_BattleLearnOdds, sizeof(g_BattleLearnOdds)},
        {"g_FishingRods", g_FishingRods, sizeof(g_FishingRods)},
        {"g_FishingTrades", g_FishingTrades__emi_world00_area030_04,
         sizeof(g_FishingTrades__emi_world00_area030_04)},
    };
    if (index < 0 || std::cmp_greater_equal(index, std::size(s_globals)))
    {
        if (out_name != nullptr)
        {
            *out_name = nullptr;
        }
        return 0;
    }
    if (out_name != nullptr)
    {
        *out_name = s_globals[index].name;
    }
    if (out_ptr != nullptr)
    {
        *out_ptr = s_globals[index].ptr;
    }
    if (out_size != nullptr)
    {
        *out_size = s_globals[index].size;
    }
    return 1;
}
