#include "runtime/dev_room.h"

#include "console/cdrom/disc.h"
#include "game/emi.h"
#include "game/inventory_edit.h"
#include "game/party_editor.h"
#include "game/record_name.h"

#include "base/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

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
// area/map.h defines WorldMapPoint consumed while parsing engine data.h.
// NOLINTNEXTLINE(misc-include-cleaner)
#include "area/map.h"
#include "battle/records.h"
#include "engine/area/collision/collision.h"
#include "engine/area/encounter/encounter.h"
#include "engine/area/map/map.h"
#include "engine/game/00/data.h"
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/party/party/party.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/save_data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/data.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "sys/sched.h"
}

namespace
{
using machine::kDevRoomMasterSkillCount;

#include "dev_room_catalog.inc"

constexpr int kDevAreaSafeCellFraction = 0x8000;
constexpr int kDevAreaChangeEntry = 16;
constexpr std::uint32_t kDevFacingRight = 0U;
constexpr int kDevEncounterBlockBytes = 0x488;
constexpr int kDevEncounterEnemiesOffset = 0x48;
constexpr int kDevEncounterAreaCount = 8;
constexpr int kDevFormationSlots = 8;
constexpr int kDevPendingDeadlineTicks = 1800;
constexpr int kDevBattleUpdateStep = 2;
constexpr unsigned kDevZennyMax = 9999999U;
constexpr int kDevGenesMask = (1U << GENE_ID_COUNT) - 1U;
constexpr int kDevShopCountLimit = SHOP_COUNT;
constexpr int kDevMasterCountLimit = MASTER_COUNT;
constexpr int kDevEnemyRecordSlots = 8;
constexpr int kDevBaseWorldAreas = 38;
constexpr int kDevLastWorld = 4;
constexpr int kDevMaxExtensions = 32;
constexpr int kDevPositionFixedShift = 16;
constexpr int kDevEmiPathCap = 64;
constexpr int kDevAbilityTypeMask = 0x3;
constexpr int kDevForcedFormationWeight = 16;
constexpr int kDevBonusDefenseIndex = 3;
constexpr int kDevBonusAgilityIndex = 4;
constexpr int kDevBonusIntelligenceIndex = 5;

machine::DevRoomExtension g_extensions[kDevMaxExtensions]{};
const machine::DevRoomExtension* g_extension_keys[kDevMaxExtensions] = {};
int g_extension_count = 0;

int DevRoomExtensionCount()
{
    return g_extension_count;
}

bool DevRoomExtensionAt(int index, machine::DevRoomExtension& out)
{
    if (index < 0 || index >= g_extension_count)
    {
        return false;
    }
    out = g_extensions[index];
    return true;
}

enum class PendingKind : std::uint8_t
{
    None = 0,
    Warp,
    Encounter,
    Formation,
    Join,
    Remove,
};

struct PendingAction
{
    PendingKind kind = PendingKind::None;
    int area = 0;
    int formation = 0;
    int encounter = 0;
    int character_id = 0;
    int ticks = 0;
};

PendingAction g_pending{};

struct CatalogEnemy
{
    int id = 0;
    int area = 0;
    int slot = 0;
    int formation = -1;
    int level = 0;
    int hp = 0;
    int ap = 0;
    int exp = 0;
    int zenny = 0;
    int power = 0;
    int defense = 0;
    int agility = 0;
    int intelligence = 0;
    char name[machine::kDevRoomNameChars] = {};
    char drop_name[machine::kDevRoomNameChars] = {};
};

std::vector<CatalogEnemy> g_disc_enemies;
bool g_disc_catalog_loaded = false;

std::vector<CatalogEnemy> g_live_enemies;
int g_live_enemy_area = -2;
bool g_live_enemies_ready = false;

void CopyText(char* dst, std::size_t cap, const char* src)
{
    if (dst == nullptr || cap == 0U)
    {
        return;
    }
    if (src == nullptr)
    {
        dst[0] = '\0';
        return;
    }
    std::size_t len = 0U;
    while (len + 1U < cap && src[len] != '\0')
    {
        dst[len] = src[len];
        ++len;
    }
    dst[len] = '\0';
}

bool ValidItemCategory(int category)
{
    return category >= ITEM_CATEGORY_ITEM && category <= ITEM_CATEGORY_VITAL;
}

int ItemCategoryLimit(int category)
{
    static const int s_limits[] = {ITEM_COUNT, WEAPON_COUNT, ARMOR_COUNT, ACCESSORY_COUNT,
                                   VITAL_ITEM_COUNT};
    if (!ValidItemCategory(category))
    {
        return 0;
    }
    return s_limits[category];
}

bool ValidItemRecord(int category, int id)
{
    if (!ValidItemCategory(category) || id <= 0)
    {
        return false;
    }
    return id < ItemCategoryLimit(category);
}

void DecodeItemName(int category, int id, char* out, std::size_t cap)
{
    if (out == nullptr || cap == 0U)
    {
        return;
    }
    out[0] = '\0';
    if (!ValidItemRecord(category, id))
    {
        return;
    }
    const u8* record = Item_GetRecord(category, id);
    if (record == nullptr)
    {
        return;
    }
    game::DecodeRecordName(record, ITEM_NAME_LENGTH, out, cap);
}

void DecodeEnemyName(const Enemy& enemy, char* out, std::size_t cap)
{
    game::DecodeRecordName(enemy.name, ENEMY_NAME_LENGTH, out, cap);
}

bool FieldDataLoaded()
{
    return g_GameMode == GAME_MODE_FIELD && g_AreaMapBundle.width != 0 &&
           g_AreaMapBundle.height != 0;
}

bool FieldIdle()
{
    return g_GameMode == GAME_MODE_FIELD && g_GameRequest == GAME_REQUEST_IDLE &&
           (g_Game.walk_flags & AREA_WALK_TRANSITION) == 0;
}

bool SafeCellPassable(int x, int y, int width, int height)
{
    if (x < 0 || y < 0 || x >= width || y >= height)
    {
        return false;
    }
    const int code = Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK;
    if (code != AREA_CELL_OPEN && code != AREA_CELL_WALKABLE_60)
    {
        return false;
    }
    return Area_CellIsBlocked((u16)x, (u16)y) == 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void PlacePartyOnSafeCell()
{
    const int width = g_AreaMapBundle.width;
    const int height = g_AreaMapBundle.height;
    if (width <= 0 || height <= 0)
    {
        core::Log::Warn("dev", "no map data loaded in area {}", (int)g_GameAreaId);
        return;
    }
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            if (!SafeCellPassable(x, y, width, height))
            {
                continue;
            }
            const bool has_neighbor = SafeCellPassable(x + 1, y, width, height) ||
                                      SafeCellPassable(x - 1, y, width, height) ||
                                      SafeCellPassable(x, y + 1, width, height) ||
                                      SafeCellPassable(x, y - 1, width, height);
            if (!has_neighbor)
            {
                continue;
            }
            const s32 center_x = (x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
            const s32 center_y = (y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
            const s16 height_value = Area_HeightRead(center_x, center_y);
            const s32 center_z = static_cast<s32>(height_value) * (1 << kDevPositionFixedShift);
            const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
            for (int slot = 0; slot < count; ++slot)
            {
                auto& pos = g_Game.members[slot].pos;
                pos.x.fixed = center_x;
                pos.y.fixed = center_y;
                pos.z.fixed = center_z;
            }
            g_AreaScrollTargetX = center_x;
            g_AreaScrollTargetY = center_y;
            return;
        }
    }
    core::Log::Warn("dev", "no safe cell in area {}", (int)g_GameAreaId);
}

bool StepAreaWarp(int area)
{
    if (std::cmp_not_equal(g_GameAreaId, area))
    {
        if (FieldIdle())
        {
            Game_RequestAreaChange((u16)area, (u32)kDevAreaChangeEntry << kDevPositionFixedShift,
                                   (u32)kDevAreaChangeEntry << kDevPositionFixedShift,
                                   (u8)kDevFacingRight);
        }
        return false;
    }
    if (!FieldIdle())
    {
        return false;
    }
    PlacePartyOnSafeCell();
    return true;
}

void ClearPending()
{
    g_pending = {};
}

void QueuePending(PendingKind kind, int area, int formation, int encounter, int character_id)
{
    g_pending = {};
    g_pending.kind = kind;
    g_pending.area = area;
    g_pending.formation = formation;
    g_pending.encounter = encounter;
    g_pending.character_id = character_id;
    g_pending.ticks = 0;
}

bool QueueWarp(int area)
{
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT)
    {
        return false;
    }
    QueuePending(PendingKind::Warp, area, 0, 0, 0);
    return true;
}

const DevScriptedCatalog* ScriptedCatalogEntry(int encounter)
{
    if (encounter <= 0 || encounter >= BATTLE_ENC_COUNT)
    {
        return nullptr;
    }
    for (const DevScriptedCatalog& row : kDevScriptedEncounters)
    {
        if (row.id == encounter)
        {
            return &row;
        }
    }
    return nullptr;
}

bool QueueEncounter(int encounter)
{
    if (g_GameMode != GAME_MODE_FIELD || encounter <= 0 || encounter >= BATTLE_ENC_COUNT)
    {
        return false;
    }
    const DevScriptedCatalog* row = ScriptedCatalogEntry(encounter);
    if (row == nullptr)
    {
        return false;
    }
    QueuePending(PendingKind::Encounter, row->area, 0, encounter, 0);
    return true;
}

bool QueueFormation(int area, int formation)
{
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT || formation < 0 ||
        formation >= kDevFormationSlots)
    {
        return false;
    }
    QueuePending(PendingKind::Formation, area, formation, 0, 0);
    return true;
}

