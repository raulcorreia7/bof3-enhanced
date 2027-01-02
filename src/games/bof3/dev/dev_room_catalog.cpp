#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "games/bof3/dev/dev_room_internal.h"
#include "games/bof3/dev/sanctuary_terrain.h"
#include "games/bof3/emi.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/mods/record_name.h"
#include "games/bof3/party/inventory_edit.h"
#include "games/bof3/party/party_editor.h"
#include "games/bof3/party/party_lineup_sync.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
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
#include "audio/bgm.h"
#include "battle/records.h"
#include "engine/area/collision/collision.h"
#include "engine/area/encounter/encounter.h"
#include "engine/area/map/map.h"
#include "engine/emi/loader/emi.h"
#include "engine/game/00/data.h"
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/party/party/party.h"
#include "engine/sound/sound.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "gfx/palette.h"
#include "gfx/prim.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/save_data.h"

#include <engine/actor/motion/motion.h>
#include <engine/actor/script/script.h>
#include <libgpu.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/exports.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/sound.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "scenario/flags.h"
#include "scenario/state.h"
#include "sys/actor.h"
}

#undef g_AreaLoads

namespace bof3::detail
{
namespace
{
using runtime::kDevRoomMasterSkillCount;
namespace layout = bof3::detail;

#include "games/bof3/dev/data_dev_room.inc"

static_assert(
    []
    {
        for (const char* name : kDevAreaNames)
        {
            if (name == nullptr || name[0] == '\0')
            {
                return false;
            }
        }
        int previous = -1;
        for (const auto& view : kFieldViews)
        {
            if (view.area <= previous || view.area >= AREA_COUNT || view.x < 0 || view.y < 0)
            {
                return false;
            }
            previous = view.area;
        }
        int index = 1;
        for (const auto& fight : kDevScriptedEncounters)
        {
            if (fight.id != index++ || fight.area < 0 || fight.area >= AREA_COUNT ||
                fight.scroll_mode <= 0 || fight.scroll_mode >= BATTLE_ENC_COUNT ||
                fight.label == nullptr || fight.label[0] == '\0' || fight.x < 0.0 || fight.y < 0.0)
            {
                return false;
            }
        }
        for (const char* name : kDevShopNames)
        {
            if (name == nullptr || name[0] == '\0')
            {
                return false;
            }
        }
        for (const DevMasterCatalog& master : kDevMasters)
        {
            if (master.name == nullptr || master.name[0] == '\0')
            {
                return false;
            }
            for (int i = 0; i < kDevRoomMasterSkillCount; ++i)
            {
                const bool empty = master.skill_ability[i] == 0;
                if (empty != (master.skill_level[i] == 0) ||
                    (!empty &&
                     (master.skill_ability[i] < 0 || master.skill_ability[i] >= ABILITY_COUNT)))
                {
                    return false;
                }
            }
        }
        return true;
    }());
static_assert(std::size(kDevAreaNames) == AREA_COUNT);
static_assert(std::size(kDevScriptedEncounters) == BATTLE_ENC_COUNT - 1);
static_assert(std::size(kDevShopNames) == SHOP_COUNT);
static_assert(std::size(kDevMasters) == MASTER_COUNT);

constexpr int kDevEncounterBlockBytes = 0x488;
constexpr int kDevEncounterEnemiesOffset = 0x48;
constexpr unsigned kDevZennyMax = 9999999U;
constexpr int kDevGenesMask = (1U << GENE_ID_COUNT) - 1U;
constexpr int kDevEnemyRecordSlots = 8;
constexpr int kDevBaseWorldAreas = 38;
constexpr int kDevLastWorld = 4;
constexpr int kDevEmiPathCap = 64;
constexpr int kDevAbilityTypeMask = 0x3;
constexpr int kDevMaxEnemyHp = 65535;
static_assert(runtime::kDevBgmCount == BGM_TRACK_COUNT && runtime::kDevBgmStop == BGM_NONE);
constexpr int kDevMaxEncounterSteps = 65535;
constexpr int kDevBattleUpdateStep = 2;
constexpr int kDevMaxItemCount = 255;
constexpr int kItemDropCategoryShift = 8;
constexpr s32 kItemDropIdMask = 0xFF;
constexpr int kMaxEnemyLevel = 255;

static_assert(kDevEnemyRecordSlots == ENCOUNTER_ENEMY_COUNT);
static_assert(kDevEncounterEnemiesOffset + kDevEnemyRecordSlots * sizeof(Enemy) ==
              kDevEncounterBlockBytes);

struct DevRoomPartySnapshot
{
    bool valid = false;
    Character characters[CHAR_INDEX_COUNT]{};
    decltype(SaveData::party) party{};
    u32 zenny = 0U;
    u32 found_genes = 0U;
};

DevRoomPartySnapshot s_party_snapshot{};
std::vector<CatalogEnemy> s_disc_enemies;
bool s_disc_catalog_loaded = false;
std::vector<CatalogAsset> s_disc_assets;
char s_disc_serial[runtime::kDevRoomNameChars] = {};
char s_disc_text[runtime::kDevRoomNameMax] = {};
std::vector<CatalogEnemy> s_live_enemies;
std::optional<int> s_live_enemy_area;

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
    bof3::DecodeRecordName(record, ITEM_NAME_LENGTH, out, cap);
}

void DecodeEnemyName(const Enemy& enemy, char* out, std::size_t cap)
{
    bof3::DecodeRecordName(enemy.name, ENEMY_NAME_LENGTH, out, cap);
}

const bof3::EmiTocEntry* FindEncounterBlockEntry(const std::vector<bof3::EmiTocEntry>& toc,
                                                 std::size_t archive_size);

void FormatAreaArchivePath(int area, char* out, std::size_t cap)
{
    const int world = std::min(area / kDevBaseWorldAreas, kDevLastWorld);
    std::snprintf(out, cap, "BIN/WORLD%02d/AREA%03d.EMI", world, area);
}

psx::IDiscSource* FieldDisc()
{
    psx::IDiscSource* disc = DiscSource();
    return disc != nullptr ? disc : psx::AttachedDisc();
}

std::optional<std::vector<std::uint8_t>>
LoadAreaArchiveFromDisc(psx::IDiscSource* disc, int area, std::vector<bof3::EmiTocEntry>& toc)
{
    if (disc == nullptr || area < 0 || area >= AREA_COUNT)
    {
        return std::nullopt;
    }
    char path[kDevEmiPathCap] = {};
    FormatAreaArchivePath(area, path, sizeof(path));
    std::optional<std::vector<std::uint8_t>> archive = disc->ReadFile(path);
    if (!archive || !bof3::ParseEmiToc(*archive, toc))
    {
        return std::nullopt;
    }
    return archive;
}

std::optional<std::vector<std::uint8_t>> LoadAreaArchive(int area,
                                                         std::vector<bof3::EmiTocEntry>& toc)
{
    return LoadAreaArchiveFromDisc(FieldDisc(), area, toc);
}

// Area EMI graphics are 32x32 halfword blocks, stored left to right in sector order.
// Only the two field sheets and their matching palette rows belong to the Sanctuary.
constexpr u32 kTerrainSheet = 0x0A081000U;
constexpr u32 kActorSheet = 0x0E001000U;
constexpr int kSheetWidth = 512;
constexpr int kSheetHeight = 256;
constexpr int kBlockSize = 32;
constexpr int kBlocksPerRow = 16;
constexpr std::size_t kSheetBytes =
    static_cast<std::size_t>(kSheetWidth) * kSheetHeight * sizeof(u16);
constexpr int kSheetBlockWords = kBlockSize * kBlockSize / 2;
constexpr int kSheetDescriptorXShift = 24;
constexpr int kSheetDescriptorYShift = 16;
constexpr u32 kSheetDescriptorCoordMask = 0xFFU;
constexpr u16 kEmiCopyType = 0;
constexpr u16 kEmiGraphicsType = 3;
constexpr int kActorPaletteRow = 16;
constexpr int kTerrainPaletteRow = 3;

static_assert(kSheetWidth == kBlocksPerRow * kBlockSize);
static_assert(kSheetHeight % kBlockSize == 0);
static_assert(kSheetBlockWords * sizeof(u32) == kBlockSize * kBlockSize * sizeof(u16));
static_assert(kSheetBytes % (kSheetBlockWords * sizeof(u32)) == 0);

struct AreaArt
{
    std::span<const u8> sheet;
    std::span<const u8> palette;
    std::span<const u8> scenes;
    std::span<const u8> scripts;
    std::span<const u8> encounter;
};

void UploadFieldSheet(const AreaArt& art, bool actors)
{
    const int first = actors ? kActorPaletteRow : kTerrainPaletteRow;
    std::memcpy(&g_AreaPaletteArena[first], art.palette.data(), art.palette.size());
    for (std::size_t i = 0; i < art.palette.size() / AREA_PALETTE_ROW; ++i)
    {
        GFX_PaletteCopy(first + static_cast<int>(i));
    }
    const u32 descriptor = actors ? kActorSheet : kTerrainSheet;
    const int left = static_cast<int>(descriptor >> kSheetDescriptorXShift) * kBlockSize;
    const int top =
        static_cast<int>((descriptor >> kSheetDescriptorYShift) & kSheetDescriptorCoordMask) *
        kBlockSize;
    std::array<u32, kSheetBlockWords> block{};
    for (std::size_t i = 0; i < art.sheet.size() / sizeof(block); ++i)
    {
        RECT rect{static_cast<s16>(left + static_cast<int>(i % kBlocksPerRow) * kBlockSize),
                  static_cast<s16>(top + static_cast<int>(i / kBlocksPerRow) * kBlockSize),
                  kBlockSize, kBlockSize};
        std::memcpy(block.data(), art.sheet.data() + i * sizeof(block), sizeof(block));
        LoadImage(&rect, block.data());
    }
}

std::span<const u8> FindTocPart(std::span<const u8> archive,
                                const std::vector<bof3::EmiTocEntry>& toc, u32 load_arg, u16 type)
{
    for (const bof3::EmiTocEntry& row : toc)
    {
        if (row.load_arg == load_arg && row.type == type && row.data_offset <= archive.size() &&
            row.size <= archive.size() - row.data_offset)
        {
            return archive.subspan(row.data_offset, row.size);
        }
    }
    return {};
}

bool InstallFieldArt(int area, bool actors, std::size_t min_rows = 1)
{
    psx::IDiscSource* const disc = FieldDisc();
    std::vector<bof3::EmiTocEntry> toc;
    const auto archive = LoadAreaArchiveFromDisc(disc, area, toc);
    if (!archive)
    {
        return false;
    }
    const AreaArt art{
        FindTocPart(*archive, toc, actors ? kActorSheet : kTerrainSheet, kEmiGraphicsType),
        FindTocPart(*archive, toc,
                    actors ? AREA_PALETTE_ARENA_ROW(kActorPaletteRow) : AREA_PALETTE_ARENA_33E00,
                    kEmiCopyType),
        FindTocPart(*archive, toc, PSX_ARENA_SCENES, kEmiCopyType),
        FindTocPart(*archive, toc, AREA_SCRIPT_TABLE, kEmiCopyType),
        FindTocPart(*archive, toc, PSX_ARENA_ENCOUNTER, kEmiCopyType)};
    const std::size_t max_rows = actors ? AREA_PALETTE_BATL_OVR_ROW - kActorPaletteRow
                                        : kActorPaletteRow - kTerrainPaletteRow;
    if (art.sheet.size() != kSheetBytes || art.palette.size() < min_rows * AREA_PALETTE_ROW ||
        art.palette.size() % AREA_PALETTE_ROW || art.palette.size() > max_rows * AREA_PALETTE_ROW)
    {
        return false;
    }
    if (actors)
    {
        if (art.scenes.size() < sizeof(u32) ||
            art.scenes.size() > PSX_ARENA_ENCOUNTER - PSX_ARENA_SCENES ||
            (art.scenes.size() - sizeof(u32)) % sizeof(AreaActorDef) != 0 ||
            core::ReadLe32(art.scenes.data()) !=
                (art.scenes.size() - sizeof(u32)) / sizeof(AreaActorDef) ||
            art.scripts.empty() || art.scripts.size() > PSX_ARENA_SCENES - AREA_SCRIPT_TABLE ||
            art.encounter.size() != kDevEncounterBlockBytes)
        {
            return false;
        }
        std::memcpy(MEM_PTR(u8, PSX_ARENA_SCENES), art.scenes.data(), art.scenes.size());
        std::memcpy(MEM_PTR(u8, AREA_SCRIPT_TABLE), art.scripts.data(), art.scripts.size());
        std::memcpy(MEM_PTR(u8, PSX_ARENA_ENCOUNTER), art.encounter.data(), art.encounter.size());
        g_Scripts = AREA_SCRIPT_TABLE;
        Runtime().scene_script_bytes = art.scripts.size();
        Runtime().chamber_cast =
            FieldBattleEntries(*disc, static_cast<unsigned>(area),
                               FindTocPart(*archive, toc, kFieldSetupProgram, kEmiCopyType));
    }
    UploadFieldSheet(art, actors);
    return true;
}

void SyncCharacterMirror(int index)
{
    bof3::PartyLineupSync::SyncMemberPreservingId(index);
}

void DecodeCharacterName(const Character& chr, char* out, std::size_t cap)
{
    bof3::DecodeRecordName(chr.name, CHARACTER_NAME_LENGTH, out, cap);
}

const std::vector<CatalogEnemy>& EnemyCatalog();

int FindEnemyFormation(const EncounterFormation* formations, int slot)
{
    for (int f = 0; f < kDevFormationSlots; ++f)
    {
        for (const u8 enemy_index : formations[f].enemies)
        {
            if (enemy_index == (u8)slot)
            {
                return f;
            }
        }
    }
    return -1;
}

bool BuildCatalogEnemyRow(const Enemy& enemy, const EncounterFormation* formations, int area,
                          int slot, CatalogEnemy& row)
{
    row = {};
    DecodeEnemyName(enemy, row.name, sizeof(row.name));
    if (row.name[0] == '\0')
    {
        return false;
    }
    row.id = (int)enemy.enemy_id.value;
    row.area = area;
    row.slot = slot;
    row.formation = FindEnemyFormation(formations, slot);
    row.level = (int)enemy.level;
    row.hp = (int)enemy.hp;
    row.ap = (int)enemy.ap;
    row.exp = (int)enemy.exp;
    row.zenny = (int)enemy.zenny;
    row.power = (int)enemy.power;
    row.defense = (int)enemy.defense;
    row.agility = (int)enemy.agility;
    row.intelligence = (int)enemy.intelligence;
    const auto drop = (s32)enemy.drops[0].item;
    if (drop != 0)
    {
        DecodeItemName(drop >> kItemDropCategoryShift, drop & kItemDropIdMask, row.drop_name,
                       sizeof(row.drop_name));
    }
    return true;
}

void RebuildLiveEnemies(int area)
{
    s_live_enemies.clear();
    if (area < 0 || !FieldDataLoaded())
    {
        return;
    }
    for (int slot = 0; slot < kDevEnemyRecordSlots; ++slot)
    {
        CatalogEnemy row{};
        if (BuildCatalogEnemyRow(ENCOUNTER_ENEMIES[slot], ENCOUNTER_FORMATIONS, area, slot, row))
        {
            s_live_enemies.push_back(row);
        }
    }
}

const std::vector<CatalogEnemy>& EnemyCatalog()
{
    if (!s_disc_enemies.empty())
    {
        return s_disc_enemies;
    }
    const int area = FieldDataLoaded() ? (int)g_GameAreaId : -1;
    if (s_live_enemy_area != area)
    {
        s_live_enemy_area = area;
        RebuildLiveEnemies(area);
    }
    return s_live_enemies;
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

const bof3::EmiTocEntry* FindEncounterBlockEntry(const std::vector<bof3::EmiTocEntry>& toc,
                                                 std::size_t archive_size)
{
    for (const bof3::EmiTocEntry& entry : toc)
    {
        if (entry.type == kEmiCopyType && entry.load_arg == PSX_ARENA_ENCOUNTER &&
            entry.size >= static_cast<std::uint32_t>(kDevEncounterBlockBytes) &&
            entry.data_offset <= archive_size && entry.size <= archive_size - entry.data_offset)
        {
            return &entry;
        }
    }
    return nullptr;
}

bool IsDuplicateCatalogEnemy(const CatalogEnemy& row)
{
    return std::ranges::any_of(s_disc_enemies,
                               [&row](const CatalogEnemy& existing)
                               {
                                   return existing.id == row.id &&
                                          std::strcmp(existing.name, row.name) == 0 &&
                                          existing.level == row.level && existing.hp == row.hp &&
                                          existing.power == row.power &&
                                          existing.defense == row.defense;
                               });
}

void CollectAreaEnemies(int area, const u8* block, CatalogAsset& asset)
{
    const auto* formations = reinterpret_cast<const EncounterFormation*>(block);
    const auto* enemies = reinterpret_cast<const Enemy*>(block + kDevEncounterEnemiesOffset);
    for (int slot = 0; slot < kDevEnemyRecordSlots; ++slot)
    {
        CatalogEnemy row{};
        if (!BuildCatalogEnemyRow(enemies[slot], formations, area, slot, row))
        {
            continue;
        }
        ++asset.enemies;
        if (!IsDuplicateCatalogEnemy(row))
        {
            s_disc_enemies.push_back(row);
        }
    }
}

void LoadDiscCatalog(psx::IDiscSource* disc)
{
    DiscSource() = disc;
    if (disc == nullptr || s_disc_catalog_loaded)
    {
        return;
    }
    s_disc_catalog_loaded = true;
    s_disc_enemies.clear();
    s_disc_assets.clear();
    const std::string serial(disc->DataSerial());
    const std::string disc_text = disc->Describe();
    CopyText(s_disc_serial, sizeof(s_disc_serial), serial.c_str());
    CopyText(s_disc_text, sizeof(s_disc_text), disc_text.c_str());
    for (int area = 0; area < AREA_COUNT; ++area)
    {
        char path[kDevEmiPathCap] = {};
        FormatAreaArchivePath(area, path, sizeof(path));
        std::vector<bof3::EmiTocEntry> toc;
        const std::optional<std::vector<std::uint8_t>> archive =
            LoadAreaArchiveFromDisc(disc, area, toc);
        if (!archive)
        {
            continue;
        }
        CatalogAsset asset{};
        asset.area = area;
        asset.size = (int)archive->size();
        asset.entries = (int)toc.size();
        CopyText(asset.path, sizeof(asset.path), path);
        if (const bof3::EmiTocEntry* block_entry = FindEncounterBlockEntry(toc, archive->size());
            block_entry != nullptr)
        {
            CollectAreaEnemies(area, archive->data() + block_entry->data_offset, asset);
        }
        s_disc_assets.push_back(asset);
    }
}

int DevRoomAreaCount()
{
    return AREA_COUNT;
}

bool DevRoomArea(int index, runtime::DevRoomArea& out)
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

bool DevRoomScripted(int id, runtime::DevRoomEncounter& out)
{
    const auto row = ScriptedCatalogEntry(id);
    if (!row)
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

bool DevRoomFormation(int index, runtime::DevRoomFormation& out)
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

bool DevRoomItem(int category, int id, runtime::DevRoomItem& out)
{
    if (!ValidItemRecord(category, id))
    {
        return false;
    }
    out = {};
    out.category = category;
    out.id = id;
    int count = InventoryEdit(category, id, -1);
    count = std::max(count, 0);
    out.count = count;
    DecodeItemName(category, id, out.name, sizeof(out.name));
    return true;
}

int DevRoomAbilityCount()
{
    return ABILITY_COUNT;
}

bool DevRoomAbility(int id, runtime::DevRoomAbility& out)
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
    bof3::DecodeRecordName(const_cast<const u8*>(&ability.name[0]), ABILITY_NAME_LENGTH, out.name,
                           sizeof(out.name));
    return true;
}

int DevRoomCharacterCount()
{
    return CHAR_INDEX_COUNT;
}

bool DevRoomCharacter(int index, runtime::DevRoomCharacter& out)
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

bool DevRoomBattleState(runtime::DevRoomBattleState& out)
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

int DevRoomBattleSlots(runtime::DevRoomBattleSlot* out, int capacity)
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
        runtime::DevRoomBattleSlot& row = out[count++];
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
        runtime::DevRoomBattleSlot& row = out[count++];
        row = {};
        row.slot = BATTLE_PARTY_CHARACTERS_COUNT + i;
        row.party = false;
        row.hp = (int)enemy.hp;
        row.max_hp = (int)enemy.stats.max_hp;
        row.ap = (int)enemy.ap;
        row.max_ap = (int)enemy.stats.max_ap;
        bof3::DecodeRecordName(enemy.name, ENEMY_NAME_LENGTH, row.name, sizeof(row.name));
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
    return InventoryEdit(category, item, count) >= 0;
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
    return PartyEditorSetLevel(character_index, level) != 0;
}

bool DevRoomJoinCharacter(int character_index)
{
    return QueueCharacter(character_index, PendingKind::Join);
}

bool DevRoomRemoveCharacter(int character_index)
{
    return QueueCharacter(character_index, PendingKind::Remove);
}

bool DevRoomSetEnemyHp(int enemy_slot, int hp)
{
    if (enemy_slot < 0 || std::cmp_greater_equal(enemy_slot, g_Battle.enemy_count) ||
        enemy_slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return false;
    }
    EnemyBattler& enemy = g_BattleEnemyBattlers[enemy_slot];
    hp = std::clamp(hp, 0, kDevMaxEnemyHp);
    enemy.hp = (u16)hp;
    return true;
}

bool DevRoomWarpAreaAt(int area, int x, int y)
{
    if (g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT || x < 0 || y < 0)
    {
        return false;
    }
    if (!Runtime().state.CanEnterAreaFromWorld(area))
    {
        core::Log::Warn("dev", "Blocked non-menu coordinate warp into Dev Room area {}", area);
        return false;
    }
    QueuePending(PendingKind::Return, area, 0, 0, 0);
    Runtime().pending.return_x = (x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    Runtime().pending.return_y = (y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    return true;
}

bool DevRoomSetEncounterSteps(int steps)
{
    if (steps < 0)
    {
        return false;
    }
    g_ScenarioState.last_encounter_steps = static_cast<u16>(std::min(steps, kDevMaxEncounterSteps));
    return true;
}

bool DevRoomSetPartyStats(int character_index, int hp, int ap)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    Character& chr = g_SaveData.characters[character_index];
    if (hp >= 0)
    {
        chr.hp = static_cast<u16>(std::clamp(hp, 0, static_cast<int>(chr.stats.max_hp)));
    }
    if (ap >= 0)
    {
        chr.ap = static_cast<u16>(std::clamp(ap, 0, static_cast<int>(chr.stats.max_ap)));
    }
    SyncCharacterMirror(character_index);
    return true;
}

bool DevRoomSetZenny(int amount)
{
    if (amount < 0)
    {
        return false;
    }
    PartyEditorWriteZenny(std::min(static_cast<unsigned>(amount), kDevZennyMax));
    return true;
}

bool DevRoomSetBattleAllEnemiesHp(int hp)
{
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.enemy_count <= 0)
    {
        return false;
    }
    const u16 clamped = static_cast<u16>(std::clamp(hp, 0, kDevMaxEnemyHp));
    const int count = std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        g_BattleEnemyBattlers[slot].hp = clamped;
    }
    return true;
}

