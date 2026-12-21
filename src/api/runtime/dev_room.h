#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{
class IDiscSource;
}

namespace machine
{

inline constexpr std::size_t kDevRoomNameMax = 48;
inline constexpr int kDevRoomFormationCount = 8;
inline constexpr int kDevRoomNameChars = 16;
inline constexpr int kDevRoomMasterSkillCount = 6;

// Stable tab order shared by the Dev Room UI, built-in catalogs and extensions.
enum class DevRoomTab : std::uint8_t
{
    Areas = 0,
    Battles,
    Bosses,
    Enemies,
    Items,
    Shops,
    Abilities,
    Masters,
    Party,
    Battle,
    Count,
};

// A native or content pack extension can contribute searchable rows and optional
// action buttons to any existing Dev Room tab. Register once from game-module
// setup or a native mod; unregister before unloading its code/strings.
// Strings are owned by the provider and must remain valid while registered.
// Session reset clears registrations so stale mod callbacks cannot survive reload.
struct DevRoomExtensionRecord
{
    const char* id = nullptr;
    int tab = 0;
    const char* label = nullptr;
    const char* summary = nullptr;
    const char* detail = nullptr;
    const char* action_label = nullptr;
    void* context = nullptr;
    // Returns true on success. Optional result text is copied into result.
    bool (*invoke)(void* context, int record_index, char* result, std::size_t result_cap) = nullptr;
};

struct DevRoomExtension
{
    const char* name = nullptr;
    void* context = nullptr;
    int (*count)(void* context) = nullptr;
    bool (*record)(void* context, int index, DevRoomExtensionRecord& out) = nullptr;
};

bool DevRoomRegisterExtension(const DevRoomExtension* extension);
void DevRoomUnregisterExtension(const DevRoomExtension* extension);
void DevRoomClearExtensions();

struct DevRoomArea
{
    int id;
    char name[kDevRoomNameMax];
};

struct DevRoomEncounter
{
    int id;
    int area;
    int boss_slot;
    char name[kDevRoomNameMax];
};

struct DevRoomFormation
{
    int index;
    int weight;
    int count;
    char enemies[kDevRoomFormationCount][kDevRoomNameChars];
};

struct DevRoomItem
{
    int category;
    int id;
    int count;
    char name[kDevRoomNameChars];
};

struct DevRoomAbility
{
    int id;
    int type;
    int element;
    int cost;
    int power;
    char name[kDevRoomNameChars];
};

struct DevRoomCharacter
{
    int index;
    int id;
    int level;
    int hp;
    int max_hp;
    int ap;
    int max_ap;
    bool active;
    char name[kDevRoomNameChars];
};

struct DevRoomBattleSlot
{
    int slot;
    bool party;
    int hp;
    int max_hp;
    int ap;
    int max_ap;
    char name[kDevRoomNameChars];
};

struct DevRoomBattleState
{
    bool active;
    int area;
    int encounter;
    int round;
    int party_count;
    int enemy_count;
};

struct DevRoomEnemy
{
    int id;
    int area;
    int slot;
    int formation;
    int level;
    int hp;
    int ap;
    int exp;
    int zenny;
    int power;
    int defense;
    int agility;
    int intelligence;
    char name[kDevRoomNameChars];
    char drop_name[kDevRoomNameChars];
};

struct DevRoomShop
{
    int id;
    int item_count;
    char name[kDevRoomNameMax];
};

struct DevRoomShopItem
{
    int category;
    int id;
    char name[kDevRoomNameChars];
};

struct DevRoomMaster
{
    int id;
    int hp_bonus;
    int ap_bonus;
    int power_bonus;
    int defense_bonus;
    int agility_bonus;
    int intelligence_bonus;
    int skill_count;
    int skill_level[kDevRoomMasterSkillCount];
    int skill_ability[kDevRoomMasterSkillCount];
    char name[kDevRoomNameChars];
};

struct DevRoom
{
    int (*area_count)();
    bool (*area)(int index, DevRoomArea& out);
    int (*scripted_count)();
    bool (*scripted)(int id, DevRoomEncounter& out);
    int (*formation_count)();
    bool (*formation)(int index, DevRoomFormation& out);
    int (*item_count)(int category);
    bool (*item)(int category, int id, DevRoomItem& out);
    int (*ability_count)();
    bool (*ability)(int id, DevRoomAbility& out);
    int (*character_count)();
    bool (*character)(int index, DevRoomCharacter& out);
    bool (*battle_state)(DevRoomBattleState& out);
    int (*battle_slots)(DevRoomBattleSlot* out, int capacity);
    bool (*warp_area)(int area);
    bool (*fight_formation)(int area, int formation);
    bool (*fight_encounter)(int encounter);
    bool (*give_item)(int category, int item, int count);
    bool (*give_all_items)();
    bool (*learn_ability)(int character_index, int ability_id);
    bool (*equip_ability)(int character_index, int ability_id);
    bool (*clear_abilities)(int character_index);
    bool (*clear_skill_note)();
    bool (*set_level)(int character_index, int level);
    bool (*join_character)(int character_index);
    bool (*remove_character)(int character_index);
    bool (*heal_party)();
    bool (*max_zenny)();
    bool (*unlock_genes)();
    bool (*set_enemy_hp)(int enemy_slot, int hp);
    bool (*refill_party_ap)();
    void (*reset)();

    // Additional entity catalogs and edits.
    void (*load_catalog)(psx::IDiscSource* disc);
    int (*enemy_count)();
    bool (*enemy)(int index, DevRoomEnemy& out);
    int (*shop_count)();
    bool (*shop)(int index, DevRoomShop& out);
    int (*shop_stock)(int shop, DevRoomShopItem* out, int capacity);
    bool (*give_shop_stock)(int shop);
    int (*master_count)();
    bool (*master)(int index, DevRoomMaster& out);
    bool (*set_master)(int character_index, int master_id);
    bool (*learn_master_skills)(int character_index, int master_id);
    int (*zenny)();
    int (*extension_count)();
    bool (*extension)(int index, DevRoomExtension& out);
};

} // namespace machine