int CharacterIdForIndex(int index)
{
    if (index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return -1;
    }
    return (int)g_SaveData.characters[index].character_id;
}

bool QueueCharacter(int index, PendingKind kind)
{
    if (g_GameMode != GAME_MODE_FIELD || index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    const int id = CharacterIdForIndex(index);
    if (id == CHAR_ID_BLANK)
    {
        return false;
    }
    QueuePending(kind, 0, 0, 0, id);
    return true;
}

void SyncCharacterMirror(int index)
{
    if (index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return;
    }
    const Character* src = &g_SaveData.characters[index];
    for (int slot = 0; slot < PARTY_SLOT_COUNT; ++slot)
    {
        if (std::cmp_less(slot, g_Game.party_size) &&
            g_Game.members[slot].character_index == (u8)index)
        {
            g_Game.members[slot].chr = *src;
        }
    }
}

void DecodeCharacterName(const Character& chr, char* out, std::size_t cap)
{
    game::DecodeRecordName(chr.name, CHARACTER_NAME_LENGTH, out, cap);
}

const std::vector<CatalogEnemy>& EnemyCatalog();

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void RebuildLiveEnemies(int area)
{
    g_live_enemies.clear();
    if (area < 0 || !FieldDataLoaded())
    {
        return;
    }
    for (int slot = 0; slot < kDevEnemyRecordSlots; ++slot)
    {
        const Enemy& enemy = ENCOUNTER_ENEMIES[slot];
        CatalogEnemy row{};
        DecodeEnemyName(enemy, row.name, sizeof(row.name));
        if (row.name[0] == '\0')
        {
            continue;
        }
        row.id = (int)enemy.enemy_id.value;
        row.area = area;
        row.slot = slot;
        row.formation = -1;
        for (int f = 0; f < kDevFormationSlots; ++f)
        {
            for (int s = 0; s < ENCOUNTER_ENEMY_COUNT; ++s)
            {
                if (ENCOUNTER_FORMATIONS[f].enemies[s] == (u8)slot)
                {
                    row.formation = f;
                    break;
                }
            }
            if (row.formation >= 0)
            {
                break;
            }
        }
        row.level = (int)enemy.level;
        row.hp = (int)enemy.hp;
        row.ap = (int)enemy.ap;
        row.exp = (int)enemy.exp;
        row.zenny = (int)enemy.zenny;
        row.power = (int)enemy.power;
        row.defense = (int)enemy.defense;
        row.agility = (int)enemy.agility;
        row.intelligence = (int)enemy.intelligence;
        const s32 drop = (s32)enemy.drops[0].item;
        if (drop != 0)
        {
            const int category = drop >> 8;
            const int id = drop & 0xFF;
            DecodeItemName(category, id, row.drop_name, sizeof(row.drop_name));
        }
        g_live_enemies.push_back(row);
    }
}

const std::vector<CatalogEnemy>& EnemyCatalog()
{
    if (!g_disc_enemies.empty())
    {
        return g_disc_enemies;
    }
    const int area = FieldDataLoaded() ? (int)g_GameAreaId : -1;
    if (!g_live_enemies_ready || g_live_enemy_area != area)
    {
        g_live_enemies_ready = true;
        g_live_enemy_area = area;
        RebuildLiveEnemies(area);
    }
    return g_live_enemies;
}

const CatalogEnemy* CurrentCatalogEnemy(int index)
{
    const std::vector<CatalogEnemy>& list = EnemyCatalog();
    if (index < 0 || std::cmp_greater_equal(index, list.size()))
    {
        return nullptr;
    }
    return &list[(std::size_t)index];
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void LoadDiscCatalog(psx::IDiscSource* disc)
{
    if (disc == nullptr || g_disc_catalog_loaded)
    {
        return;
    }
    g_disc_catalog_loaded = true;
    g_disc_enemies.clear();
    for (int area = 0; area < AREA_COUNT; ++area)
    {
        const int world = std::min(area / kDevBaseWorldAreas, kDevLastWorld);
        char path[kDevEmiPathCap] = {};
        std::snprintf(path, sizeof(path), "BIN/WORLD%02d/AREA%03d.EMI", world, area);
        const std::optional<std::vector<std::uint8_t>> archive = disc->ReadFile(path);
        if (!archive)
        {
            continue;
        }
        std::vector<game::EmiTocEntry> toc;
        if (!game::ParseEmiToc(*archive, toc))
        {
            continue;
        }
        constexpr std::uint32_t kEncounterAddress = 0x800E4000U;
        const game::EmiTocEntry* block_entry = nullptr;
        for (const game::EmiTocEntry& entry : toc)
        {
            if (entry.type == 0 && entry.load_arg == kEncounterAddress &&
                entry.size >= (std::uint32_t)kDevEncounterBlockBytes &&
                std::cmp_less_equal(entry.data_offset + entry.size, archive->size()))
            {
                block_entry = &entry;
                break;
            }
        }
        if (block_entry == nullptr)
        {
            continue;
        }
        const u8* block = archive->data() + block_entry->data_offset;
        const auto* formations = reinterpret_cast<const EncounterFormation*>(block);
        const auto* enemies = reinterpret_cast<const Enemy*>(block + kDevEncounterEnemiesOffset);
        for (int slot = 0; slot < kDevEnemyRecordSlots; ++slot)
        {
            const Enemy& enemy = enemies[slot];
            CatalogEnemy row{};
            DecodeEnemyName(enemy, row.name, sizeof(row.name));
            if (row.name[0] == '\0')
            {
                continue;
            }
            row.id = (int)enemy.enemy_id.value;
            row.area = area;
            row.slot = slot;
            row.formation = -1;
            for (int f = 0; f < kDevFormationSlots; ++f)
            {
                for (const u8 enemy_index : formations[f].enemies)
                {
                    if (enemy_index == (u8)slot)
                    {
                        row.formation = f;
                        break;
                    }
                }
                if (row.formation >= 0)
                {
                    break;
                }
            }
            row.level = (int)enemy.level;
            row.hp = (int)enemy.hp;
            row.ap = (int)enemy.ap;
            row.exp = (int)enemy.exp;
            row.zenny = (int)enemy.zenny;
            row.power = (int)enemy.power;
            row.defense = (int)enemy.defense;
            row.agility = (int)enemy.agility;
            row.intelligence = (int)enemy.intelligence;
            const s32 drop = (s32)enemy.drops[0].item;
            if (drop != 0)
            {
                const int category = drop >> 8;
                const int id = drop & 0xFF;
                DecodeItemName(category, id, row.drop_name, sizeof(row.drop_name));
            }
            const bool duplicate = std::ranges::any_of(
                g_disc_enemies,
                [&row](const CatalogEnemy& existing)
                {
                    return existing.id == row.id && std::strcmp(existing.name, row.name) == 0 &&
                           existing.level == row.level && existing.hp == row.hp &&
                           existing.power == row.power && existing.defense == row.defense;
                });
            if (!duplicate)
            {
                g_disc_enemies.push_back(row);
            }
        }
    }
}

int DevRoomAreaCount()
{
    return AREA_COUNT;
}

bool DevRoomArea(int index, machine::DevRoomArea& out)
{
    if (index < 0 || index >= AREA_COUNT)
    {
        return false;
    }
    out = {};
    out.id = index;
    CopyText(out.name, sizeof(out.name), kDevAreaNames[index]);
    return true;
}

int DevRoomScriptedCount()
{
    return BATTLE_ENC_COUNT;
}

bool DevRoomScripted(int id, machine::DevRoomEncounter& out)
{
    const DevScriptedCatalog* row = ScriptedCatalogEntry(id);
    if (row == nullptr)
    {
        return false;
    }
    out = {};
    out.id = id;
    out.area = row->area;
    out.boss_slot = (int)s_BattleEncounters[id].boss_slot;
    CopyText(out.name, sizeof(out.name), row->label);
    return true;
}

int DevRoomFormationCount()
{
    return FieldDataLoaded() ? kDevFormationSlots : 0;
}

bool DevRoomFormation(int index, machine::DevRoomFormation& out)
{
    if (index < 0 || index >= kDevFormationSlots || !FieldDataLoaded())
    {
        return false;
    }
    out = {};
    out.index = index;
    out.weight = (int)ENCOUNTER_FORMATIONS[index].weight;
    out.count = 0;
    for (int slot = 0; slot < ENCOUNTER_ENEMY_COUNT; ++slot)
    {
        const u8 enemy_index = ENCOUNTER_FORMATIONS[index].enemies[slot];
        if (enemy_index < kDevEnemyRecordSlots)
        {
            DecodeEnemyName(ENCOUNTER_ENEMIES[enemy_index], out.enemies[slot],
                            sizeof(out.enemies[slot]));
            if (out.enemies[slot][0] != '\0')
            {
                ++out.count;
                continue;
            }
        }
        CopyText(out.enemies[slot], sizeof(out.enemies[slot]), "(empty)");
    }
    return true;
}

int DevRoomItemCount(int category)
{
    return ItemCategoryLimit(category);
}

bool DevRoomItem(int category, int id, machine::DevRoomItem& out)
{
    if (!ValidItemRecord(category, id))
    {
        return false;
    }
    out = {};
    out.category = category;
    out.id = id;
    int count = Bof3InventoryEdit(category, id, -1);
    count = std::max(count, 0);
    out.count = count;
    DecodeItemName(category, id, out.name, sizeof(out.name));
    return true;
}

int DevRoomAbilityCount()
{
    return ABILITY_COUNT;
}

bool DevRoomAbility(int id, machine::DevRoomAbility& out)
{
    if (id <= 0 || id >= ABILITY_COUNT)
    {
        return false;
    }
    out = {};
    out.id = id;
    const volatile Ability& ability = g_Abilities[id];
    out.type = (int)(ability.type & (u8)kDevAbilityTypeMask);
    out.element = (int)ability.element;
    out.cost = (int)ability.cost;
    out.power = (int)ability.power;
    game::DecodeRecordName(const_cast<const u8*>(&ability.name[0]), ABILITY_NAME_LENGTH, out.name,
                           sizeof(out.name));
    return true;
}

int DevRoomCharacterCount()
{
    return CHAR_INDEX_COUNT;
}

bool DevRoomCharacter(int index, machine::DevRoomCharacter& out)
{
    if (index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    out = {};
    const Character& chr = g_SaveData.characters[index];
    out.index = index;
    out.id = (int)chr.character_id;
    out.level = (int)chr.level;
    out.hp = (int)chr.hp;
    out.max_hp = (int)chr.stats.max_hp;
    out.ap = (int)chr.ap;
    out.max_ap = (int)chr.stats.max_ap;
    out.active = false;
    for (int slot = 0; slot < PARTY_SLOT_COUNT; ++slot)
    {
        if (std::cmp_less(slot, g_Game.party_size) &&
            g_Game.members[slot].character_index == (u8)index)
        {
            out.active = true;
            break;
        }
    }
    DecodeCharacterName(chr, out.name, sizeof(out.name));
    return true;
}

bool DevRoomBattleState(machine::DevRoomBattleState& out)
{
    out = {};
    out.area = (int)g_GameAreaId;
    const bool live = g_GameMode == GAME_MODE_BATTLE &&
                      g_GameEntrySubstate <= kDevBattleUpdateStep &&
                      g_Battle.phase.mode <= BATTLE_MODE_RESULT;
    if (!live)
    {
        return true;
    }
    out.active = true;
    out.encounter = (int)g_Battle.encounter;
    out.round = (int)g_Battle.round;
    out.party_count = (int)g_Battle.party_count;
    out.enemy_count = (int)g_Battle.enemy_count;
    return true;
}

int DevRoomBattleSlots(machine::DevRoomBattleSlot* out, int capacity)
{
    if (out == nullptr || capacity <= 0)
    {
        return 0;
    }
    int count = 0;
    const int party_count = std::min((int)g_Battle.party_count, BATTLE_PARTY_CHARACTERS_COUNT);
    for (int slot = 0; slot < party_count && count < capacity; ++slot)
    {
        const Character& chr = g_Game.members[slot].chr;
        machine::DevRoomBattleSlot& row = out[count++];
        row = {};
        row.slot = slot;
        row.party = true;
        row.hp = (int)chr.hp;
        row.max_hp = (int)chr.stats.max_hp;
        row.ap = (int)chr.ap;
        row.max_ap = (int)chr.stats.max_ap;
        DecodeCharacterName(chr, row.name, sizeof(row.name));
    }
    const int enemy_count = std::min((int)g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT);
    for (int i = 0; i < enemy_count && count < capacity; ++i)
    {
        const EnemyBattler& enemy = g_BattleEnemyBattlers[i];
        machine::DevRoomBattleSlot& row = out[count++];
        row = {};
        row.slot = BATTLE_PARTY_CHARACTERS_COUNT + i;
        row.party = false;
        row.hp = (int)enemy.hp;
        row.max_hp = (int)enemy.stats.max_hp;
        row.ap = (int)enemy.ap;
        row.max_ap = (int)enemy.stats.max_ap;
        game::DecodeRecordName(enemy.name, ENEMY_NAME_LENGTH, row.name, sizeof(row.name));
    }
    return count;
}

bool DevRoomWarpArea(int area)
{
    return QueueWarp(area);
}

bool DevRoomFightFormation(int area, int formation)
{
    return QueueFormation(area, formation);
}

bool DevRoomFightEncounter(int encounter)
{
    return QueueEncounter(encounter);
}

bool DevRoomGiveItem(int category, int item, int count)
{
    if (!ValidItemRecord(category, item))
    {
        return false;
    }
    return Bof3InventoryEdit(category, item, count) >= 0;
}

bool DevRoomGiveAllItems()
{
    for (int category = ITEM_CATEGORY_ITEM; category <= ITEM_CATEGORY_VITAL; ++category)
    {
        const int limit = ItemCategoryLimit(category);
        for (int id = 1; id < limit; ++id)
        {
            const int count = category == ITEM_CATEGORY_VITAL ? 1 : ITEM_STACK_MAX;
            if (Bof3InventoryEdit(category, id, count) < 0)
            {
                return false;
            }
        }
    }
    return true;
}

bool LearnAbilityFor(int character_index, int ability_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || ability_id <= 0 ||
        ability_id >= ABILITY_COUNT)
    {
        return false;
    }
    u8* list = Char_GetAbilities((u8)character_index, (u8)ability_id, 0);
    if (list == nullptr)
    {
        return false;
    }
    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        if (list[i] == (u8)ability_id)
        {
            return true;
        }
    }
    s32 added = Char_AbilityAdd(ability_id, character_index, 0, 0);
    if (added == 0)
    {
        added = Char_AbilityAdd(ability_id, character_index, 1, 0);
    }
    if (added == 0)
    {
        return false;
    }
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomLearnAbility(int character_index, int ability_id)
{
    return LearnAbilityFor(character_index, ability_id);
}

bool DevRoomEquipAbility(int character_index, int ability_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || ability_id <= 0 ||
        ability_id >= ABILITY_COUNT)
    {
        return false;
    }
    u8* list = Char_GetAbilities((u8)character_index, (u8)ability_id, 0);
    if (list == nullptr)
    {
        return false;
    }
    list[0] = (u8)ability_id;
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomClearAbilities(int character_index)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    std::memset(&g_SaveData.characters[character_index].abilities, 0,
                sizeof(g_SaveData.characters[character_index].abilities));
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomClearSkillNote()
{
    std::memset(g_SaveData.ability_stock, 0, sizeof(g_SaveData.ability_stock));
    return true;
}

bool DevRoomSetLevel(int character_index, int level)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    return Bof3PartyEditorSetLevel(character_index, level) != 0;
}

bool DevRoomJoinCharacter(int character_index)
{
    return QueueCharacter(character_index, PendingKind::Join);
}

bool DevRoomRemoveCharacter(int character_index)
{
    return QueueCharacter(character_index, PendingKind::Remove);
}

bool DevRoomHealParty()
{
    for (auto& chr : g_SaveData.characters)
    {
        if (chr.stats.max_hp > 0)
        {
            chr.hp = chr.stats.max_hp;
            chr.ap = chr.stats.max_ap;
        }
    }
    for (auto& member : g_Game.members)
    {
        Character& chr = member.chr;
        if (chr.stats.max_hp > 0)
        {
            chr.hp = chr.stats.max_hp;
            chr.ap = chr.stats.max_ap;
        }
    }
    return true;
}

bool DevRoomRefillPartyAp()
{
    for (auto& chr : g_SaveData.characters)
    {
        if (chr.stats.max_hp > 0)
        {
            chr.ap = chr.stats.max_ap;
        }
    }
    for (auto& member : g_Game.members)
    {
        Character& chr = member.chr;
        if (chr.stats.max_hp > 0)
        {
            chr.ap = chr.stats.max_ap;
        }
    }
    return true;
}

bool DevRoomMaxZenny()
{
    Bof3PartyEditorWriteZenny(kDevZennyMax);
    return true;
}

bool DevRoomUnlockGenes()
{
    g_SaveData.found_genes = (u32)kDevGenesMask;
    return true;
}

bool DevRoomSetEnemyHp(int enemy_slot, int hp)
{
    if (enemy_slot < 0 || std::cmp_greater_equal(enemy_slot, g_Battle.enemy_count) ||
        enemy_slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return false;
    }
    EnemyBattler& enemy = g_BattleEnemyBattlers[enemy_slot];
    const int max_hp = (int)enemy.stats.max_hp;
    hp = std::clamp(hp, 0, max_hp);
    enemy.hp = (u16)hp;
    return true;
}

void DevRoomReset()
{
    ClearPending();
    machine::DevRoomClearExtensions();
}

void DevRoomLoadCatalog(psx::IDiscSource* disc)
{
    LoadDiscCatalog(disc);
}

int DevRoomEnemyCount()
{
    return (int)EnemyCatalog().size();
}

bool DevRoomEnemy(int index, machine::DevRoomEnemy& out)
{
    const CatalogEnemy* row = CurrentCatalogEnemy(index);
    if (row == nullptr)
    {
        return false;
    }
    out = {};
    out.id = row->id;
    out.area = row->area;
    out.slot = row->slot;
    out.formation = row->formation;
    out.level = row->level;
    out.hp = row->hp;
    out.ap = row->ap;
    out.exp = row->exp;
    out.zenny = row->zenny;
    out.power = row->power;
    out.defense = row->defense;
    out.agility = row->agility;
    out.intelligence = row->intelligence;
    CopyText(out.name, sizeof(out.name), row->name);
    CopyText(out.drop_name, sizeof(out.drop_name), row->drop_name);
    return true;
}

int DevRoomShopCount()
{
    return kDevShopCountLimit;
}

bool DevRoomShop(int index, machine::DevRoomShop& out)
{
    if (index < 0 || index >= SHOP_COUNT)
    {
        return false;
    }
    out = {};
    out.id = index;
    out.item_count = std::min((int)g_GameShopStock[index].item_count, SHOP_STOCK_MAX);
    CopyText(out.name, sizeof(out.name), kDevShopNames[index]);
    return true;
}

int DevRoomShopStock(int shop, machine::DevRoomShopItem* out, int capacity)
{
    if (shop < 0 || shop >= SHOP_COUNT || out == nullptr || capacity <= 0)
    {
        return -1;
    }
    const ShopStock& stock = g_GameShopStock[shop];
    const int count = std::min((int)stock.item_count, SHOP_STOCK_MAX);
    int filled = 0;
    for (int i = 0; i < count && filled < capacity; ++i)
    {
        const ShopStockItem& item = stock.slots[i];
        const int category = (int)item.item_type;
        const int id = (int)item.item_index;
        if (!ValidItemRecord(category, id))
        {
            continue;
        }
        machine::DevRoomShopItem& row = out[filled++];
        row = {};
        row.category = category;
        row.id = id;
        DecodeItemName(category, id, row.name, sizeof(row.name));
    }
    return filled;
}

bool DevRoomGiveShopStock(int shop)
{
    if (shop < 0 || shop >= SHOP_COUNT)
    {
        return false;
    }
    const ShopStock& stock = g_GameShopStock[shop];
    const int count = std::min((int)stock.item_count, SHOP_STOCK_MAX);
    for (int i = 0; i < count; ++i)
    {
        const ShopStockItem& item = stock.slots[i];
        const int category = (int)item.item_type;
        const int id = (int)item.item_index;
        if (!ValidItemRecord(category, id))
        {
            continue;
        }
        const int amount = category == ITEM_CATEGORY_VITAL ? 1 : ITEM_STACK_MAX;
        if (Bof3InventoryEdit(category, id, amount) < 0)
        {
            return false;
        }
    }
    return true;
}

int DevRoomMasterCount()
{
    return kDevMasterCountLimit;
}

bool DevRoomMaster(int index, machine::DevRoomMaster& out)
{
    if (index < 0 || index >= MASTER_COUNT)
    {
        return false;
    }
    out = {};
    const DevMasterCatalog& row = kDevMasters[index];
    out.id = index;
    out.hp_bonus = row.bonus[0];
    out.ap_bonus = row.bonus[1];
    out.power_bonus = row.bonus[2];
    out.defense_bonus = row.bonus[kDevBonusDefenseIndex];
    out.agility_bonus = row.bonus[kDevBonusAgilityIndex];
    out.intelligence_bonus = row.bonus[kDevBonusIntelligenceIndex];
    out.skill_count = 0;
    for (int i = 0; i < kDevRoomMasterSkillCount; ++i)
    {
        out.skill_level[i] = row.skill_level[i];
        out.skill_ability[i] = row.skill_ability[i];
        if (row.skill_ability[i] > 0 && row.skill_ability[i] < ABILITY_COUNT)
        {
            ++out.skill_count;
        }
    }
    CopyText(out.name, sizeof(out.name), row.name);
    return true;
}

bool DevRoomSetMaster(int character_index, int master_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || master_id < 0 ||
        master_id >= MASTER_COUNT)
    {
        return false;
    }
    Bof3PartyEditorSnapshot snapshot{};
    if (Bof3PartyEditorRead(character_index, &snapshot) == 0)
    {
        return false;
    }
    Bof3PartyEditorEdit edit{};
    edit.base_hp = snapshot.base_hp;
    edit.base_ap = snapshot.base_ap;
    edit.base_power = snapshot.base_power;
    edit.base_defense = snapshot.base_defense;
    edit.base_agility = snapshot.base_agility;
    edit.base_intelligence = snapshot.base_intelligence;
    edit.master_id = master_id;
    edit.master_level = snapshot.level;
    return Bof3PartyEditorWrite(character_index, &edit) != 0;
}