bool DevRoomSetBattlePartyFull()
{
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        return false;
    }
    const int count = std::clamp(static_cast<int>(g_Game.party_size), 1, PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        Character& chr = g_Game.members[slot].chr;
        if (chr.stats.max_hp > 0)
        {
            chr.hp = chr.stats.max_hp;
            chr.ap = chr.stats.max_ap;
        }
    }
    return true;
}

int DevRoomEnemyCount()
{
    return (int)EnemyCatalog().size();
}

bool DevRoomEnemy(int index, runtime::DevRoomEnemy& out)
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
    return SHOP_COUNT;
}

bool DevRoomShop(int index, runtime::DevRoomShop& out)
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

int DevRoomShopStock(int shop, runtime::DevRoomShopItem* out, int capacity)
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
        runtime::DevRoomShopItem& row = out[filled++];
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
        if (InventoryEdit(category, id, amount) < 0)
        {
            return false;
        }
    }
    return true;
}

int DevRoomMasterCount()
{
    return MASTER_COUNT;
}

bool DevRoomMaster(int index, runtime::DevRoomMaster& out)
{
    if (index < 0 || index >= MASTER_COUNT)
    {
        return false;
    }
    out = {};
    const DevMasterCatalog& row = kDevMasters[index];
    out.id = index;
    out.hp_bonus = row.bonus.hp;
    out.ap_bonus = row.bonus.ap;
    out.power_bonus = row.bonus.power;
    out.defense_bonus = row.bonus.defense;
    out.agility_bonus = row.bonus.agility;
    out.intelligence_bonus = row.bonus.intelligence;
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
    PartyEditorSnapshot snapshot{};
    if (PartyEditorRead(character_index, &snapshot) == 0)
    {
        return false;
    }
    PartyEditorEdit edit{};
    edit.base_hp = snapshot.base_hp;
    edit.base_ap = snapshot.base_ap;
    edit.base_power = snapshot.base_power;
    edit.base_defense = snapshot.base_defense;
    edit.base_agility = snapshot.base_agility;
    edit.base_intelligence = snapshot.base_intelligence;
    edit.master_id = master_id;
    edit.master_level = snapshot.level;
    return PartyEditorWrite(character_index, &edit) != 0;
}

