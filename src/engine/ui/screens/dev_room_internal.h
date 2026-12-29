#pragma once

// Private internal header shared across dev_room.cpp, dev_room_combat_tabs.cpp,
// and dev_room_world_tabs.cpp.

#include "engine/ui/screens/dev_room.h"
#include "sdk/runtime/dev_room.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
struct OverlayState;
}

namespace ui::detail
{

enum ActionID : std::uint8_t
{
    kActNone = 0,
    kActWarpArea,
    kActChoiceFormation,
    kActFightAreaFormation,
    kActFightBattleFormation,
    kActFightEncounter,
    kActWarpEncounterArea,
    kActFightEnemyFormation,
    kActWarpEnemyArea,
    kActGiveAll,
    kActGive1,
    kActGive10,
    kActGive99,
    kActClearItem,
    kActGiveShopStock,
    kActChoiceTarget,
    kActSetMaster,
    kActLearnMasterSkills,
    kActLearnAbility,
    kActEquipAbility,
    kActClearAbilities,
    kActClearSkillNote,
    kActHealParty,
    kActMaxZenny,
    kActUnlockGenes,
    kActSetLevel50,
    kActSetLevel99,
    kActSetLevel1,
    kActJoinCharacter,
    kActRemoveCharacter,
    kActRestorePartyHpAp,
    kActRefillPartyAp,
    kActAllEnemies1Hp,
    kActRestoreAllEnemies,
    kActEnemyHp1,
    kActEnemyHpMax,
    kActExtension,
    kActActorWarpParty,
    kActActorBring,
    kActActorInteract,
    kActActorToggleHidden,
    kActSpritePagePrev,
    kActSpritePageNext,
    kActSpriteRowPrev,
    kActSpriteRowNext,
    kActSpriteClutPrev,
    kActSpriteClutNext,
    kActSpritePalette,
    kActSpriteMirror,
    kActSpriteDirection,
    kActFlagSet,
    kActFlagClear,
    kActFlagToggle,
    kActScenarioReset,
    kActAllChestsOpen,
    kActAllChestsClear,
    kActAllSpotsFound,
    kActAllSpotsClear,
    kActAssetWarp,
    kActDiagRelocate,
    kActGoAssets,
    kActEnterWorldRoom,
    kActExitWorldRoom,
    kActBgmPrev,
    kActBgmNext,
    kActBgmStop,
    kActEncountersZero,
    kActEncountersNormal,
    kActZennyZero,
    kActZenny10k,
    kActPartyLowHp,
    kActWarpHub,
    kActReturnToHall,
    kActCycleBattleReveal,
    kActPreviewEffect,
};

enum class ActionResult : std::uint8_t
{
    Done = 0,
    Failed,
    Close,
};

struct RoomSubInfo
{
    const char* tab_name;
    const char* info;
};

inline constexpr std::size_t kRoomSubCapacity = 5U;
inline constexpr int kFormationSlotCount = runtime::kDevRoomFormationCount;
inline constexpr int kBattleSlotCapacity = 11;
inline constexpr int kShopStockLimit = 11;
inline constexpr int kDefaultCharacterSlots = 8;
inline constexpr int kDevRoomPageStep = 5;
inline constexpr std::size_t kDevRoomResultCap = 192U;
inline constexpr int kDevRoomGiveTen = 10;
inline constexpr int kDevRoomGiveMax = 255;
inline constexpr int kDevRoomLevelFifty = 50;
inline constexpr int kDevRoomLevelNinetyNine = 99;
inline constexpr unsigned char kSearchPrintableMin = 0x20U;
inline constexpr unsigned char kSearchPrintableMax = 0x7EU;
inline constexpr int kDrawAllLines = 999;
inline constexpr int kItemCategoryAccessory = 3;
inline constexpr int kItemCategoryVital = 4;
inline constexpr int kAbilityTypeMask = 3;
inline constexpr int kPaletteBits4 = 4;
inline constexpr int kPaletteBits8 = 8;
inline constexpr int kBytesPerKiB = 1024;
inline constexpr int kDiagRowRuntime = 0;
inline constexpr int kDiagRowScenarioCamera = 1;
inline constexpr int kDiagRowAreaActors = 2;
inline constexpr int kDiagRowDiscAssets = 3;
inline constexpr int kDiagRowBuildInfo = 5;
inline constexpr int kSpritePartPage = 0;
inline constexpr int kSpritePartRow = 1;
inline constexpr int kSpritePartClut = 2;
inline constexpr int kSpritePartPalette = 3;
inline constexpr int kSpritePartMirror = 4;
inline constexpr int kSpritePartDirection = 5;

struct RoomInfo
{
    const char* title;
    const char* short_label;
    const char* description;
    std::array<RoomSubInfo, kRoomSubCapacity> subs{};
    int sub_count = 0;
};

inline constexpr std::array<const char*, static_cast<std::size_t>(runtime::DevRoomTab::Count)>
    kTabNames = {
        "Areas", "Battles", "Bosses", "Enemies", "Items", "Shops",  "Abilities",   "Masters",
        "Party", "Battle",  "Actors", "Sprites", "Flags", "Assets", "Diagnostics", "Mods",
};

inline constexpr std::array<RoomInfo, static_cast<std::size_t>(DevRoomRoom::Count)> kRoomInfo = {{
    {"Control Room",
     "Battle · Actors · Sprites · Flags",
     "The cozy debugging den: live battles, area actors, sprite sheets and world flags all within "
     "arm's reach.",
     {{{"Battle", "Inspect live party and enemy slots; edit HP and restore the party."},
       {"Actors", "Active area NPCs and objects; inspect, hide, move and interact."},
       {"Sprites", "Party and field sprite sheets; cycle page, row, palette and facing."},
       {"Flags", "Scenario, event, search and chest flags for puzzle debugging."}}},
     4},
    {"World Hall",
     "Areas · Battles · Assets · Diagnostics · Mods",
     "Visit every retail area, launch local encounter formations, inspect disc assets and read "
     "live runtime state.",
     {{{"Areas", "Warp to any area and launch any of its local formations."},
       {"Battles", "Current area's formations with weights and enemy names."},
       {"Assets", "Browse scanned disc area archives and warp to their area."},
       {"Diagnostics", "Runtime, camera, map, scenario and disc diagnostics."},
       {"Mods", "Rows and actions contributed by registered mod extensions."}}},
     5},
    {"Bestiary Hall",
     "Enemies · Bosses",
     "Every area enemy template and every scripted boss battle, ready to inspect and launch.",
     {{{"Bosses", "Scripted battles with mapped area and boss slot; launch or warp."},
       {"Enemies", "Enemy stats, drops and a direct formation fight link."}}},
     2},
    {"Inventory Hall",
     "Items · Shops",
     "Every item, weapon, armor, accessory and vital record, plus every shop stock.",
     {{{"Items", "Give or clear any item, weapon, armor, accessory or vital record."},
       {"Shops", "Inspect every shop's stock and copy it to the bag."}}},
     2},
    {"Training Hall",
     "Abilities · Masters · Party",
     "Abilities, masters, characters, party state, wallet and dragon genes.",
     {{{"Abilities", "Learn, replace, clear abilities and the Skill Note."},
       {"Masters", "Review bonuses and lessons; assign or teach a master."},
       {"Party", "Levels, join/remove, heal, max zenny and unlock genes."}}},
     3},
}};

inline constexpr std::array<int, 5> kRoomCol = {1, 1, 2, 1, 0};
inline constexpr std::array<int, 5> kRoomRow = {1, 0, 1, 2, 1};

// ---- Shared helpers (dev_room_world_tabs.cpp) --------------------------------

[[nodiscard]] std::string Lower(std::string_view text);
[[nodiscard]] int PaletteBitDepth(int palette_mode);
[[nodiscard]] int BytesToKiB(int bytes);
[[nodiscard]] int RoomForTab(int tab);
[[nodiscard]] std::array<int, kRoomSubCapacity> TabsForRoom(int room);
[[nodiscard]] int CountRoomTabs(const std::array<int, kRoomSubCapacity>& tabs);
[[nodiscard]] int FirstTabForRoom(int room);
[[nodiscard]] int MoveMapRoom(int current, int dx, int dy);
[[nodiscard]] const char* CategoryLabel(int category);
[[nodiscard]] const char* TypeLabel(int type);
[[nodiscard]] std::string AreaNameFor(const DevRoomState& st, int area);
[[nodiscard]] std::string CharacterNameFor(const runtime::DevRoom& svc, int index);
void AppendRow(DevRoomState& st, DevRoomRow row);
void RebuildVisible(DevRoomState& st);
void KeepCursorVisible(DevRoomState& st);
[[nodiscard]] bool ResolveExtension(const runtime::DevRoom& svc, int provider_index,
                                    int record_index, runtime::DevRoomExtension& extension,
                                    runtime::DevRoomExtensionRecord& record);
void AppendDisabledRow(DevRoomState& st, std::string label);
[[nodiscard]] std::string_view LocalizeDevRoomEntry(const DevRoomState& st, std::string_view prefix,
                                                    int id, std::string_view fallback);
void AddAction(DevRoomState& st, int id, std::string label, bool choice = false,
               bool disabled = false);
void AppendDetailLines(std::vector<std::string>& details, std::string_view text);

// ---- Combat / Inventory / Training tabs (dev_room_combat_tabs.cpp) -----------

void RefreshBattleFormationRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshBossRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshEnemyRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshItemRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshShopRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshAbilityRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshMasterRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshPartyRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshLiveBattleRows(DevRoomState& st, const runtime::DevRoom& svc);

void SelectBattleFormationRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectBossRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectEnemyRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectItemRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectShopRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectMasterRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectAbilityRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectPartyRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);
void SelectLiveBattleRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row);

