#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{
class IDiscSource;
}

namespace runtime
{

inline constexpr std::size_t kDevRoomNameMax = 48;
inline constexpr int kDevRoomFormationCount = 8;
inline constexpr int kDevRoomNameChars = 16;
inline constexpr int kDevRoomMasterSkillCount = 6;

inline constexpr int kDevRoomGrandHallID = 0;
inline constexpr int kDevRoomCustomIDBase = 100;
inline constexpr std::uint32_t kDevRoomDefaultAccentRgba = 0x52B5D9FFU;
inline constexpr std::uint32_t kDevRoomDefaultTileSwatch = 0x0F800000U;

// Explicit state-machine phase shared by the world Dev Room, HUD and workbench.
enum class DevRoomPhase : std::uint8_t
{
    Inactive = 0,
    GrandHall,
    SubRoom,
    BattlePreview,
    Transitioning,
};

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
    Actors,
    Sprites,
    Flags,
    Assets,
    Diagnostics,
    Extensions,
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

// A provider can place a physical station in the world room. `room` selects the
// hall (0 Control, 1 World, 2 Bestiary, 3 Inventory, 4 Training); `x` and `y`
// are cells in the 80x80 Dev Room map. Stepping on the station calls `invoke`;
// without an invoke callback the matching Dev Room hall opens.
struct DevRoomWorldStation
{
    const char* id = nullptr;
    int room = 0;
    int x = 0;
    int y = 0;
    const char* label = nullptr;
    const char* detail = nullptr;
    void* context = nullptr;
    bool (*invoke)(void* context, char* result, std::size_t result_cap) = nullptr;
};

struct DevRoomWorldExtension
{
    const char* name = nullptr;
    void* context = nullptr;
    int (*count)(void* context) = nullptr;
    bool (*station)(void* context, int index, DevRoomWorldStation& out) = nullptr;
};

bool DevRoomRegisterWorldExtension(const DevRoomWorldExtension* extension);
void DevRoomUnregisterWorldExtension(const DevRoomWorldExtension* extension);
void DevRoomClearWorldExtensions();

// Data-driven custom room descriptor for the Modder Sandbox registry.
// Custom rooms must use ids >= kDevRoomCustomIdBase. Strings are borrowed and
// must remain valid while registered; session reset clears registrations.
// Uses void* + fn-ptr to match DevRoomExtension across the cross-module ABI (no STL types).
struct DevRoomCustomRoom
{
    int id = 0;
    const char* name = nullptr;
    const char* subtitle = nullptr;
    int home_wing = 8;
    int workbench_room = 1;
    int default_tab = static_cast<int>(DevRoomTab::Extensions);
    std::uint32_t accent_rgba = kDevRoomDefaultAccentRgba;
    std::uint32_t tile_color = kDevRoomDefaultTileSwatch;
    void* context = nullptr;
    bool (*on_enter)(void* context, char* result, std::size_t result_cap) = nullptr;
};

// Data-driven station descriptor targeting either the Grand Hall (room_id = 0)
// or a built-in/custom content room. Negative (x, y) coordinates auto-slot cleanly.
// Uses void* + fn-ptr to match DevRoomWorldExtension across the cross-module ABI.
struct DevRoomCustomStation
{
    const char* id = nullptr;
    int room_id = kDevRoomGrandHallID;
    int x = -1;
    int y = -1;
    int workbench_room = 0;
    int default_tab = static_cast<int>(DevRoomTab::Extensions);
    const char* label = nullptr;
    const char* detail = nullptr;
    std::uint32_t accent_rgba = kDevRoomDefaultAccentRgba;
    void* context = nullptr;
    bool (*invoke)(void* context, char* result, std::size_t result_cap) = nullptr;
};

bool DevRoomRegisterCustomRoom(const DevRoomCustomRoom* room);
void DevRoomUnregisterCustomRoom(const DevRoomCustomRoom* room);
void DevRoomClearCustomRooms();

bool DevRoomRegisterStation(const DevRoomCustomStation* station);
void DevRoomUnregisterStation(const DevRoomCustomStation* station);
void DevRoomClearCustomStations();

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

struct DevRoomActor
{
    int index;
    bool party;
    bool in_use;
    bool hidden;
    int flags;
    int active_flags;
    int interaction_flags;
    int option_flags;
    int mode;
    int direction;
    int sheet_page;
    int sheet_row;
    int clut;
    int palette_mode;
    int mirror;
    int x;
    int y;
    int z;
    int script_section;
    int script_index;
    int script_record;
    int callback_index;
    int message_id;
    int action_index;
    char name[kDevRoomNameChars];
};

struct DevRoomFlag
{
    int kind;
    int group;
    int bit;
    bool value;
    char group_name[kDevRoomNameMax];
    char label[kDevRoomNameMax];
};

struct DevRoomScenarioState
{
    int scenario_id;
    int flags;
    int mode;
    int step;
    int sub_step;
    int timer;
    int last_encounter_steps;
};

struct DevRoomAsset
{
    int area;
    int size;
    int entries;
    int enemies;
    char path[kDevRoomNameMax];
};

struct DevRoomDiagnostics
{
    bool field;
    bool in_world_room;
    int area;
    int mode;
    int request;
    int scenario;
    int step;
    int sub_step;
    int map_width;
    int map_height;
    int actors_active;
    int party_size;
    int encounter_steps;
    int camera_x;
    int camera_y;
    int camera_angle_y;
    int scroll_x;
    int scroll_y;
    int bgm;
    char disc_serial[kDevRoomNameChars];
    char disc_text[kDevRoomNameMax];
};

inline constexpr int kDevRoomMaxHUDStations = 24;
inline constexpr int kDevRoomMaxHUDDoorways = 12;
inline constexpr int kDevRoomMaxNpcChoices = 4;
inline constexpr int kDevRoomNpcGreetingMax = 128;

enum class DevRoomNpcAction : std::uint8_t
{
    None = 0,
    SafeReturn,
    RestorePartySnapshot,
    FullHeal,
    MaxZenny,
    UnlockGenes,
    QuickTestKit,
    ApplyLoadout,
    OpenWorkbench,
    EnterBossColiseum,
    EnterBarracks,
    EnterWorkshop,
    EnterWorldGate,
    ReturnToPlaza,
};

struct DevRoomNpcDialog
{
    bool active = false;
    int npc_index = -1;
    char name[kDevRoomNameMax]{};
    char role[kDevRoomNameMax]{};
    char greeting[kDevRoomNpcGreetingMax]{};
    int choice_count = 0;
    char choice_labels[kDevRoomMaxNpcChoices][kDevRoomNameMax]{};
    int choice_actions[kDevRoomMaxNpcChoices]{};
    int choice_params[kDevRoomMaxNpcChoices]{};
};

struct DevRoomHUDStation
{
    int x = 0;
    int y = 0;
    int room = 0;
    bool is_modder = false;
    char label[kDevRoomNameMax]{};
    char detail[kDevRoomNameMax]{};
};

struct DevRoomHUDDoorway
{
    int x = 0;
    int y = 0;
    int target_room_id = kDevRoomGrandHallID;
    std::uint32_t accent_rgba = 0U;
    bool is_return = false;
    bool is_retail_preview = false;
    char label[kDevRoomNameMax]{};
};

struct DevRoomHUDSnapshot
{
    bool in_dev_room = false;
    int player_x = 0;
    int player_y = 0;
    int active_wing = -1;
    char wing_name[kDevRoomNameMax]{};
    std::uint32_t wing_color = 0U;
    int nearby_station_index = -1;
    char nearby_label[kDevRoomNameMax]{};
    char nearby_detail[kDevRoomNameMax]{};
    int return_pad_x = 0;
    int return_pad_y = 0;
    int station_count = 0;
    DevRoomHUDStation stations[kDevRoomMaxHUDStations]{};
    DevRoomPhase phase = DevRoomPhase::Inactive;
    int active_room_id = kDevRoomGrandHallID;
    int return_wing = -1;
    char room_name[kDevRoomNameMax]{};
    char room_subtitle[kDevRoomNameMax]{};
    bool has_return_doorway = false;
    int return_doorway_x = 0;
    int return_doorway_y = 0;
    int doorway_count = 0;
    DevRoomHUDDoorway doorways[kDevRoomMaxHUDDoorways]{};
    bool has_nearby_npc = false;
    int nearby_npc_index = -1;
    char nearby_npc_name[kDevRoomNameMax]{};
    char nearby_npc_role[kDevRoomNameMax]{};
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
    int (*actor_count)();
    bool (*actor)(int index, DevRoomActor& out);
    bool (*warp_party_to_actor)(int index);
    bool (*bring_actor_to_party)(int index);
    bool (*trigger_actor_interaction)(int index);
    bool (*set_actor_hidden)(int index, bool hidden);
    bool (*cycle_actor_sprite)(int index, int part, int delta);
    int (*flag_count)();
    bool (*flag)(int index, DevRoomFlag& out);
    bool (*set_flag)(int index, bool value);
    bool (*scenario_state)(DevRoomScenarioState& out);
    bool (*reset_scenario_step)();
    bool (*set_all_chests)(bool opened);
    bool (*set_all_search_spots)(bool found);
    int (*asset_count)();
    bool (*asset)(int index, DevRoomAsset& out);
    bool (*diagnostics)(DevRoomDiagnostics& out);
    bool (*enter_world_room)();