bool DevRoomLearnMasterSkills(int character_index, int master_id)
{
    if (character_index < 0 || character_index >= CHAR_INDEX_COUNT || master_id < 0 ||
        master_id >= MASTER_COUNT)
    {
        return false;
    }
    const DevMasterCatalog& row = kDevMasters[master_id];
    return std::ranges::all_of(row.skill_ability,
                               [character_index](int ability)
                               {
                                   return ability <= 0 || ability >= ABILITY_COUNT ||
                                          LearnAbilityFor(character_index, ability);
                               });
}

int DevRoomZenny()
{
    return (int)PartyEditorReadZenny();
}

int DevRoomAssetCount()
{
    return (int)s_disc_assets.size();
}

bool DevRoomAsset(int index, runtime::DevRoomAsset& out)
{
    if (index < 0 || std::cmp_greater_equal(index, s_disc_assets.size()))
    {
        return false;
    }
    const CatalogAsset& row = s_disc_assets[(std::size_t)index];
    out = {};
    out.area = row.area;
    out.size = row.size;
    out.entries = row.entries;
    out.enemies = row.enemies;
    CopyText(out.path, sizeof(out.path), row.path);
    return true;
}

void EnsurePartySnapshot()
{
    if (s_party_snapshot.valid)
    {
        return;
    }
    std::memcpy(s_party_snapshot.characters, g_SaveData.characters, sizeof(g_SaveData.characters));
    s_party_snapshot.party = g_SaveData.party;
    s_party_snapshot.zenny = g_SaveData.zenny;
    s_party_snapshot.found_genes = g_SaveData.found_genes;
    s_party_snapshot.valid = true;
}