bool DevRoomLearnMasterSkills(int character_index, int master_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || master_id < 0 ||
        master_id >= MASTER_COUNT)
    {
        return false;
    }
    const DevMasterCatalog& row = kDevMasters[master_id];
    // NOLINTNEXTLINE(modernize-loop-convert)
    for (int i = 0; i < kDevRoomMasterSkillCount; ++i)
    {
        const int ability = row.skill_ability[i];
        if (ability > 0 && ability < ABILITY_COUNT && !LearnAbilityFor(character_index, ability))
        {
            return false;
        }
    }
    return true;
}

int DevRoomZenny()
{
    return (int)Bof3PartyEditorReadZenny();
}

} // namespace

namespace machine
{

bool DevRoomRegisterExtension(const DevRoomExtension* extension)
{
    if (extension == nullptr || extension->name == nullptr || extension->name[0] == '\0' ||
        extension->count == nullptr || extension->record == nullptr)
    {
        return false;
    }
    int slot = g_extension_count;
    for (int i = 0; i < g_extension_count; ++i)
    {
        if (std::strcmp(g_extensions[i].name, extension->name) == 0)
        {
            slot = i;
            break;
        }
    }
    if (slot >= kDevMaxExtensions)
    {
        return false;
    }
    if (slot == g_extension_count)
    {
        ++g_extension_count;
    }
    g_extensions[slot] = *extension;
    g_extension_keys[slot] = extension;
    return true;
}

void DevRoomUnregisterExtension(const DevRoomExtension* extension)
{
    if (extension == nullptr)
    {
        return;
    }
    int slot = -1;
    for (int i = 0; i < g_extension_count; ++i)
    {
        if (g_extension_keys[i] == extension ||
            (extension->name != nullptr && g_extensions[i].name != nullptr &&
             std::strcmp(g_extensions[i].name, extension->name) == 0))
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
    {
        return;
    }
    for (int i = slot; i + 1 < g_extension_count; ++i)
    {
        g_extensions[i] = g_extensions[i + 1];
        g_extension_keys[i] = g_extension_keys[i + 1];
    }
    --g_extension_count;
    g_extensions[g_extension_count] = {};
    g_extension_keys[g_extension_count] = nullptr;
}

void DevRoomClearExtensions()
{
    for (int i = 0; i < g_extension_count; ++i)
    {
        g_extensions[i] = {};
        g_extension_keys[i] = nullptr;
    }
    g_extension_count = 0;
}

} // namespace machine

namespace game
{

machine::DevRoom DevRoomServices()
{
    return machine::DevRoom{
        .area_count = &DevRoomAreaCount,
        .area = &DevRoomArea,
        .scripted_count = &DevRoomScriptedCount,
        .scripted = &DevRoomScripted,
        .formation_count = &DevRoomFormationCount,
        .formation = &DevRoomFormation,
        .item_count = &DevRoomItemCount,
        .item = &DevRoomItem,
        .ability_count = &DevRoomAbilityCount,
        .ability = &DevRoomAbility,
        .character_count = &DevRoomCharacterCount,
        .character = &DevRoomCharacter,
        .battle_state = &DevRoomBattleState,
        .battle_slots = &DevRoomBattleSlots,
        .warp_area = &DevRoomWarpArea,
        .fight_formation = &DevRoomFightFormation,
        .fight_encounter = &DevRoomFightEncounter,
        .give_item = &DevRoomGiveItem,
        .give_all_items = &DevRoomGiveAllItems,
        .learn_ability = &DevRoomLearnAbility,
        .equip_ability = &DevRoomEquipAbility,
        .clear_abilities = &DevRoomClearAbilities,
        .clear_skill_note = &DevRoomClearSkillNote,
        .set_level = &DevRoomSetLevel,
        .join_character = &DevRoomJoinCharacter,
        .remove_character = &DevRoomRemoveCharacter,
        .heal_party = &DevRoomHealParty,
        .max_zenny = &DevRoomMaxZenny,
        .unlock_genes = &DevRoomUnlockGenes,
        .set_enemy_hp = &DevRoomSetEnemyHp,
        .refill_party_ap = &DevRoomRefillPartyAp,
        .reset = &DevRoomReset,
        .load_catalog = &DevRoomLoadCatalog,
        .enemy_count = &DevRoomEnemyCount,
        .enemy = &DevRoomEnemy,
        .shop_count = &DevRoomShopCount,
        .shop = &DevRoomShop,
        .shop_stock = &DevRoomShopStock,
        .give_shop_stock = &DevRoomGiveShopStock,
        .master_count = &DevRoomMasterCount,
        .master = &DevRoomMaster,
        .set_master = &DevRoomSetMaster,
        .learn_master_skills = &DevRoomLearnMasterSkills,
        .zenny = &DevRoomZenny,
        .extension_count = &DevRoomExtensionCount,
        .extension = &DevRoomExtensionAt,
    };
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void Bof3DevRoomTick()
{
    if (g_pending.kind == PendingKind::None)
    {
        return;
    }
    bool done = false;
    switch (g_pending.kind)
    {
    case PendingKind::None:
        return;
    case PendingKind::Warp:
        done = StepAreaWarp(g_pending.area);
        break;
    case PendingKind::Encounter:
        if (StepAreaWarp(g_pending.area))
        {
            const auto& leader = g_Game.members[0].pos;
            Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, g_pending.encounter);
            Game_BattleStartScripted((u8)g_pending.encounter);
            done = true;
        }
        break;
    case PendingKind::Formation:
        if (StepAreaWarp(g_pending.area))
        {
            u8 saved_weights[kDevFormationSlots] = {};
            for (int i = 0; i < kDevFormationSlots; ++i)
            {
                saved_weights[i] = ENCOUNTER_FORMATIONS[i].weight;
                ENCOUNTER_FORMATIONS[i].weight =
                    (u8)(i == g_pending.formation ? kDevForcedFormationWeight : 0);
            }
            const s32 built = Area_EncounterBuild(4, 0);
            for (int i = 0; i < kDevFormationSlots; ++i)
            {
                ENCOUNTER_FORMATIONS[i].weight = saved_weights[i];
            }
            if (built == 0)
            {
                core::Log::Warn("dev", "formation {} in area {} could not be built",
                                g_pending.formation, g_pending.area);
                done = true;
            }
            else
            {
                const auto& leader = g_Game.members[0].pos;
                Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, 0);
                Game_BattleStartScripted(0);
                done = true;
            }
        }
        break;
    case PendingKind::Join:
        if (FieldIdle())
        {
            if (g_Game.party_size < PARTY_SLOT_COUNT)
            {
                (void)Party_MemberJoin(g_pending.character_id);
            }
            else
            {
                core::Log::Warn("dev", "party full; cannot join character id {}",
                                g_pending.character_id);
            }
            done = true;
        }
        break;
    case PendingKind::Remove:
        if (FieldIdle())
        {
            Party_MemberRemove(g_pending.character_id);
            done = true;
        }
        break;
    }
    if (done)
    {
        ClearPending();
        return;
    }
    ++g_pending.ticks;
    if (g_pending.ticks >= kDevPendingDeadlineTicks)
    {
        core::Log::Warn("dev", "queued action timed out in area {} mode {}", (int)g_GameAreaId,
                        (int)g_GameMode);
        ClearPending();
    }
}

} // namespace game