    bool (*exit_world_room)();

    // World-room extension providers and the UI open request raised by a
    // world-room station. `set_enabled` gates the physical entrance.
    int (*world_extension_count)();
    bool (*world_extension)(int index, DevRoomWorldExtension& out);
    int (*take_open_request)();
    void (*set_enabled)(bool enabled);

    bool (*register_extension)(const DevRoomExtension* extension) = nullptr;
    void (*unregister_extension)(const DevRoomExtension* extension) = nullptr;
    bool (*register_world_extension)(const DevRoomWorldExtension* extension) = nullptr;
    void (*unregister_world_extension)(const DevRoomWorldExtension* extension) = nullptr;

    // Extended testing and hall-introspection hooks (defaulted for ABI safety).
    bool (*warp_area_at)(int area, int x, int y) = nullptr;
    bool (*set_bgm)(int bgm_id) = nullptr;
    bool (*set_encounter_steps)(int steps) = nullptr;
    bool (*set_party_stats)(int character_index, int hp, int ap) = nullptr;
    bool (*set_zenny)(int amount) = nullptr;
    bool (*set_battle_all_enemies_hp)(int hp) = nullptr;
    bool (*set_battle_party_full)() = nullptr;
    int (*hall_station_count)() = nullptr;
    bool (*hall_station)(int index, DevRoomWorldStation& out) = nullptr;
    bool (*hud_snapshot)(DevRoomHUDSnapshot& out) = nullptr;