bool DevRoomHasPartySnapshot()
{
    return s_party_snapshot.valid;
}

bool LoadEnemyRecordFromArea(const CatalogEnemy& cat, Enemy& out)
{
    std::vector<bof3::EmiTocEntry> toc;
    const auto archive = LoadAreaArchive(cat.area, toc);
    if (!archive)
    {
        return false;
    }
    const bof3::EmiTocEntry* block = FindEncounterBlockEntry(toc, archive->size());
    if (block == nullptr || cat.slot < 0 || cat.slot >= kDevEnemyRecordSlots)
    {
        return false;
    }
    const u8* enemies_src = archive->data() + block->data_offset + kDevEncounterEnemiesOffset;
    std::memcpy(&out, enemies_src + (static_cast<std::size_t>(cat.slot) * sizeof(Enemy)),
                sizeof(Enemy));
    return true;
}

void ApplyCustomEnemyOverrides(Enemy& enemy, int level_override, int hp_override)
{
    if (level_override > 0)
    {
        enemy.level = static_cast<u8>(std::clamp(level_override, 1, kMaxEnemyLevel));
    }
    if (hp_override > 0)
    {
        enemy.hp = static_cast<u16>(std::clamp(hp_override, 1, kDevMaxEnemyHp));
    }
}

int StageCustomSquad(const int* catalog_enemy_indices, int count, int level_override,
                     int hp_override, std::array<Enemy, ENCOUNTER_ENEMY_COUNT>& staged,
                     int& base_area)
{
    const int capped = std::min(count, ENCOUNTER_ENEMY_COUNT);
    int built_slots = 0;
    base_area = -1;
    for (int i = 0; i < capped; ++i)
    {
        const CatalogEnemy* cat = CurrentCatalogEnemy(catalog_enemy_indices[i]);
        if (cat == nullptr || !LoadEnemyRecordFromArea(*cat, staged[built_slots]))
        {
            continue;
        }
        ApplyCustomEnemyOverrides(staged[built_slots], level_override, hp_override);
        if (base_area < 0)
        {
            base_area = cat->area;
        }
        ++built_slots;
    }
    return built_slots;
}