[[nodiscard]] std::string ActionSuccessMessage(int action_id, const DevRoomRow& row,
                                               const runtime::DevRoom& svc);
[[nodiscard]] bool TryExecuteFightAction(const DevRoomState& st, const runtime::DevRoom& svc,
                                         const DevRoomRow& row, int id, bool& ok);
[[nodiscard]] bool TryExecuteItemAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id,
                                        bool& ok);
[[nodiscard]] bool TryExecutePartyAndAbilityAction(const DevRoomState& st,
                                                   const runtime::DevRoom& svc,
                                                   const DevRoomRow& row, int id, bool& ok);
[[nodiscard]] bool TryExecutePartyStatAction(const runtime::DevRoom& svc, const DevRoomRow& row,
                                             int id, bool& ok);
[[nodiscard]] bool SetAllEnemiesHp(const runtime::DevRoom& svc, bool one_hp);

// ---- World / Control / Mod tabs & dispatch (dev_room_world_tabs.cpp) ---------

void RefreshRows(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshSelection(DevRoomState& st, const runtime::DevRoom& svc);
void RefreshAll(DevRoomState& st, const runtime::DevRoom& svc);
void ChangeTab(DevRoomState& st, int delta, const runtime::DevRoom& svc);
void EnterRoom(DevRoomState& st, int room, const runtime::DevRoom& svc);
void CycleChoice(DevRoomState& st, const DevRoomActionView& action, int delta,
                 const runtime::DevRoom& svc);
[[nodiscard]] ActionResult ExecuteAction(DevRoomState& st, const runtime::DevRoom& svc,
                                         const DevRoomRow& row, const DevRoomActionView& action,
                                         OverlayState& ov);

} // namespace ui::detail