    // Content-room FSM, doorway navigation, and data-driven room/station registries.
    DevRoomPhase (*phase)() = nullptr;
    int (*active_room_id)() = nullptr;
    int (*room_count)() = nullptr;
    bool (*room_info)(int index, DevRoomCustomRoom& out) = nullptr;
    bool (*enter_room)(int room_id) = nullptr;
    bool (*return_to_hall)() = nullptr;
    int (*take_open_tab_request)() = nullptr;
    bool (*register_custom_room)(const DevRoomCustomRoom* room) = nullptr;
    void (*unregister_custom_room)(const DevRoomCustomRoom* room) = nullptr;
    bool (*register_station)(const DevRoomCustomStation* station) = nullptr;
    void (*unregister_station)(const DevRoomCustomStation* station) = nullptr;

    // Interactive Sanctuary NPC dialogue, curated test loadouts, custom squads, and safe exit.
    bool (*nearby_npc_dialog)(DevRoomNpcDialog& out) = nullptr;
    bool (*invoke_npc_choice)(int npc_index, int choice_index, char* result,
                              std::size_t result_cap) = nullptr;
    bool (*apply_test_loadout)(int loadout_index) = nullptr;
    bool (*restore_party_snapshot)() = nullptr;
    bool (*has_party_snapshot)() = nullptr;
    bool (*fight_custom_squad)(const int* catalog_enemy_indices, int count, int level_override,
                               int hp_override) = nullptr;
    bool (*return_to_saved_field)() = nullptr;
};

} // namespace runtime