bool BuildAndLaunchFormation0(const std::array<Enemy, ENCOUNTER_ENEMY_COUNT>& staged,
                              int built_slots)
{
    built_slots = std::clamp(built_slots, 0, static_cast<int>(staged.size()));
    for (int i = 0; i < built_slots; ++i)
    {
        ENCOUNTER_ENEMIES[i] = staged[i];
    }
    constexpr u8 kEmptyFormationSlot = std::numeric_limits<u8>::max();
    std::memset(ENCOUNTER_FORMATIONS[0].enemies, kEmptyFormationSlot,
                sizeof(ENCOUNTER_FORMATIONS[0].enemies));
    for (int i = 0; i < built_slots; ++i)
    {
        ENCOUNTER_FORMATIONS[0].enemies[i] = static_cast<u8>(i);
    }
    return LaunchSanctuaryGroup(0);
}

bool DevRoomFightCustomSquad(const int* catalog_enemy_indices, int count, int level_override,
                             int hp_override)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        catalog_enemy_indices == nullptr || count <= 0 ||
        Runtime().pending.kind != PendingKind::None ||
        (g_AreaWalkFlags & AREA_WALK_TRANSITION) != 0U ||
        Runtime().state.map_state != layout::MapBuildState::Ready ||
        g_AreaMap.cell_codes == nullptr)
    {
        return false;
    }
    std::array<Enemy, ENCOUNTER_ENEMY_COUNT> staged{};
    int base_area = -1;
    const int built_slots = StageCustomSquad(catalog_enemy_indices, count, level_override,
                                             hp_override, staged, base_area);
    if (built_slots == 0 || !LoadEncounterBlockIntoRam(base_area))
    {
        return false;
    }
    return BuildAndLaunchFormation0(staged, built_slots);
}

bool DevRoomDiagnostics(runtime::DevRoomDiagnostics& out)
{
    out = {};
    out.field = g_GameMode == GAME_MODE_FIELD;
    out.in_world_room = (int)g_GameAreaId == kDevRoomAreaID;
    out.area = (int)g_GameAreaId;
    out.mode = (int)g_GameMode;
    out.request = (int)g_GameRequest;
    out.scenario = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.scenario_id));
    out.step = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.step));
    out.sub_step = (int)g_ScenarioState.sub_step;
    out.map_width = (int)g_AreaMapBundle.width;
    out.map_height = (int)g_AreaMapBundle.height;
    out.actors_active = 0;
    for (int i = 0; i < ACTOR_COUNT; ++i)
    {
        if ((g_Actors[i].header.flags & ACTOR_FLAG_IN_USE) != 0)
        {
            ++out.actors_active;
        }
    }
    out.party_size = (int)g_Game.party_size;
    out.encounter_steps = (int)g_EncounterSteps;
    out.camera_x = (int)g_AreaCamera.x;
    out.camera_y = (int)g_AreaCamera.y;
    out.camera_angle_y = (int)g_AreaCamera.angle.vy;
    out.scroll_x = (int)g_AreaCamera.scroll_x.fixed;
    out.scroll_y = (int)g_AreaCamera.scroll_y.fixed;
    out.bgm = (int)g_SaveData.snd_bgm_id;
    CopyText(out.disc_serial, sizeof(out.disc_serial), s_disc_serial);
    CopyText(out.disc_text, sizeof(out.disc_text), s_disc_text);
    return true;
}
} // namespace

std::optional<ScriptedEncounterRef> ScriptedCatalogEntry(int encounter) noexcept
{
    if (encounter <= 0 || encounter >= BATTLE_ENC_COUNT)
    {
        return std::nullopt;
    }
    return kDevScriptedEncounters[encounter - 1];
}

namespace
{
constexpr int kCell = 1 << kDevPositionFixedShift;
constexpr int kHalfCell = kCell / 2;
constexpr std::size_t kEastPlatform = 4;
constexpr std::size_t kWestPlatform = 3;

BattleEntries ReadBattleActors(int area)
{
    std::vector<EmiTocEntry> toc;
    const auto archive = LoadAreaArchive(area, toc);
    if (archive)
    {
        for (const auto& row : toc)
        {
            if (row.type == 0 && row.load_arg == kFieldSetupProgram)
            {
                return FieldBattleEntries(*FieldDisc(), static_cast<unsigned>(area),
                                          std::span(*archive).subspan(row.data_offset, row.size));
            }
        }
    }
    return {};
}

// These stand-ins are replaced by the corresponding fighters in the retail script.
// Keep spectators and noncombat props from the same field.
bool IsIntroActor(const Actor& actor, int encounter, const BattleEntries& entries)
{
    if (!ACTOR_IN_USE(actor))
    {
        return false;
    }
    if (g_GameAreaId == AREA_ID_BEYD_TRAINING)
    {
        return Area_GetSceneActorDefId(actor.script_section) == entries[0].scene;
    }
    constexpr int kGarrAnnouncer = 233;
    constexpr int kMcNeilHost = 130;
    return (encounter == BATTLE_ENC_CONTEST_GARR &&
            Area_GetSceneActorDefId(actor.script_section) == kGarrAnnouncer) ||
           (encounter == BATTLE_ENC_KASSEN &&
            Area_GetSceneActorDefId(actor.script_section) == kMcNeilHost);
}

void PrepareScriptedActors(int encounter, const BattleEntries& entries)
{
    constexpr u8 kBattleRole = 7;
    const auto& row = s_BattleEncounters[encounter];
    const auto& form = ENCOUNTER_FORMATIONS[row.enemy_group];
    const int count = static_cast<int>(
        std::ranges::count_if(form.enemies, [](u8 id) { return id < kDevEnemyRecordSlots; }));
    // Battle_FindActorEntry scans the first ACTOR_COUNT rows by role, including hidden actors.
    // Replace stale roles from a different branch without displacing audience or scenery.
    auto actors = std::span(g_Actors).first<ACTOR_COUNT>();
    for (auto& actor : actors)
    {
        if (actor.vars[3] == kBattleRole || IsIntroActor(actor, encounter, entries))
        {
            actor = {};
        }
        // The direct duel skips the transformation that dismisses the field cast.
        // Zone 5's flame effects live in the separate spawned actor pool.
        else if (encounter == BATTLE_ENC_GAIST && ACTOR_IN_USE(actor))
        {
            actor.header.flags |= ACTOR_FLAG_HIDDEN;
        }
    }
    auto* previous = g_Self;
    auto* current = g_CurrentActor;
    int offset = (count * (count - 1)) / 2;
    int created = 0;
    // Most enemies can keep the authored mark within four cells of the line.
    // The rescue needs extra space around Nina, who occupies a third enemy slot.
    const int tolerance = (encounter == BATTLE_ENC_BALIO_SUNDER_RESCUE ? 3 : 4) * kCell;
    static_assert(std::size(BattleEntries{}) == ENCOUNTER_ENEMY_COUNT);
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        const auto& entry = entries[i];
        if (form.enemies[i] >= kDevEnemyRecordSlots || entry.scene == 0)
        {
            continue;
        }
        const auto& placement = s_EncounterEnemyOffsets[offset++];
        int axis_x = placement.x + 5 * kCell;
        int axis_y = placement.y;
        for (auto dir = g_Battle.scroll_dir; dir != 0; dir = (dir + 1) % 4)
        {
            const int prior = axis_x;
            axis_x = axis_y;
            axis_y = -prior;
        }
        int x = entry.half_x * kHalfCell;
        int y = entry.half_y * kHalfCell;
        if (g_GameAreaId == AREA_ID_CONTEST_FIRST_FIGHT)
        {
            // The western Dodai carries the opponent. Its eastern twin carries the party.
            const auto& platform = entries[i == kEastPlatform ? kEastPlatform : kWestPlatform];
            x = platform.half_x * kHalfCell;
            y = platform.half_y * kHalfCell;
        }
        else if (encounter != BATTLE_ENC_GAIST &&
                 (std::abs(x - g_EncounterOriginX - axis_x) > tolerance ||
                  std::abs(y - g_EncounterOriginY - axis_y) > tolerance))
        {
            x = g_EncounterOriginX + axis_x;
            y = g_EncounterOriginY + axis_y;
        }
        const auto free =
            std::ranges::find_if(actors, [](const auto& actor)
                                 { return (actor.header.flags & ACTOR_FLAG_IN_USE) == 0; });
        if (free == actors.end())
        {
            break;
        }
        auto& a = *free;
        a = {};
        g_Self = reinterpret_cast<Self*>(&a);
        g_CurrentActor = &a;
        Actor_ResetMotion();
        if (Area_SceneSelectRecord(entry.scene))
        {
            continue;
        }
        a.header.flags = ACTOR_FLAG_IN_USE;
        a.vars[3] = kBattleRole;
        a.fish_row = static_cast<u8>(i);
        a.script_record = GAME_NONE;
        a.pos.x.fixed = x;
        a.pos.y.fixed = y;
        // The Dodai stand in the lava. Their raised collision tiles support the riders.
        const bool platform = g_GameAreaId == AREA_ID_CONTEST_FIRST_FIGHT && i >= kWestPlatform;
        a.pos.z.fixed = platform ? 0 : Area_HeightSample(x, y) * kCell;
        a.direction = static_cast<u8>((7 + 2 * g_Battle.scroll_dir) % 8);
        Script_DispatchSelector(a.direction);
        // The copied battler must remain targetable. Its placeholder sprite
        // would otherwise overlap the tripod already present on the map.
        if (encounter == BATTLE_ENC_GAIST &&
            ENCOUNTER_ENEMIES[form.enemies[i]].enemy_id.byte.type == ENEMY_ID_TORCH)
        {
            a.header.flags |= ACTOR_FLAG_HIDDEN;
        }
        ++created;
    }
    g_Self = previous;
    g_CurrentActor = current;
    core::Log::Info("dev", "Staged {} actor(s) for scripted encounter {}", created, encounter);
}

} // namespace

void PlacePartyForWarp()
{
    const bool staged = Runtime().pending.stage_preview;
    if (staged && g_GameAreaId == AREA_ID_ZIG_BOAT_ARRIVAL)
    {
        // The script supplies the ship and passenger positions.
        return;
    }
    const int width = g_AreaMapBundle.width;
    const int height = g_AreaMapBundle.height;
    const auto* view = std::ranges::find(kFieldViews, g_GameAreaId, &FieldView::area);
    GridPoint anchor{width / 2, height / 2};
    if (view != std::end(kFieldViews) && (staged || !view->scene))
    {
        anchor = {view->x, view->y};
    }
    if (staged)
    {
        const auto* stage = std::ranges::find(kStageOverlooks, g_GameAreaId, &FieldView::area);
        if (stage != std::end(kStageOverlooks))
        {
            anchor = {stage->x, stage->y};
        }
    }
    if (g_GameAreaId >= AREA_ID_FAIRY_VILLAGE_DOLPHIN && g_GameAreaId <= AREA_ID_FAIRY_VILLAGE_185)
    {
        anchor = {36, 30};
    }
    static constexpr auto center = [](int cell) { return cell * kCell + kDevAreaSafeCellFraction; };
    const auto floor = [](int x, int y) -> std::optional<int>
    {
        if (!SafeCellPassable(x, y, g_AreaMapBundle.width, g_AreaMapBundle.height) ||
            AREA_MAP_GRID_ROW(y)[x] == 0)
        {
            return {};
        }
        return Area_HeightRead(center(x), center(y));
    };
    const int count = std::clamp<int>(g_Game.party_size, 1, PARTY_SLOT_COUNT);
    const bool cinematic = staged && view != std::end(kFieldViews) && view->scene;
    auto line = cinematic ? FieldLine{} : ResolveFieldLine(anchor, width, height, count, floor);
    if (staged)
    {
        const auto height_at = [](int x, int y) -> std::optional<int>
        {
            // Height interpolation needs the neighboring row and column.
            if (x < 0 || y < 0 || x + 1 >= g_AreaMapBundle.width || y + 1 >= g_AreaMapBundle.height)
            {
                return {};
            }
            return Area_HeightRead(center(x), center(y));
        };
        line = ClearStageLine(line, count, floor, height_at);
    }
    if (line.lead.x >= 0)
    {
        for (int i = 0; i < count; ++i)
        {
            auto& pos = g_Game.members[i].pos;
            pos.x.fixed = center(line.lead.x + i * line.step.x);
            pos.y.fixed = center(line.lead.y + i * line.step.y);
            pos.z.fixed = Area_HeightRead(pos.x.fixed, pos.y.fixed) * kCell;
        }
        g_AreaScrollTargetX = g_Game.members[0].pos.x.fixed;
        g_AreaScrollTargetY = g_Game.members[0].pos.y.fixed;
    }
    else if (cinematic && anchor.x < width && anchor.y < height)
    {
        // The script supplies the visible actors on these non-walkable sets.
        PlacePartyAtFixedCell(anchor.x, anchor.y);
        Party_BattlersHide();
    }
    else
    {
        PlacePartyOnSafeCell();
    }
    Area_InitMapRenderer();
    if (g_GameAreaId == AREA_ID_TITLE_INTRO || g_GameAreaId == AREA_ID_LOOP_ELEVATOR)
    {
        g_AreaCameraAngle.vx = 256;
        g_AreaCameraAngle.vy = 0;
        g_AreaCameraAngle.vz = 0;
        g_AreaCameraOffsetZ = 256;
    }
}

void StartScriptedPreview(const ScriptedEncounterRef& fight)
{
    const int encounter = fight.id;
    auto entries = ReadBattleActors(g_GameAreaId);

    if (encounter == BATTLE_ENC_GARR_ANGEL_TOWER)
    {
        constexpr std::uint16_t kAngelTowerGarr = 388;
        entries[0].scene = kAngelTowerGarr;
    }

    // Scripted fights skip the walk to the battle line. The first three
    // contests put the leader on the east platform after the room entry.
    const auto& east = entries[kEastPlatform];
    const bool mounted = fight.area == AREA_ID_CONTEST_FIRST_FIGHT && east.scene != 0;
    const auto line = encounter == BATTLE_ENC_CONTEST_EMITAI ? 201 : fight.x;
    const int x = mounted ? east.half_x * kHalfCell : static_cast<int>(line * kCell);
    const int y = mounted ? east.half_y * kHalfCell : static_cast<int>(fight.y * kCell);
    if (x > 0 && x < g_AreaMapBundle.width * kCell && y > 0 && y < g_AreaMapBundle.height * kCell)
    {
        SetPartyFixedPosition(x, y, Area_HeightRead(x, y) * kCell);
    }
    else
    {
        PlacePartyOnSafeCell();
    }
    const auto& shift = s_BattleScrollCellSteps[s_BattleEncounters[fight.scroll_mode].scroll_dir];
    g_AreaScrollTargetX += shift.x * kCell;
    g_AreaScrollTargetY += shift.y * kCell;
    Area_InitMapRenderer();
    g_AreaCameraOffsetY = fight.camera_y;
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, fight.scroll_mode);
    PrepareScriptedActors(encounter, entries);
    Game_BattleStartScripted(static_cast<u8>(encounter));
}

bool LoadSanctuaryArt(int room)
{
    static_assert(kCastleArea == AREA_ID_WYNDIA_CASTLE);
    static_assert(kMyriaRoomArea == AREA_ID_MYRIA_STATION_MYRIA_ROOM);
    return InstallFieldArt(SanctuaryTerrainArea(room), false, SanctuaryPaletteRows(room)) &&
           InstallFieldArt(SanctuaryActorArea(room), true);
}

bool InspectSanctuaryEnemy(int slot, runtime::DevRoomNpcAction action, char* result,
                           std::size_t cap)
{
    if (slot < 0 || slot >= kDevEnemyRecordSlots)
    {
        return false;
    }
    const auto& enemy = ENCOUNTER_ENEMIES[slot];
    std::string text;
    switch (action)
    {
    case runtime::DevRoomNpcAction::InspectStats:
        text = std::format("Lv {}  HP {}  AP {}  ATK {}  DEF {}  AGI {}  INT {}", enemy.level,
                           enemy.hp, enemy.ap, enemy.power, enemy.defense, enemy.agility,
                           enemy.intelligence);
        break;
    case runtime::DevRoomNpcAction::InspectDrops:
        for (const auto& drop : enemy.drops)
        {
            char name[runtime::kDevRoomNameChars]{};
            DecodeItemName(static_cast<s32>(drop.item) >> kItemDropCategoryShift,
                           static_cast<s32>(drop.item) & kItemDropIdMask, name, sizeof(name));
            if (name[0])
            {
                text += std::format("{}{}", text.empty() ? "" : ", ", name);
            }
        }
        if (text.empty())
        {
            text = "No item drops";
        }
        break;
    case runtime::DevRoomNpcAction::InspectResistances:
    {
        const auto& r = enemy.resistances;
        text = std::format("Fire{} Ice{} Bolt{} Earth{} Wind{} Holy{} Psi{} Ail{} KO{}", r[0], r[1],
                           r[2], r[3], r[4], r[5], r[6], r[7], r[8]);
        break;
    }
    default:
        return false;
    }
    CopyText(result, cap, text.c_str());
    return true;
}

bool LoadEncounterBlockIntoRam(int area)
{
    std::vector<bof3::EmiTocEntry> toc;
    const auto archive = LoadAreaArchive(area, toc);
    if (!archive)
    {
        return false;
    }
    const bof3::EmiTocEntry* block = FindEncounterBlockEntry(toc, archive->size());
    if (block == nullptr)
    {
        return false;
    }
    const u8* src = archive->data() + block->data_offset;
    std::memcpy(ENCOUNTER_FORMATIONS, src,
                static_cast<std::size_t>(kDevFormationSlots) * sizeof(EncounterFormation));
    std::memcpy(ENCOUNTER_ENEMIES, src + kDevEncounterEnemiesOffset,
                static_cast<std::size_t>(kDevEnemyRecordSlots) * sizeof(Enemy));
    return true;
}

void ClearCatalogCaches()
{
    s_live_enemies.clear();
    s_live_enemy_area.reset();
}

void ResetPartySnapshot()
{
    s_party_snapshot = {};
}

bool DevRoomRestorePartySnapshot()
{
    if (!s_party_snapshot.valid)
    {
        return false;
    }
    std::memcpy(g_SaveData.characters, s_party_snapshot.characters, sizeof(g_SaveData.characters));
    g_SaveData.party = s_party_snapshot.party;
    g_SaveData.zenny = s_party_snapshot.zenny;
    g_SaveData.found_genes = s_party_snapshot.found_genes;
    (void)bof3::PartyLineupSync::RebuildFromSaveParty(g_GameMode == GAME_MODE_BATTLE);
    s_party_snapshot.valid = false;
    return true;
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
    PartyEditorWriteZenny(kDevZennyMax);
    return true;
}

bool DevRoomUnlockGenes()
{
    g_SaveData.found_genes = (u32)kDevGenesMask;
    return true;
}

bool DevRoomGiveAllItems()
{
    for (int category = ITEM_CATEGORY_ITEM; category <= ITEM_CATEGORY_VITAL; ++category)
    {
        const int limit = ItemCategoryLimit(category);
        for (int id = 1; id < limit; ++id)
        {
            const int count = category == ITEM_CATEGORY_VITAL ? 1 : kDevMaxItemCount;
            if (InventoryEdit(category, id, count) < 0)
            {
                return false;
            }
        }
    }
    return true;
}

bool DevRoomSetBgm(int bgm_id)
{
    if (bgm_id < 0 || (bgm_id >= BGM_TRACK_COUNT && bgm_id != BGM_NONE))
    {
        return false;
    }
    if (bgm_id == BGM_NONE)
    {
        Runtime().loading_bgm = false;
        if (g_SaveData.snd_bgm_id != BGM_NONE)
        {
            SND_BGMFadeOut(g_SaveData.snd_bgm_id, 0, // NOLINT(misc-include-cleaner)
                           BGM_CUE_SHAPE_DEFAULT);
            g_SaveData.snd_bgm_id = BGM_NONE;
        }
    }
    else
    {
        if (g_GameMode != GAME_MODE_FIELD || !EMI_IsReady())
        {
            return false;
        }
        // The overlay runs outside the game thread. Complete the bank load in DevRoomTick.
        Runtime().loading_bgm = SND_BGMRequest(bgm_id);
        if (!Runtime().loading_bgm)
        {
            SND_BGMPlay(bgm_id, BGM_CUE_LEVEL_DEFAULT, BGM_CUE_SHAPE_DEFAULT);
        }
    }
    Runtime().active_bgm_id = bgm_id;
    return true;
}

void PrepareDummyParty()
{
    // Only the machine bookmark owns this loadout. Keep the manual party snapshot intact.
    constexpr int kRevengeLevel = 99;
    for (int i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        auto& chr = g_SaveData.characters[i];
        if (chr.character_id == CHAR_ID_BLANK)
        {
            continue;
        }
        chr.status &= ~(STATUS_KO | STATUS_AILMENT_MASK);
        if (chr.level < kRevengeLevel)
        {
            (void)DevRoomSetLevel(i, kRevengeLevel);
        }
        if (chr.character_id == CHAR_ID_RYU_YOUNG || chr.character_id == CHAR_ID_RYU_ADULT)
        {
            for (auto ability :
                 {ABILITY_ACCESSION, ABILITY_SUPER_COMBO, ABILITY_FLARE, ABILITY_KYRIE})
            {
                (void)LearnAbilityFor(i, ability);
            }
        }
        SyncCharacterMirror(i);
    }
    (void)DevRoomUnlockGenes();
    (void)DevRoomHealParty();
}

bool DevRoomApplyTestLoadout(int loadout_index)
{
    if (loadout_index < 0 || std::cmp_greater_equal(loadout_index, layout::TestLoadouts().size()))
    {
        return false;
    }
    EnsurePartySnapshot();
    const layout::DevRoomTestLoadoutSpec& spec =
        layout::TestLoadouts()[static_cast<std::size_t>(loadout_index)];
    for (int i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        if (g_SaveData.characters[i].character_id != CHAR_ID_BLANK)
        {
            (void)DevRoomSetLevel(i, spec.level);
        }
    }
    if (spec.unlock_genes)
    {
        (void)DevRoomUnlockGenes();
    }
    if (spec.status_kit)
    {
        GrantQuickTestKit();
    }
    (void)DevRoomHealParty();
    return true;
}

void GrantQuickTestKit()
{
    constexpr int kQuickKitItemCount = 10;
    constexpr int kQuickKitStack = 99;
    for (int id = 1; id <= kQuickKitItemCount; ++id)
    {
        if (ValidItemRecord(ITEM_CATEGORY_ITEM, id))
        {
            (void)InventoryEdit(ITEM_CATEGORY_ITEM, id, kQuickKitStack);
        }
    }
    (void)DevRoomHealParty();
}

void BindCatalogServices(runtime::DevRoom& services)
{
    services.area_count = &DevRoomAreaCount;
    services.area = &DevRoomArea;
    services.scripted_count = &DevRoomScriptedCount;
    services.scripted = &DevRoomScripted;
    services.formation_count = &DevRoomFormationCount;
    services.formation = &DevRoomFormation;
    services.item_count = &DevRoomItemCount;
    services.item = &DevRoomItem;
    services.ability_count = &DevRoomAbilityCount;
    services.ability = &DevRoomAbility;
    services.character_count = &DevRoomCharacterCount;
    services.character = &DevRoomCharacter;
    services.battle_state = &DevRoomBattleState;
    services.battle_slots = &DevRoomBattleSlots;
    services.warp_area = &DevRoomWarpArea;
    services.fight_formation = &DevRoomFightFormation;
    services.fight_encounter = &DevRoomFightEncounter;
    services.give_item = &DevRoomGiveItem;
    services.give_all_items = &DevRoomGiveAllItems;
    services.learn_ability = &LearnAbilityFor;
    services.equip_ability = &DevRoomEquipAbility;
    services.clear_abilities = &DevRoomClearAbilities;
    services.clear_skill_note = &DevRoomClearSkillNote;
    services.set_level = &DevRoomSetLevel;
    services.join_character = &DevRoomJoinCharacter;
    services.remove_character = &DevRoomRemoveCharacter;
    services.heal_party = &DevRoomHealParty;
    services.max_zenny = &DevRoomMaxZenny;
    services.unlock_genes = &DevRoomUnlockGenes;
    services.set_enemy_hp = &DevRoomSetEnemyHp;
    services.refill_party_ap = &DevRoomRefillPartyAp;
    services.load_catalog = &LoadDiscCatalog;
    services.enemy_count = &DevRoomEnemyCount;
    services.enemy = &DevRoomEnemy;
    services.shop_count = &DevRoomShopCount;
    services.shop = &DevRoomShop;
    services.shop_stock = &DevRoomShopStock;
    services.give_shop_stock = &DevRoomGiveShopStock;
    services.master_count = &DevRoomMasterCount;
    services.master = &DevRoomMaster;
    services.set_master = &DevRoomSetMaster;
    services.learn_master_skills = &DevRoomLearnMasterSkills;
    services.zenny = &DevRoomZenny;
    services.asset_count = &DevRoomAssetCount;
    services.asset = &DevRoomAsset;
    services.diagnostics = &DevRoomDiagnostics;
    services.warp_area_at = &DevRoomWarpAreaAt;
    services.set_bgm = &DevRoomSetBgm;
    services.set_encounter_steps = &DevRoomSetEncounterSteps;
    services.set_party_stats = &DevRoomSetPartyStats;
    services.set_zenny = &DevRoomSetZenny;
    services.set_battle_all_enemies_hp = &DevRoomSetBattleAllEnemiesHp;
    services.set_battle_party_full = &DevRoomSetBattlePartyFull;
    services.apply_test_loadout = &DevRoomApplyTestLoadout;
    services.restore_party_snapshot = &DevRoomRestorePartySnapshot;
    services.has_party_snapshot = &DevRoomHasPartySnapshot;
    services.fight_custom_squad = &DevRoomFightCustomSquad;
}

} // namespace bof3::detail
