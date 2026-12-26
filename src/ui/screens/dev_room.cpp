#include "ui/screens/dev_room.h"

#include "base/build_info.h"
#include "base/math/geometry.h"
#include "base/text/strings.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/settings/options.h"
#include "platform/api/events.h"
#include "runtime/dev_room.h"
#include "runtime/game.h"
#include "runtime/ui_skin.h"
#include "ui/screens/internal.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{

// ---- Actions, tabs and static hall metadata ----------------------------------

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

constexpr std::size_t kRoomSubCapacity = 5U;
constexpr int kFormationSlotCount = runtime::kDevRoomFormationCount;
constexpr int kBattleSlotCapacity = 11;
constexpr int kShopStockLimit = 11;
constexpr int kDefaultCharacterSlots = 8;
constexpr int kDevRoomPageStep = 5;
constexpr std::size_t kDevRoomResultCap = 192U;
constexpr int kDevRoomGiveTen = 10;
constexpr int kDevRoomGiveMax = 255;
constexpr int kDevRoomLevelFifty = 50;
constexpr int kDevRoomLevelNinetyNine = 99;
constexpr unsigned char kSearchPrintableMin = 0x20U;
constexpr unsigned char kSearchPrintableMax = 0x7EU;
constexpr int kDrawAllLines = 999;
constexpr int kItemCategoryAccessory = 3;
constexpr int kItemCategoryVital = 4;
constexpr int kAbilityTypeMask = 3;
constexpr int kPaletteBits4 = 4;
constexpr int kPaletteBits8 = 8;
constexpr int kBytesPerKiB = 1024;
constexpr int kDiagRowRuntime = 0;
constexpr int kDiagRowScenarioCamera = 1;
constexpr int kDiagRowAreaActors = 2;
constexpr int kDiagRowDiscAssets = 3;
constexpr int kDiagRowBuildInfo = 5;
constexpr int kSpritePartPage = 0;
constexpr int kSpritePartRow = 1;
constexpr int kSpritePartClut = 2;
constexpr int kSpritePartPalette = 3;
constexpr int kSpritePartMirror = 4;
constexpr int kSpritePartDirection = 5;

struct RoomInfo
{
    const char* title;
    const char* short_label;
    const char* description;
    std::array<RoomSubInfo, kRoomSubCapacity> subs{};
    int sub_count = 0;
};

constexpr std::array<const char*, static_cast<std::size_t>(DevRoomTab::Count)> kTabNames = {
    "Areas", "Battles", "Bosses", "Enemies", "Items", "Shops",  "Abilities",   "Masters",
    "Party", "Battle",  "Actors", "Sprites", "Flags", "Assets", "Diagnostics", "Mods",
};

constexpr std::array<RoomInfo, static_cast<std::size_t>(DevRoomRoom::Count)> kRoomInfo = {{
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

constexpr std::array<int, 5> kRoomCol = {1, 1, 2, 1, 0};
constexpr std::array<int, 5> kRoomRow = {1, 0, 1, 2, 1};

// ---- Shared UI helpers --------------------------------------------------------

std::string Lower(std::string_view text)
{
    return core::LowerAscii(text);
}

int PaletteBitDepth(int palette_mode)
{
    return palette_mode != 0 ? kPaletteBits8 : kPaletteBits4;
}

int BytesToKiB(int bytes)
{
    return (bytes + kBytesPerKiB - 1) / kBytesPerKiB;
}

int RoomForTab(int tab)
{
    static constexpr std::array<std::pair<DevRoomTab, DevRoomRoom>, 16> kTabRooms{{
        {DevRoomTab::Battle, DevRoomRoom::Arena},
        {DevRoomTab::Actors, DevRoomRoom::Arena},
        {DevRoomTab::Sprites, DevRoomRoom::Arena},
        {DevRoomTab::Flags, DevRoomRoom::Arena},
        {DevRoomTab::Areas, DevRoomRoom::World},
        {DevRoomTab::Battles, DevRoomRoom::World},
        {DevRoomTab::Assets, DevRoomRoom::World},
        {DevRoomTab::Diagnostics, DevRoomRoom::World},
        {DevRoomTab::Extensions, DevRoomRoom::World},
        {DevRoomTab::Bosses, DevRoomRoom::Bestiary},
        {DevRoomTab::Enemies, DevRoomRoom::Bestiary},
        {DevRoomTab::Items, DevRoomRoom::Inventory},
        {DevRoomTab::Shops, DevRoomRoom::Inventory},
        {DevRoomTab::Abilities, DevRoomRoom::Training},
        {DevRoomTab::Masters, DevRoomRoom::Training},
        {DevRoomTab::Party, DevRoomRoom::Training},
    }};
    const auto target = static_cast<DevRoomTab>(tab);
    for (const auto& [entry_tab, room] : kTabRooms)
    {
        if (entry_tab == target)
        {
            return static_cast<int>(room);
        }
    }
    return static_cast<int>(DevRoomRoom::Arena);
}

std::array<int, static_cast<std::size_t>(kRoomSubCapacity)> TabsForRoom(int room)
{
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::World:
        return {static_cast<int>(DevRoomTab::Areas), static_cast<int>(DevRoomTab::Battles),
                static_cast<int>(DevRoomTab::Assets), static_cast<int>(DevRoomTab::Diagnostics),
                static_cast<int>(DevRoomTab::Extensions)};
    case DevRoomRoom::Bestiary:
        return {static_cast<int>(DevRoomTab::Bosses), static_cast<int>(DevRoomTab::Enemies), -1, -1,
                -1};
    case DevRoomRoom::Inventory:
        return {static_cast<int>(DevRoomTab::Items), static_cast<int>(DevRoomTab::Shops), -1, -1,
                -1};
    case DevRoomRoom::Training:
        return {static_cast<int>(DevRoomTab::Abilities), static_cast<int>(DevRoomTab::Masters),
                static_cast<int>(DevRoomTab::Party), -1, -1};
    case DevRoomRoom::Arena:
    default:
        return {static_cast<int>(DevRoomTab::Battle), static_cast<int>(DevRoomTab::Actors),
                static_cast<int>(DevRoomTab::Sprites), static_cast<int>(DevRoomTab::Flags), -1};
    }
}

int CountRoomTabs(const std::array<int, static_cast<std::size_t>(kRoomSubCapacity)>& tabs)
{
    int count = 0;
    for (const int tab : tabs)
    {
        if (tab < 0)
        {
            break;
        }
        ++count;
    }
    return count;
}

int FirstTabForRoom(int room)
{
    return TabsForRoom(room)[0];
}

int MoveMapRoom(int current, int dx, int dy)
{
    if (current < 0 || current >= static_cast<int>(DevRoomRoom::Count))
    {
        return 0;
    }
    const int nx = kRoomCol[static_cast<std::size_t>(current)] + dx;
    const int ny = kRoomRow[static_cast<std::size_t>(current)] + dy;
    for (int i = 0; i < static_cast<int>(DevRoomRoom::Count); ++i)
    {
        if (kRoomCol[static_cast<std::size_t>(i)] == nx &&
            kRoomRow[static_cast<std::size_t>(i)] == ny)
        {
            return i;
        }
    }
    return current;
}

const char* CategoryLabel(int category)
{
    switch (category)
    {
    case 0:
        return "Item";
    case 1:
        return "Weapon";
    case 2:
        return "Armor";
    case kItemCategoryAccessory:
        return "Accessory";
    case kItemCategoryVital:
        return "Vital";
    default:
        return "?";
    }
}

const char* TypeLabel(int type)
{
    switch (type & kAbilityTypeMask)
    {
    case 0:
        return "Heal";
    case 1:
        return "Assist";
    case 2:
        return "Attack";
    default:
        return "Skill";
    }
}

std::string AreaNameFor(const DevRoomState& st, int area)
{
    if (area >= 0 && std::cmp_less(area, st.areas.size()))
    {
        return st.areas[static_cast<std::size_t>(area)].name;
    }
    return "Unknown area";
}

std::string CharacterNameFor(const runtime::DevRoom& svc, int index)
{
    if (svc.character != nullptr)
    {
        runtime::DevRoomCharacter chr{};
        if (svc.character(index, chr) && chr.name[0] != '\0')
        {
            return chr.name;
        }
    }
    return std::format("Character {}", index + 1);
}

void AppendRow(DevRoomState& st, DevRoomRow row)
{
    row.search = Lower(row.label);
    st.rows.push_back(std::move(row));
}

void RebuildVisible(DevRoomState& st)
{
    const std::string query = Lower(st.search);
    st.visible.clear();
    for (int i = 0; std::cmp_less(i, st.rows.size()); ++i)
    {
        const DevRoomRow& row = st.rows[static_cast<std::size_t>(i)];
        if (query.empty() || row.search.find(query) != std::string::npos)
        {
            st.visible.push_back(i);
        }
    }
    if (st.visible.empty())
    {
        st.list_cursor = 0;
        st.list_scroll = 0;
        return;
    }
    st.list_cursor = std::clamp(st.list_cursor, 0, static_cast<int>(st.visible.size()) - 1);
    const int max_scroll = std::max(0, static_cast<int>(st.visible.size()) - kDevRoomVisibleRows);
    st.list_scroll = std::clamp(st.list_scroll, 0, max_scroll);
}

void KeepCursorVisible(DevRoomState& st)
{
    if (st.visible.empty())
    {
        st.list_scroll = 0;
        return;
    }
    st.list_cursor = std::clamp(st.list_cursor, 0, static_cast<int>(st.visible.size()) - 1);
    if (st.list_cursor < st.list_scroll)
    {
        st.list_scroll = st.list_cursor;
    }
    else if (st.list_cursor >= st.list_scroll + kDevRoomVisibleRows)
    {
        st.list_scroll = st.list_cursor - kDevRoomVisibleRows + 1;
    }
    const int max_scroll = std::max(0, static_cast<int>(st.visible.size()) - kDevRoomVisibleRows);
    st.list_scroll = std::clamp(st.list_scroll, 0, max_scroll);
}

bool ResolveExtension(const runtime::DevRoom& svc, int provider_index, int record_index,
                      runtime::DevRoomExtension& extension, runtime::DevRoomExtensionRecord& record)
{
    if (svc.extension == nullptr || provider_index < 0 || record_index < 0 ||
        !svc.extension(provider_index, extension) || extension.count == nullptr ||
        extension.record == nullptr || extension.count(extension.context) <= record_index)
    {
        return false;
    }
    record = {};
    return extension.record(extension.context, record_index, record);
}

// ---- Row catalogs, search and filtering --------------------------------------

DevRoomRow BuildExtensionRow(int provider, int index, const runtime::DevRoomExtension& extension,
                             const runtime::DevRoomExtensionRecord& record, bool show_all)
{
    DevRoomRow row{};
    row.id = index;
    row.extension = provider;
    row.extension_record = index;
    const bool has_name = extension.name != nullptr && extension.name[0] != '\0';
    row.label = (show_all && has_name) ? std::format("[{}] {}", extension.name, record.label)
                                       : std::string(record.label);
    row.search =
        Lower(std::format("{} {} {} {}", row.label, record.summary != nullptr ? record.summary : "",
                          record.detail != nullptr ? record.detail : "",
                          extension.name != nullptr ? extension.name : ""));
    return row;
}

void AppendProviderExtensionRows(DevRoomState& st, int provider,
                                 const runtime::DevRoomExtension& extension, bool show_all)
{
    if (extension.count == nullptr || extension.record == nullptr)
    {
        return;
    }
    const int records = std::max(0, extension.count(extension.context));
    for (int index = 0; index < records; ++index)
    {
        runtime::DevRoomExtensionRecord record{};
        if (!extension.record(extension.context, index, record) || record.label == nullptr ||
            record.label[0] == '\0' || (!show_all && record.tab != st.tab))
        {
            continue;
        }
        st.rows.push_back(BuildExtensionRow(provider, index, extension, record, show_all));
    }
}

void AppendExtensionRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    if (svc.extension_count == nullptr || svc.extension == nullptr)
    {
        return;
    }
    const bool show_all = st.tab == static_cast<int>(DevRoomTab::Extensions);
    const int providers = std::max(0, svc.extension_count());
    for (int provider = 0; provider < providers; ++provider)
    {
        runtime::DevRoomExtension extension{};
        if (svc.extension(provider, extension))
        {
            AppendProviderExtensionRows(st, provider, extension, show_all);
        }
    }
}

void AppendDisabledRow(DevRoomState& st, std::string label)
{
    DevRoomRow row{};
    row.disabled = true;
    row.label = std::move(label);
    AppendRow(st, std::move(row));
}

std::string_view LocalizeDevRoomEntry(const DevRoomState& st, std::string_view prefix, int id,
                                      std::string_view fallback)
{
    if (st.localization == nullptr)
    {
        return fallback;
    }
    return st.localization->Text(std::format("{}.{}", prefix, id), fallback);
}

void RefreshAreaRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    for (const runtime::DevRoomArea& area : st.areas)
    {
        DevRoomRow row{};
        row.id = area.id;
        row.label = std::format("{:03d}  {}", area.id,
                                LocalizeDevRoomEntry(st, "area", area.id, area.name));
        AppendRow(st, std::move(row));
    }
}

void RefreshBattleFormationRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    const int count = svc.formation_count != nullptr ? svc.formation_count() : 0;
    if (count <= 0)
    {
        AppendDisabledRow(st, "Enter a field area first");
        return;
    }
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomFormation formation{};
        if (svc.formation == nullptr || !svc.formation(i, formation))
        {
            continue;
        }
        DevRoomRow row{};
        row.id = i;
        row.label = std::format("Formation {}  weight {}", i, formation.weight);
        AppendRow(st, std::move(row));
    }
}

void RefreshBossRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    for (const runtime::DevRoomEncounter& enc : st.encounters)
    {
        DevRoomRow row{};
        row.id = enc.id;
        row.area = enc.area;
        row.label = std::format("{:03d}  {}", enc.id, enc.name);
        AppendRow(st, std::move(row));
    }
}

void RefreshEnemyRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.enemies.clear();
    const int count = svc.enemy_count != nullptr ? svc.enemy_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomEnemy enemy{};
        if (svc.enemy == nullptr || !svc.enemy(i, enemy))
        {
            continue;
        }
        st.enemies.push_back(enemy);
        DevRoomRow row{};
        row.id = i;
        row.area = enemy.area;
        row.slot = enemy.slot;
        row.formation = enemy.formation;
        row.label =
            std::format("{:03d}  {}  Lv.{}  HP {}", enemy.area, enemy.name, enemy.level, enemy.hp);
        row.search = Lower(row.label) + " " + Lower(AreaNameFor(st, enemy.area));
        st.rows.push_back(std::move(row));
    }
}

void RefreshItemRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    DevRoomRow all{};
    all.synthetic = true;
    all.label = "Give all items & equipment";
    AppendRow(st, std::move(all));
    for (runtime::DevRoomItem& item : st.items)
    {
        runtime::DevRoomItem fresh{};
        if (svc.item != nullptr && svc.item(item.category, item.id, fresh))
        {
            item = fresh;
        }
        DevRoomRow row{};
        row.id = item.id;
        row.category = item.category;
        row.label = std::format("[{}] {}", CategoryLabel(item.category), item.name);
        AppendRow(st, std::move(row));
    }
}

void RefreshShopRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    for (const runtime::DevRoomShop& shop : st.shops)
    {
        DevRoomRow row{};
        row.id = shop.id;
        row.label = std::format("{:03d}  {}", shop.id, shop.name);
        AppendRow(st, std::move(row));
    }
}

void RefreshAbilityRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    for (const runtime::DevRoomAbility& ability : st.abilities)
    {
        if (ability.name[0] == '\0')
        {
            continue;
        }
        DevRoomRow row{};
        row.id = ability.id;
        row.label = std::format("{:03d}  {}", ability.id, ability.name);
        AppendRow(st, std::move(row));
    }
}

void RefreshMasterRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    for (const runtime::DevRoomMaster& master : st.masters)
    {
        DevRoomRow row{};
        row.id = master.id;
        row.label = std::format("{:03d}  {}", master.id,
                                LocalizeDevRoomEntry(st, "master", master.id, master.name));
        AppendRow(st, std::move(row));
    }
}

void RefreshPartyRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    DevRoomRow synthetic{};
    synthetic.synthetic = true;
    synthetic.label = "Party & wallet";
    AppendRow(st, std::move(synthetic));
    int count = svc.character_count != nullptr ? svc.character_count() : kDefaultCharacterSlots;
    if (count <= 0)
    {
        count = kDefaultCharacterSlots;
    }
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomCharacter chr{};
        std::string name = std::format("Slot {}", i + 1);
        int level = 0;
        if (svc.character != nullptr && svc.character(i, chr))
        {
            if (chr.name[0] != '\0')
            {
                name = chr.name;
            }
            level = chr.level;
        }
        DevRoomRow row{};
        row.id = i;
        row.label = std::format("{}  Lv.{}", name, level);
        AppendRow(st, std::move(row));
    }
}

void RefreshLiveBattleRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    DevRoomRow synthetic{};
    synthetic.synthetic = true;
    synthetic.label = "Battle controls";
    AppendRow(st, std::move(synthetic));
    runtime::DevRoomBattleState state{};
    if (svc.battle_state == nullptr || !svc.battle_state(state) || !state.active ||
        svc.battle_slots == nullptr)
    {
        return;
    }
    std::array<runtime::DevRoomBattleSlot, kBattleSlotCapacity> slots{};
    const int count = svc.battle_slots(slots.data(), static_cast<int>(slots.size()));
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int i = 0; i < count; ++i)
        {
            const runtime::DevRoomBattleSlot& slot = slots[static_cast<std::size_t>(i)];
            if ((pass == 0) == slot.party)
            {
                continue;
            }
            DevRoomRow row{};
            row.id = slot.slot;
            row.slot = slot.slot;
            row.enemy = !slot.party;
            row.party = slot.party;
            row.max_hp = slot.max_hp;
            row.max_ap = slot.max_ap;
            row.label = std::format("{} {}  {}  HP {}/{}", slot.party ? "Party" : "Enemy",
                                    slot.slot, slot.name, slot.hp, slot.max_hp);
            AppendRow(st, std::move(row));
        }
    }
}

void RefreshActorRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.actors.clear();
    const int count = svc.actor_count != nullptr ? svc.actor_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomActor actor{};
        if (svc.actor == nullptr || !svc.actor(i, actor) || actor.party || !actor.in_use)
        {
            continue;
        }
        st.actors.push_back(actor);
        DevRoomRow row{};
        row.id = actor.index;
        row.slot = actor.index;
        row.label =
            std::format("NPC {:02}  sheet {}:{}  dir {}  {}", actor.index, actor.sheet_page,
                        actor.sheet_row, actor.direction, actor.hidden ? "hidden" : "visible");
        row.search =
            Lower(std::format("actor npc {} flags {} script {} sheet {} {}", i, actor.flags,
                              actor.script_index, actor.sheet_page, actor.sheet_row));
        st.rows.push_back(std::move(row));
    }
    if (st.rows.empty())
    {
        AppendDisabledRow(st, "No active field actors in this area");
    }
}

void RefreshSpriteRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.actors.clear();
    const int count = svc.actor_count != nullptr ? svc.actor_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomActor actor{};
        if (svc.actor == nullptr || !svc.actor(i, actor) || (!actor.party && !actor.in_use))
        {
            continue;
        }
        st.actors.push_back(actor);
        DevRoomRow row{};
        row.id = actor.index;
        row.slot = actor.index;
        row.party = actor.party;
        row.label = std::format("[{}] {}  sheet {}:{}  clut {}  {}-bit",
                                actor.party ? "Party" : "Field", actor.name, actor.sheet_page,
                                actor.sheet_row, actor.clut, PaletteBitDepth(actor.palette_mode));
        row.search = Lower(std::format("sprite actor party field {} sheet {} {} clut {}", i,
                                       actor.sheet_page, actor.sheet_row, actor.clut));
        st.rows.push_back(std::move(row));
    }
    if (st.rows.empty())
    {
        AppendDisabledRow(st, "No sprites available in this area");
    }
}

void RefreshFlagRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    DevRoomRow synthetic{};
    synthetic.synthetic = true;
    synthetic.id = -1;
    synthetic.label = "Puzzle & scenario flags";
    AppendRow(st, std::move(synthetic));
    st.flags.clear();
    const int count = svc.flag_count != nullptr ? svc.flag_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomFlag flag{};
        if (svc.flag == nullptr || !svc.flag(i, flag))
        {
            continue;
        }
        st.flags.push_back(flag);
        DevRoomRow row{};
        row.id = i;
        row.slot = flag.group;
        row.category = flag.kind;
        row.label = std::format("{}  {}", flag.value ? "[x]" : "[ ]", flag.label);
        row.search = Lower(std::format("{} {} {} flag scenario puzzle chest search event game",
                                       flag.label, flag.group_name, flag.value ? "on" : "off"));
        st.rows.push_back(std::move(row));
    }
}

void RefreshAssetRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.assets.clear();
    const int count = svc.asset_count != nullptr ? svc.asset_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomAsset asset{};
        if (svc.asset == nullptr || !svc.asset(i, asset))
        {
            continue;
        }
        st.assets.push_back(asset);
        DevRoomRow row{};
        row.id = i;
        row.area = asset.area;
        row.label = std::format("{:03d}  {}  ·  {} entries  {} KiB", asset.area,
                                AreaNameFor(st, asset.area), asset.entries, BytesToKiB(asset.size));
        row.search = Lower(std::format("{} {} {} asset emi disc", asset.path,
                                       AreaNameFor(st, asset.area), asset.area));
        st.rows.push_back(std::move(row));
    }
    if (st.rows.empty())
    {
        AppendDisabledRow(st, "No disc assets scanned yet");
    }
}

void RefreshDiagnosticRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    static constexpr std::array<const char*, 6> kDiagNames = {
        "Runtime state", "Scenario & camera",   "Current area & actors",
        "Disc & assets", "Dev Room world room", "Build & modules",
    };
    for (std::size_t i = 0; i < kDiagNames.size(); ++i)
    {
        DevRoomRow row{};
        row.id = static_cast<int>(i);
        row.synthetic = true;
        row.label = kDiagNames[i];
        AppendRow(st, std::move(row));
    }
}

using RefreshTabRowsFn = void (*)(DevRoomState&, const runtime::DevRoom&);

void RefreshRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    static constexpr std::array<std::pair<DevRoomTab, RefreshTabRowsFn>, 15> kBuilders{{
        {DevRoomTab::Areas, RefreshAreaRows},
        {DevRoomTab::Battles, RefreshBattleFormationRows},
        {DevRoomTab::Bosses, RefreshBossRows},
        {DevRoomTab::Enemies, RefreshEnemyRows},
        {DevRoomTab::Items, RefreshItemRows},
        {DevRoomTab::Shops, RefreshShopRows},
        {DevRoomTab::Abilities, RefreshAbilityRows},
        {DevRoomTab::Masters, RefreshMasterRows},
        {DevRoomTab::Party, RefreshPartyRows},
        {DevRoomTab::Battle, RefreshLiveBattleRows},
        {DevRoomTab::Actors, RefreshActorRows},
        {DevRoomTab::Sprites, RefreshSpriteRows},
        {DevRoomTab::Flags, RefreshFlagRows},
        {DevRoomTab::Assets, RefreshAssetRows},
        {DevRoomTab::Diagnostics, RefreshDiagnosticRows},
    }};
    st.rows.clear();
    const auto tab = static_cast<DevRoomTab>(st.tab);
    for (const auto& [entry_tab, builder] : kBuilders)
    {
        if (entry_tab == tab)
        {
            builder(st, svc);
            break;
        }
    }
    AppendExtensionRows(st, svc);
    if (st.rows.empty() && tab == DevRoomTab::Extensions)
    {
        AppendDisabledRow(st, "No mod extensions registered");
    }
    RebuildVisible(st);
}

void AddAction(DevRoomState& st, int id, std::string label, bool choice = false,
               bool disabled = false)
{
    DevRoomActionView action{};
    action.id = id;
    action.choice = choice;
    action.disabled = disabled;
    action.label = std::move(label);
    st.actions.push_back(std::move(action));
}

// ---- Selection details and action rows ---------------------------------------

void AppendDetailLines(std::vector<std::string>& details, std::string_view text)
{
    while (!text.empty())
    {
        const std::size_t split = text.find('\n');
        const std::string_view line =
            split == std::string_view::npos ? text : text.substr(0, split);
        if (!line.empty())
        {
            details.emplace_back(line);
        }
        if (split == std::string_view::npos)
        {
            break;
        }
        text.remove_prefix(split + 1);
    }
}

void SelectExtensionRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomExtension extension{};
    runtime::DevRoomExtensionRecord record{};
    if (!ResolveExtension(svc, row.extension, row.extension_record, extension, record))
    {
        st.details.emplace_back("Extension entry unavailable.");
        return;
    }
    if (extension.name != nullptr && extension.name[0] != '\0')
    {
        st.details.push_back(std::format("Extension: {}", extension.name));
    }
    if (record.summary != nullptr && record.summary[0] != '\0')
    {
        st.details.emplace_back(record.summary);
    }
    if (record.detail != nullptr)
    {
        AppendDetailLines(st.details, record.detail);
    }
    if (record.action_label != nullptr && record.action_label[0] != '\0' &&
        record.invoke != nullptr)
    {
        AddAction(st, kActExtension, record.action_label);
    }
}

void SelectAreaRow(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc,
                   const DevRoomRow& row)
{
    st.details.push_back(std::format("Area {:03d}", row.id));
    st.details.push_back(AreaNameFor(st, row.id));
    st.details.emplace_back("Warp places the party on a safe walkable cell.");
    AddAction(st, kActWarpArea, "Warp here");
    AddAction(st, kActChoiceFormation, std::format("Formation: {}", st.formation_choice), true);
    AddAction(st, kActFightAreaFormation, "Load area & fight formation");
}

void SelectBattleFormationRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    if (row.disabled)
    {
        st.details.emplace_back("Enter a field area first.");
        return;
    }
    runtime::DevRoomFormation formation{};
    if (svc.formation != nullptr && svc.formation(row.id, formation))
    {
        st.details.push_back(std::format("Formation {}", formation.index));
        st.details.push_back(std::format("Weight {}", formation.weight));
        for (int i = 0; i < kFormationSlotCount; ++i)
        {
            st.details.push_back(std::format("Slot {}: {}", i + 1, formation.enemies[i]));
        }
    }
    AddAction(st, kActFightBattleFormation, "Fight formation");
}

void SelectBossRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomEncounter enc{};
    if (svc.scripted != nullptr && svc.scripted(row.id, enc))
    {
        st.details.push_back(std::format("Scripted battle {:03d}", enc.id));
        st.details.emplace_back(enc.name);
        st.details.push_back(std::format("Area: {:03d} {}", enc.area, AreaNameFor(st, enc.area)));
        st.details.push_back(std::format("Boss slot: {}", enc.boss_slot));
    }
    AddAction(st, kActFightEncounter, "Load area & fight");
    AddAction(st, kActWarpEncounterArea, "Warp to area");
}

void SelectEnemyRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomEnemy enemy{};
    if (svc.enemy == nullptr || !svc.enemy(row.id, enemy))
    {
        return;
    }
    st.details.emplace_back(enemy.name);
    st.details.push_back(std::format("Area: {:03d} {}", enemy.area, AreaNameFor(st, enemy.area)));
    st.details.push_back(std::format("Enemy id {}  Record slot {}", enemy.id, enemy.slot));
    st.details.push_back(std::format("Lv.{}  HP {}  AP {}", enemy.level, enemy.hp, enemy.ap));
    st.details.push_back(std::format("PWR {}  DEF {}  AGI {}  INT {}", enemy.power, enemy.defense,
                                     enemy.agility, enemy.intelligence));
    st.details.push_back(std::format("EXP {}  Zenny {}", enemy.exp, enemy.zenny));
    if (enemy.drop_name[0] != '\0')
    {
        st.details.push_back(std::format("Steal/drop: {}", enemy.drop_name));
    }
    if (enemy.formation >= 0)
    {
        st.details.push_back(std::format("First formation: {}", enemy.formation));
        AddAction(st, kActFightEnemyFormation, "Load area & fight formation");
    }
    else
    {
        st.details.emplace_back("No local formation references this record.");
    }
    AddAction(st, kActWarpEnemyArea, "Warp to area");
}

void SelectItemRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    if (row.synthetic)
    {
        st.details.emplace_back("Give all items & equipment");
        st.details.emplace_back(
            "Fills every valid item, weapon, armor, accessory and vital record.");
        st.details.emplace_back("Standard stacks are set to 255; vital items are set to 1.");
        AddAction(st, kActGiveAll, "Fill inventory");
        return;
    }
    runtime::DevRoomItem item{};
    if (svc.item != nullptr && svc.item(row.category, row.id, item))
    {
        st.details.emplace_back(item.name);
        st.details.push_back(std::format("[{}] category {}  id {}", CategoryLabel(item.category),
                                         item.category, item.id));
        st.details.push_back(std::format("Current count: {}", item.count));
    }
    AddAction(st, kActGive1, "Give 1");
    if (row.category != kItemCategoryVital)
    {
        AddAction(st, kActGive10, "Give 10");
        AddAction(st, kActGive99, "Give 255");
    }
    AddAction(st, kActClearItem, "Clear");
}

void SelectShopRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomShop shop{};
    if (svc.shop != nullptr && svc.shop(row.id, shop))
    {
        st.details.emplace_back(shop.name);
        st.details.push_back(std::format("Shop id {}  Stock items {}", shop.id, shop.item_count));
        if (svc.shop_stock != nullptr)
        {
            std::array<runtime::DevRoomShopItem, kShopStockLimit> stock{};
            const int count = svc.shop_stock(row.id, stock.data(), static_cast<int>(stock.size()));
            for (int i = 0; i < count; ++i)
            {
                const runtime::DevRoomShopItem& item = stock[static_cast<std::size_t>(i)];
                st.details.push_back(
                    std::format("[{}] {}", CategoryLabel(item.category), item.name));
            }
            if (count <= 0)
            {
                st.details.emplace_back("No stock.");
            }
        }
    }
    AddAction(st, kActGiveShopStock, "Give stock to bag");
}

void AppendMasterSkillDetail(DevRoomState& st, const runtime::DevRoom& svc, int ability_id,
                             int level)
{
    if (ability_id <= 0)
    {
        return;
    }
    std::string name = std::format("Ability {}", ability_id);
    runtime::DevRoomAbility ability{};
    if (svc.ability != nullptr && svc.ability(ability_id, ability) && ability.name[0] != '\0')
    {
        name = ability.name;
    }
    st.details.push_back(std::format("Lv.{:>2}  {}", level, name));
}

void SelectMasterRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomMaster master{};
    if (svc.master != nullptr && svc.master(row.id, master))
    {
        st.details.emplace_back(LocalizeDevRoomEntry(st, "master", master.id, master.name));
        st.details.push_back(
            std::format("HP {:+d}  AP {:+d}  PWR {:+d}  DEF {:+d}  AGI {:+d}  INT {:+d}",
                        master.hp_bonus, master.ap_bonus, master.power_bonus, master.defense_bonus,
                        master.agility_bonus, master.intelligence_bonus));
        if (master.skill_count == 0)
        {
            st.details.emplace_back("No lessons.");
        }
        for (int i = 0; i < runtime::kDevRoomMasterSkillCount; ++i)
        {
            AppendMasterSkillDetail(st, svc, master.skill_ability[i], master.skill_level[i]);
        }
    }
    AddAction(st, kActChoiceTarget,
              std::format("Target: {}", CharacterNameFor(svc, st.target_character)), true);
    AddAction(st, kActSetMaster, "Set as target's master");
    AddAction(st, kActLearnMasterSkills, "Learn master skills");
}

void SelectAbilityRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomAbility ability{};
    if (svc.ability != nullptr && svc.ability(row.id, ability))
    {
        st.details.emplace_back(ability.name);
        st.details.push_back(std::format("ID {}  Type: {}", ability.id, TypeLabel(ability.type)));
        st.details.push_back(std::format("Element {}  Cost {} AP  Power {}", ability.element,
                                         ability.cost, ability.power));
    }
    AddAction(st, kActChoiceTarget,
              std::format("Target: {}", CharacterNameFor(svc, st.target_character)), true);
    AddAction(st, kActLearnAbility, "Learn");
    AddAction(st, kActEquipAbility, "Replace first slot");
    AddAction(st, kActClearAbilities, "Clear target's abilities");
    AddAction(st, kActClearSkillNote, "Clear Skill Note");
}

void SelectPartyRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    if (row.synthetic)
    {
        st.details.emplace_back("Party & wallet");
        if (svc.zenny != nullptr)
        {
            st.details.push_back(std::format("Current zenny: {}", svc.zenny()));
        }
        st.details.emplace_back("Heal restores every saved and active member's HP/AP.");
        AddAction(st, kActHealParty, "Heal party");
        AddAction(st, kActRefillPartyAp, "Refill party AP");
        AddAction(st, kActMaxZenny, "Max zenny");
        AddAction(st, kActUnlockGenes, "Unlock all genes");
        return;
    }
    runtime::DevRoomCharacter chr{};
    if (svc.character != nullptr && svc.character(row.id, chr))
    {
        st.details.push_back(chr.name[0] != '\0' ? std::string(chr.name)
                                                 : std::format("Character {}", row.id + 1));
        st.details.push_back(std::format("ID {}  Level {}", chr.id, chr.level));
        st.details.push_back(
            std::format("HP {}/{}  AP {}/{}", chr.hp, chr.max_hp, chr.ap, chr.max_ap));
        st.details.emplace_back(chr.active ? "Active party member: yes"
                                           : "Active party member: no");
    }
    AddAction(st, kActSetLevel50, "Set Lv 50");
    AddAction(st, kActSetLevel99, "Set Lv 99");
    AddAction(st, kActSetLevel1, "Set Lv 1");
    AddAction(st, kActJoinCharacter, "Join active party");
    AddAction(st, kActRemoveCharacter, "Remove from party");
}

void SelectLiveBattleRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    if (row.synthetic)
    {
        st.details.emplace_back("Battle controls");
        runtime::DevRoomBattleState state{};
        if (svc.battle_state != nullptr && svc.battle_state(state))
        {
            if (state.active)
            {
                st.details.push_back(std::format("Live battle: area {:03d}, encounter {}, round {}",
                                                 state.area, state.encounter, state.round));
                st.details.push_back(
                    std::format("Party {}  Enemies {}", state.party_count, state.enemy_count));
            }
            else
            {
                st.details.emplace_back("No live battle. Start a fight from a battle hall.");
            }
        }
        AddAction(st, kActRestorePartyHpAp, "Restore party HP/AP");
        AddAction(st, kActRefillPartyAp, "Refill party AP");
        AddAction(st, kActAllEnemies1Hp, "All enemies to 1 HP");
        AddAction(st, kActRestoreAllEnemies, "Restore all enemies");
        AddAction(st, kActCycleBattleReveal, "Cycle battle reveal mode");
        return;
    }
    st.details.push_back(row.label);
    st.details.push_back(
        std::format("Slot {}  Max HP {}  Max AP {}", row.slot, row.max_hp, row.max_ap));
    if (row.enemy)
    {
        AddAction(st, kActEnemyHp1, "Set HP 1");
        AddAction(st, kActEnemyHpMax, "Restore HP");
    }
    else
    {
        AddAction(st, kActRestorePartyHpAp, "Restore party HP/AP");
    }
}

void SelectActorRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomActor actor{};
    if (svc.actor == nullptr || !svc.actor(row.id, actor))
    {
        return;
    }
    st.details.emplace_back(actor.party ? "Party actor" : "Field actor");
    st.details.push_back(std::format("{}  slot {:02}", actor.name, actor.index));
    st.details.push_back(std::format("In use: {}  Hidden: {}", actor.in_use ? "yes" : "no",
                                     actor.hidden ? "yes" : "no"));
    st.details.push_back(std::format("Mode {}  Dir {}", actor.mode, actor.direction));
    st.details.push_back(std::format("Sprite {}:{}  Clut {}  {}-bit  Mirror {}", actor.sheet_page,
                                     actor.sheet_row, actor.clut,
                                     PaletteBitDepth(actor.palette_mode), actor.mirror));
    st.details.push_back(std::format("Pos ({}, {})  Z {}  Option {:02X}", actor.x, actor.y, actor.z,
                                     actor.option_flags));
    st.details.push_back(std::format("Script {}:{}  Rec {}  Callback {:02X}  Msg {:04X}",
                                     actor.script_section, actor.script_index, actor.script_record,
                                     actor.callback_index, actor.message_id));
    st.details.push_back(std::format("Flags {:02X}  Active {:02X}  Interact {:02X}  Action {:02X}",
                                     actor.flags, actor.active_flags, actor.interaction_flags,
                                     actor.action_index));
    AddAction(st, kActActorWarpParty, "Warp party here");
    if (!actor.party)
    {
        AddAction(st, kActActorBring, "Bring actor to party");
        AddAction(st, kActActorInteract, "Trigger interaction");
    }
    AddAction(st, kActActorToggleHidden, actor.hidden ? "Show actor" : "Hide actor");
}

void SelectSpriteRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomActor actor{};
    if (svc.actor == nullptr || !svc.actor(row.id, actor))
    {
        return;
    }
    st.details.emplace_back(actor.party ? "Party sprite" : "Field sprite");
    st.details.push_back(std::format("{}  slot {:02}", actor.name, actor.index));
    st.details.push_back(std::format("Sheet page {}  row {}  Frame {:04X}", actor.sheet_page,
                                     actor.sheet_row, actor.script_record));
    st.details.push_back(std::format("CLUT {}  Palette {}-bit  Mirror {}  Direction {}", actor.clut,
                                     PaletteBitDepth(actor.palette_mode), actor.mirror,
                                     actor.direction));
    st.details.push_back(std::format("Pos ({}, {})  Z {}  Script {:02X}/{:02X}", actor.x, actor.y,
                                     actor.z, actor.script_index, actor.script_section));
    AddAction(st, kActSpritePagePrev, "Page -");
    AddAction(st, kActSpritePageNext, "Page +");
    AddAction(st, kActSpriteRowPrev, "Row -");
    AddAction(st, kActSpriteRowNext, "Row +");
    AddAction(st, kActSpriteClutPrev, "Palette -");
    AddAction(st, kActSpriteClutNext, "Palette +");
    AddAction(st, kActSpritePalette,
              actor.palette_mode ? "Use 4-bit palette" : "Use 8-bit palette");
    AddAction(st, kActSpriteMirror, "Toggle mirror");
    AddAction(st, kActSpriteDirection, "Flip facing");
}

void SelectFlagRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    if (row.synthetic)
    {
        runtime::DevRoomScenarioState scenario{};
        if (svc.scenario_state != nullptr && svc.scenario_state(scenario))
        {
            st.details.emplace_back("Scenario & puzzle flags");
            st.details.push_back(
                std::format("Scenario S{:02}  id {}", scenario.scenario_id, scenario.scenario_id));
            st.details.push_back(std::format("Step {}  Substep {}  Mode {}", scenario.step,
                                             scenario.sub_step, scenario.mode));
            st.details.push_back(std::format("Flags {:02X}  Timer {}  Encounter steps {}",
                                             scenario.flags, scenario.timer,
                                             scenario.last_encounter_steps));
            st.details.emplace_back(
                "Toggle individual scenario, event, search or chest bits below.");
        }
        AddAction(st, kActScenarioReset, "Reset scenario step");
        AddAction(st, kActAllChestsOpen, "Open all chests");
        AddAction(st, kActAllChestsClear, "Clear all chests");
        AddAction(st, kActAllSpotsFound, "Find all search spots");
        AddAction(st, kActAllSpotsClear, "Clear search spots");
        return;
    }
    runtime::DevRoomFlag flag{};
    if (svc.flag != nullptr && svc.flag(row.id, flag))
    {
        static constexpr std::array<const char*, 5> kFlagKinds = {
            "Scenario flag", "Scene event flag", "Search spot", "Chest flag", "Game flag"};
        st.details.emplace_back(flag.group_name);
        st.details.emplace_back(flag.label);
        const int max_kind = static_cast<int>(kFlagKinds.size()) - 1;
        st.details.emplace_back(
            kFlagKinds[static_cast<std::size_t>(std::clamp(flag.kind, 0, max_kind))]);
        st.details.push_back(std::format("Bit {}  State: {}  (flag {})", flag.bit,
                                         flag.value ? "set" : "clear", row.id));
    }
    AddAction(st, kActFlagSet, "Set flag");
    AddAction(st, kActFlagClear, "Clear flag");
    AddAction(st, kActFlagToggle, "Toggle flag");
}

void SelectAssetRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomAsset asset{};
    if (svc.asset == nullptr || !svc.asset(row.id, asset))
    {
        return;
    }
    st.details.push_back(std::format("Area {:03d}", asset.area));
    st.details.push_back(AreaNameFor(st, asset.area));
    st.details.push_back(std::format("Archive: {}", asset.path));
    st.details.push_back(
        std::format("Size {} bytes  ({} KiB)", asset.size, BytesToKiB(asset.size)));
    st.details.push_back(
        std::format("TOC entries {}  Enemy records {}", asset.entries, asset.enemies));
    AddAction(st, kActAssetWarp, "Warp to area");
}

const char* DevRoomPhaseText(runtime::DevRoomPhase phase) noexcept
{
    switch (phase)
    {
    case runtime::DevRoomPhase::Inactive:
        return "Inactive";
    case runtime::DevRoomPhase::GrandHall:
        return "Grand Hall";
    case runtime::DevRoomPhase::SubRoom:
        return "SubRoom";
    case runtime::DevRoomPhase::BattlePreview:
        return "Battle Preview";
    case runtime::DevRoomPhase::Transitioning:
        return "Transitioning";
    }
    return "Unknown";
}

void SelectDiagnosticWorldRoom(DevRoomState& st, const runtime::DevRoom& svc,
                               const runtime::DevRoomDiagnostics& diag)
{
    st.details.emplace_back("Dev Room world room");
    st.details.emplace_back("Walk-in 3x3 Grand Hall and specialized content rooms.");
    st.details.push_back(
        std::format("Party is {} the world room.", diag.in_world_room ? "inside" : "outside"));
    if (svc.phase != nullptr)
    {
        const runtime::DevRoomPhase phase = svc.phase();
        const int room_id = svc.active_room_id != nullptr ? svc.active_room_id() : 0;
        st.details.push_back(
            std::format("FSM phase: {}  (room {})", DevRoomPhaseText(phase), room_id));
    }
    if (svc.room_count != nullptr)
    {
        st.details.push_back(std::format("Registered content rooms: {}", svc.room_count()));
    }
    st.details.emplace_back("Step onto wing doorways to enter rooms; step on return doorway to "
                            "exit.");
    if (svc.phase != nullptr && svc.phase() == runtime::DevRoomPhase::SubRoom)
    {
        AddAction(st, kActReturnToHall, "Return to Grand Hall");
    }
    if (diag.in_world_room)
    {
        AddAction(st, kActExitWorldRoom, "Return to previous area");
    }
    AddAction(st, kActEnterWorldRoom, "Teleport into world room");
}

void SelectDiagnosticDiscAssets(DevRoomState& st, const runtime::DevRoom& svc,
                                const runtime::DevRoomDiagnostics& diag)
{
    st.details.emplace_back("Disc & assets");
    st.details.push_back(
        std::format("Serial: {}", diag.disc_serial[0] != '\0' ? diag.disc_serial : "unknown"));
    st.details.push_back(
        std::format("Disc: {}", diag.disc_text[0] != '\0' ? diag.disc_text : "not loaded"));
    const int assets = svc.asset_count != nullptr ? svc.asset_count() : 0;
    st.details.push_back(std::format("Scanned area assets: {}", assets));
    AddAction(st, kActGoAssets, "Open asset browser");
}

void SelectDiagnosticRuntime(DevRoomState& st, const runtime::DevRoomDiagnostics& diag)
{
    st.details.emplace_back("Runtime state");
    st.details.push_back(std::format("Mode {}  Request {}  Field {}", diag.mode, diag.request,
                                     diag.field ? "yes" : "no"));
    st.details.push_back(std::format("Area {:03d}  Party {}  Encounters {}", diag.area,
                                     diag.party_size, diag.encounter_steps));
    st.details.push_back(
        std::format("BGM {}  Map {}x{}", diag.bgm, diag.map_width, diag.map_height));
    AddAction(st, kActBgmPrev, "Previous BGM track");
    AddAction(st, kActBgmNext, "Next BGM track");
    AddAction(st, kActBgmStop, "Stop BGM");
    AddAction(st, kActEncountersZero, "Clear encounter steps");
    AddAction(st, kActEncountersNormal, "Set encounter steps (100)");
    AddAction(st, kActZennyZero, "Set zenny to 0");
    AddAction(st, kActZenny10k, "Set zenny to 10000");
    AddAction(st, kActPartyLowHp, "Set leader low HP (1 HP)");
    AddAction(st, kActWarpHub, "Warp to hall hub (50, 40)");
}

void SelectDiagnosticBuildInfo(DevRoomState& st)
{
    const core::BuildInfo& build = core::GetBuildInfo();
    const core::RuntimeModuleInfo mod = core::GetActiveGameModuleInfo();
    const core::ResolvedBuildCommits commits = core::ResolveBuildCommits(build, mod);
    st.details.emplace_back("Build & modules");
    st.details.push_back(std::format("Engine: {} ({})",
                                     core::FormatDisplayVersion(build.version, build.git_commit),
                                     build.build_type));
    st.details.push_back(std::format("Game module: {} {} ({}, ABI {})", mod.id, mod.version,
                                     commits.module_commit, mod.abi_version));
    st.details.push_back(std::format("Decomp: {}", commits.decomp_commit));
    if (!mod.path.empty())
    {
        st.details.push_back(std::format("Module path: {}", mod.path));
    }
}

void SelectDiagnosticRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomDiagnostics diag{};
    if (svc.diagnostics == nullptr || !svc.diagnostics(diag))
    {
        return;
    }
    if (row.id == kDiagRowRuntime)
    {
        SelectDiagnosticRuntime(st, diag);
    }
    else if (row.id == kDiagRowScenarioCamera)
    {
        st.details.emplace_back("Scenario & camera");
        st.details.push_back(std::format("Scenario S{:02}  Step {}  Substep {}", diag.scenario,
                                         diag.step, diag.sub_step));
        st.details.push_back(std::format("Camera ({}, {})  Angle Y {}", diag.camera_x,
                                         diag.camera_y, diag.camera_angle_y));
        st.details.push_back(std::format("Scroll target ({}, {})", diag.scroll_x, diag.scroll_y));
    }
    else if (row.id == kDiagRowAreaActors)
    {
        st.details.emplace_back("Current area & actors");
        st.details.push_back(std::format("Area {:03d}  {}", diag.area, AreaNameFor(st, diag.area)));
        st.details.push_back(
            std::format("Active actors {}  Party {}", diag.actors_active, diag.party_size));
        st.details.push_back(std::format("Map {}x{}  Encounters {}", diag.map_width,
                                         diag.map_height, diag.encounter_steps));
        AddAction(st, kActDiagRelocate, "Relocate party to safe cell");
    }
    else if (row.id == kDiagRowDiscAssets)
    {
        SelectDiagnosticDiscAssets(st, svc, diag);
    }
    else if (row.id == kDiagRowBuildInfo)
    {
        SelectDiagnosticBuildInfo(st);
    }
    else
    {
        SelectDiagnosticWorldRoom(st, svc, diag);
    }
}

using SelectTabRowFn = void (*)(DevRoomState&, const runtime::DevRoom&, const DevRoomRow&);

void RefreshSelection(DevRoomState& st, const runtime::DevRoom& svc)
{
    static constexpr std::array<std::pair<DevRoomTab, SelectTabRowFn>, 15> kSelectors{{
        {DevRoomTab::Areas, SelectAreaRow},
        {DevRoomTab::Battles, SelectBattleFormationRow},
        {DevRoomTab::Bosses, SelectBossRow},
        {DevRoomTab::Enemies, SelectEnemyRow},
        {DevRoomTab::Items, SelectItemRow},
        {DevRoomTab::Shops, SelectShopRow},
        {DevRoomTab::Masters, SelectMasterRow},
        {DevRoomTab::Abilities, SelectAbilityRow},
        {DevRoomTab::Party, SelectPartyRow},
        {DevRoomTab::Battle, SelectLiveBattleRow},
        {DevRoomTab::Actors, SelectActorRow},
        {DevRoomTab::Sprites, SelectSpriteRow},
        {DevRoomTab::Flags, SelectFlagRow},
        {DevRoomTab::Assets, SelectAssetRow},
        {DevRoomTab::Diagnostics, SelectDiagnosticRow},
    }};
    st.details.clear();
    st.actions.clear();
    st.action_cursor = 0;
    if (st.visible.empty())
    {
        st.details.emplace_back(st.search.empty() ? "No entries." : "No matches.");
        return;
    }
    st.list_cursor = std::clamp(st.list_cursor, 0, static_cast<int>(st.visible.size()) - 1);
    const DevRoomRow& row =
        st.rows[static_cast<std::size_t>(st.visible[static_cast<std::size_t>(st.list_cursor)])];
    if (row.extension >= 0)
    {
        SelectExtensionRow(st, svc, row);
        return;
    }
    const auto tab = static_cast<DevRoomTab>(st.tab);
    for (const auto& [entry_tab, selector] : kSelectors)
    {
        if (entry_tab == tab)
        {
            selector(st, svc, row);
            break;
        }
    }
    if (st.actions.empty())
    {
        st.EnterListPane();
    }
}

void RefreshAll(DevRoomState& st, const runtime::DevRoom& svc)
{
    RefreshRows(st, svc);
    RefreshSelection(st, svc);
}

void ChangeTab(DevRoomState& st, int delta, const runtime::DevRoom& svc)
{
    const int room = std::clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const auto tabs = TabsForRoom(room);
    const int count = CountRoomTabs(tabs);
    if (count <= 0)
    {
        return;
    }
    int current = 0;
    for (int i = 0; i < count; ++i)
    {
        if (tabs[static_cast<std::size_t>(i)] == st.tab)
        {
            current = i;
        }
    }
    const int next = ((current + delta) % count + count) % count;
    st.tab = tabs[static_cast<std::size_t>(next)];
    st.map_room = RoomForTab(st.tab);
    st.search.clear();
    st.list_cursor = 0;
    st.list_scroll = 0;
    st.EnterListPane();
    st.action_cursor = 0;
    st.result.clear();
    RefreshAll(st, svc);
}

void EnterRoom(DevRoomState& st, int room, const runtime::DevRoom& svc)
{
    if (room < 0 || room >= static_cast<int>(DevRoomRoom::Count))
    {
        return;
    }
    st.EnterListPane();
    st.map_room = room;
    if (RoomForTab(st.tab) != room)
    {
        st.tab = FirstTabForRoom(room);
    }
    st.search.clear();
    st.list_cursor = 0;
    st.list_scroll = 0;
    st.action_cursor = 0;
    st.result.clear();
    RefreshAll(st, svc);
}

void CycleChoice(DevRoomState& st, const DevRoomActionView& action, int delta,
                 const runtime::DevRoom& svc)
{
    if (action.id == kActChoiceFormation)
    {
        st.formation_choice =
            (st.formation_choice + delta + kFormationSlotCount) % kFormationSlotCount;
    }
    else if (action.id == kActChoiceTarget)
    {
        int count = svc.character_count != nullptr ? svc.character_count() : kDefaultCharacterSlots;
        if (count <= 0)
        {
            count = kDefaultCharacterSlots;
        }
        st.target_character = (st.target_character + delta + count) % count;
    }
    else
    {
        return;
    }
    const int action_cursor = st.action_cursor;
    RefreshSelection(st, svc);
    st.action_cursor =
        std::clamp(action_cursor, 0, std::max(0, static_cast<int>(st.actions.size()) - 1));
}

// ---- Action execution and result messages ------------------------------------

std::string ItemActionSuccessMessage(int action_id, const DevRoomRow& row,
                                     const runtime::DevRoom& svc)
{
    runtime::DevRoomItem item{};
    int count = 0;
    if (action_id == kActGive1)
    {
        count = 1;
    }
    else if (action_id == kActGive10)
    {
        count = kDevRoomGiveTen;
    }
    else if (action_id == kActGive99)
    {
        count = kDevRoomGiveMax;
    }
    const std::string name =
        svc.item != nullptr && svc.item(row.category, row.id, item) ? item.name : "item";
    return count == 0 ? std::format("Cleared {}.", name)
                      : std::format("Set {} to {}.", name, count);
}

constexpr std::array<std::pair<int, const char*>, 49> kActionSuccessMessages{{
    {kActGiveAll, "Filled all item/equipment records."},
    {kActGiveShopStock, "Added shop stock to the bag."},
    {kActSetMaster, "Assigned master to target."},
    {kActLearnMasterSkills, "Taught master skills to target."},
    {kActLearnAbility, "Learned ability on target."},
    {kActEquipAbility, "Replaced the first ability slot."},
    {kActClearAbilities, "Cleared target's abilities."},
    {kActClearSkillNote, "Cleared the Skill Note."},
    {kActHealParty, "Restored party HP/AP."},
    {kActRestorePartyHpAp, "Restored party HP/AP."},
    {kActMaxZenny, "Set zenny to 9999999."},
    {kActUnlockGenes, "Unlocked all 18 dragon genes."},
    {kActSetLevel1, "Set target level to 1."},
    {kActRefillPartyAp, "Refilled party AP."},
    {kActAllEnemies1Hp, "Set all live enemies to 1 HP."},
    {kActRestoreAllEnemies, "Restored all live enemies to full HP."},
    {kActEnemyHp1, "Set enemy HP to 1."},
    {kActEnemyHpMax, "Restored enemy HP."},
    {kActActorWarpParty, "Moved party to actor."},
    {kActActorBring, "Moved actor to party."},
    {kActActorInteract, "Queued actor interaction."},
    {kActActorToggleHidden, "Toggled actor visibility."},
    {kActSpritePagePrev, "Updated sprite."},
    {kActSpritePageNext, "Updated sprite."},
    {kActSpriteRowPrev, "Updated sprite."},
    {kActSpriteRowNext, "Updated sprite."},
    {kActSpriteClutPrev, "Updated sprite."},
    {kActSpriteClutNext, "Updated sprite."},
    {kActSpritePalette, "Updated sprite."},
    {kActSpriteMirror, "Updated sprite."},
    {kActSpriteDirection, "Updated sprite."},
    {kActFlagSet, "Updated flag."},
    {kActFlagClear, "Updated flag."},
    {kActFlagToggle, "Updated flag."},
    {kActScenarioReset, "Reset scenario step."},
    {kActAllChestsOpen, "Opened all chest flags."},
    {kActAllChestsClear, "Cleared all chest flags."},
    {kActAllSpotsFound, "Marked all search spots found."},
    {kActAllSpotsClear, "Cleared all search spot flags."},
    {kActBgmPrev, "Stepped to previous BGM track."},
    {kActBgmNext, "Stepped to next BGM track."},
    {kActBgmStop, "Stopped BGM playback."},
    {kActEncountersZero, "Cleared encounter steps."},
    {kActEncountersNormal, "Set encounter steps to 100."},
    {kActZennyZero, "Set zenny to 0."},
    {kActZenny10k, "Set zenny to 10000."},
    {kActPartyLowHp, "Set leader HP to 1 for low-HP testing."},
    {kActWarpHub, "Warped to Grand Hall hub (50, 40)."},
    {kActReturnToHall, "Returned to the Grand Hall."},
}};

std::string ActionSuccessMessage(int action_id, const DevRoomRow& row, const runtime::DevRoom& svc)
{
    if (action_id == kActGive1 || action_id == kActGive10 || action_id == kActGive99 ||
        action_id == kActClearItem)
    {
        return ItemActionSuccessMessage(action_id, row, svc);
    }
    if (action_id == kActSetLevel50)
    {
        return std::format("Set target level to {}.", kDevRoomLevelFifty);
    }
    if (action_id == kActSetLevel99)
    {
        return std::format("Set target level to {}.", kDevRoomLevelNinetyNine);
    }
    if (action_id == kActGoAssets)
    {
        return "Opened asset browser.";
    }
    for (const auto& [entry_id, message] : kActionSuccessMessages)
    {
        if (entry_id == action_id)
        {
            return message;
        }
    }
    return "Done.";
}

ActionResult ExecuteExtensionAction(DevRoomState& st, const runtime::DevRoom& svc,
                                    const DevRoomRow& row, OverlayState& ov)
{
    runtime::DevRoomExtension extension{};
    runtime::DevRoomExtensionRecord record{};
    if (!ResolveExtension(svc, row.extension, row.extension_record, extension, record) ||
        record.invoke == nullptr)
    {
        st.result = "Extension entry unavailable.";
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
        return ActionResult::Failed;
    }
    std::array<char, kDevRoomResultCap> message{};
    const bool ran =
        record.invoke(record.context, row.extension_record, message.data(), message.size());
    if (message[0] != '\0')
    {
        st.result = message.data();
    }
    else
    {
        st.result = ran ? "Extension action complete." : "Extension action failed.";
    }
    RefreshAll(st, svc);
    ui::detail::PlayUISfx(ov, ran ? runtime::SkinSfxID::Confirm : runtime::SkinSfxID::Error);
    return ran ? ActionResult::Done : ActionResult::Failed;
}

bool WarpToEncounterArea(const runtime::DevRoom& svc, int encounter_id)
{
    runtime::DevRoomEncounter enc{};
    return svc.scripted != nullptr && svc.scripted(encounter_id, enc) && svc.warp_area != nullptr &&
           svc.warp_area(enc.area);
}

bool FightCurrentBattleFormation(const runtime::DevRoom& svc, int formation_id)
{
    runtime::DevRoomBattleState state{};
    const int area = svc.battle_state != nullptr && svc.battle_state(state) ? state.area : -1;
    return area >= 0 && svc.fight_formation != nullptr && svc.fight_formation(area, formation_id);
}

bool RelocateViaDiagnostics(const runtime::DevRoom& svc)
{
    runtime::DevRoomDiagnostics diag{};
    return svc.diagnostics != nullptr && svc.diagnostics(diag) && svc.warp_area != nullptr &&
           svc.warp_area(diag.area);
}

bool TryExecuteFightAction(const DevRoomState& st, const runtime::DevRoom& svc,
                           const DevRoomRow& row, int id, bool& ok)
{
    if (id == kActFightAreaFormation)
    {
        ok = svc.fight_formation != nullptr && svc.fight_formation(row.id, st.formation_choice);
        return true;
    }
    if (id == kActFightBattleFormation)
    {
        ok = FightCurrentBattleFormation(svc, row.id);
        return true;
    }
    if (id == kActFightEncounter)
    {
        ok = svc.fight_encounter != nullptr && svc.fight_encounter(row.id);
        return true;
    }
    if (id == kActFightEnemyFormation)
    {
        ok = row.formation >= 0 && svc.fight_formation != nullptr &&
             svc.fight_formation(row.area, row.formation);
        return true;
    }
    return false;
}

bool TryExecuteWarpAction(const DevRoomState& st, const runtime::DevRoom& svc,
                          const DevRoomRow& row, int id, bool& ok)
{
    if (TryExecuteFightAction(st, svc, row, id, ok))
    {
        return true;
    }
    switch (id)
    {
    case kActWarpArea:
        ok = svc.warp_area != nullptr && svc.warp_area(row.id);
        return true;
    case kActWarpEncounterArea:
        ok = WarpToEncounterArea(svc, row.id);
        return true;
    case kActWarpEnemyArea:
    case kActAssetWarp:
        ok = svc.warp_area != nullptr && svc.warp_area(row.area);
        return true;
    case kActDiagRelocate:
        ok = RelocateViaDiagnostics(svc);
        return true;
    default:
        return false;
    }
}

bool TryExecuteQueuedAction(const DevRoomState& st, const runtime::DevRoom& svc,
                            const DevRoomRow& row, int id, bool& ok)
{
    if (TryExecuteWarpAction(st, svc, row, id, ok))
    {
        return true;
    }
    if (id == kActJoinCharacter)
    {
        ok = svc.join_character != nullptr && svc.join_character(row.id);
        return true;
    }
    if (id == kActRemoveCharacter)
    {
        ok = svc.remove_character != nullptr && svc.remove_character(row.id);
        return true;
    }
    if (id == kActEnterWorldRoom)
    {
        ok = svc.enter_world_room != nullptr && svc.enter_world_room();
        return true;
    }
    if (id == kActExitWorldRoom)
    {
        ok = svc.exit_world_room != nullptr && svc.exit_world_room();
        return true;
    }
    return false;
}

bool TryExecuteItemAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id, bool& ok)
{
    if (id == kActGiveAll)
    {
        ok = svc.give_all_items != nullptr && svc.give_all_items();
        return true;
    }
    if (id == kActGiveShopStock)
    {
        ok = svc.give_shop_stock != nullptr && svc.give_shop_stock(row.id);
        return true;
    }
    static constexpr std::array<std::pair<int, int>, 4> kGiveCounts{{
        {kActGive1, 1},
        {kActGive10, kDevRoomGiveTen},
        {kActGive99, kDevRoomGiveMax},
        {kActClearItem, 0},
    }};
    for (const auto& [entry_id, count] : kGiveCounts)
    {
        if (entry_id == id)
        {
            ok = svc.give_item != nullptr && svc.give_item(row.category, row.id, count);
            return true;
        }
    }
    return false;
}

bool TryExecutePartyAndAbilityAction(const DevRoomState& st, const runtime::DevRoom& svc,
                                     const DevRoomRow& row, int id, bool& ok)
{
    switch (id)
    {
    case kActSetMaster:
        ok = svc.set_master != nullptr && svc.set_master(st.target_character, row.id);
        return true;
    case kActLearnMasterSkills:
        ok = svc.learn_master_skills != nullptr &&
             svc.learn_master_skills(st.target_character, row.id);
        return true;
    case kActLearnAbility:
        ok = svc.learn_ability != nullptr && svc.learn_ability(st.target_character, row.id);
        return true;
    case kActEquipAbility:
        ok = svc.equip_ability != nullptr && svc.equip_ability(st.target_character, row.id);
        return true;
    case kActClearAbilities:
        ok = svc.clear_abilities != nullptr && svc.clear_abilities(st.target_character);
        return true;
    case kActClearSkillNote:
        ok = svc.clear_skill_note != nullptr && svc.clear_skill_note();
        return true;
    default:
        return false;
    }
}

bool TryExecutePartyStatAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id, bool& ok)
{
    static constexpr std::array<std::pair<int, int>, 3> kLevelTargets{{
        {kActSetLevel50, kDevRoomLevelFifty},
        {kActSetLevel99, kDevRoomLevelNinetyNine},
        {kActSetLevel1, 1},
    }};
    for (const auto& [entry_id, level] : kLevelTargets)
    {
        if (entry_id == id)
        {
            ok = svc.set_level != nullptr && svc.set_level(row.id, level);
            return true;
        }
    }
    switch (id)
    {
    case kActHealParty:
    case kActRestorePartyHpAp:
        ok = (svc.set_battle_party_full != nullptr && svc.set_battle_party_full()) ||
             (svc.heal_party != nullptr && svc.heal_party());
        return true;
    case kActMaxZenny:
        ok = svc.max_zenny != nullptr && svc.max_zenny();
        return true;
    case kActUnlockGenes:
        ok = svc.unlock_genes != nullptr && svc.unlock_genes();
        return true;
    case kActRefillPartyAp:
        ok = svc.refill_party_ap != nullptr && svc.refill_party_ap();
        return true;
    default:
        return false;
    }
}

bool SetAllEnemiesHp(const runtime::DevRoom& svc, bool one_hp)
{
    if (one_hp && svc.set_battle_all_enemies_hp != nullptr && svc.set_battle_all_enemies_hp(1))
    {
        return true;
    }
    runtime::DevRoomBattleState state{};
    if (svc.battle_state == nullptr || !svc.battle_state(state) || !state.active ||
        svc.battle_slots == nullptr || svc.set_enemy_hp == nullptr)
    {
        return false;
    }
    std::array<runtime::DevRoomBattleSlot, kBattleSlotCapacity> slots{};
    const int count = svc.battle_slots(slots.data(), static_cast<int>(slots.size()));
    bool found = false;
    bool ok = true;
    for (int i = 0; i < count; ++i)
    {
        const runtime::DevRoomBattleSlot& slot = slots[static_cast<std::size_t>(i)];
        if (slot.party)
        {
            continue;
        }
        found = true;
        if (!svc.set_enemy_hp(slot.slot, one_hp ? 1 : slot.max_hp))
        {
            ok = false;
        }
    }
    return ok && found;
}

bool TryExecuteSpritePartAction(const runtime::DevRoom& svc, int row_id, int id, bool& ok)
{
    struct SpriteCmd
    {
        int id;
        int part;
        int delta;
    };

    static constexpr std::array<SpriteCmd, 9> kSpriteCmds{{
        {kActSpritePagePrev, kSpritePartPage, -1},
        {kActSpritePageNext, kSpritePartPage, 1},
        {kActSpriteRowPrev, kSpritePartRow, -1},
        {kActSpriteRowNext, kSpritePartRow, 1},
        {kActSpriteClutPrev, kSpritePartClut, -1},
        {kActSpriteClutNext, kSpritePartClut, 1},
        {kActSpritePalette, kSpritePartPalette, 1},
        {kActSpriteMirror, kSpritePartMirror, 1},
        {kActSpriteDirection, kSpritePartDirection, 1},
    }};
    for (const SpriteCmd& cmd : kSpriteCmds)
    {
        if (cmd.id == id)
        {
            ok = svc.cycle_actor_sprite != nullptr &&
                 svc.cycle_actor_sprite(row_id, cmd.part, cmd.delta);
            return true;
        }
    }
    return false;
}

bool TryExecuteActorSpriteAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id,
                                 bool& ok)
{
    if (id == kActActorWarpParty)
    {
        ok = svc.warp_party_to_actor != nullptr && svc.warp_party_to_actor(row.id);
        return true;
    }
    if (id == kActActorBring)
    {
        ok = svc.bring_actor_to_party != nullptr && svc.bring_actor_to_party(row.id);
        return true;
    }
    if (id == kActActorInteract)
    {
        ok = svc.trigger_actor_interaction != nullptr && svc.trigger_actor_interaction(row.id);
        return true;
    }
    if (id == kActActorToggleHidden)
    {
        runtime::DevRoomActor actor{};
        ok = svc.actor != nullptr && svc.actor(row.id, actor) && svc.set_actor_hidden != nullptr &&
             svc.set_actor_hidden(row.id, !actor.hidden);
        return true;
    }
    return TryExecuteSpritePartAction(svc, row.id, id, ok);
}

bool ToggleSingleFlag(const runtime::DevRoom& svc, int flag_id)
{
    runtime::DevRoomFlag flag{};
    return svc.flag != nullptr && svc.flag(flag_id, flag) && svc.set_flag != nullptr &&
           svc.set_flag(flag_id, !flag.value);
}

bool TryExecuteFlagAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id, bool& ok)
{
    switch (id)
    {
    case kActFlagSet:
    case kActFlagClear:
        ok = svc.set_flag != nullptr && svc.set_flag(row.id, id == kActFlagSet);
        return true;
    case kActFlagToggle:
        ok = ToggleSingleFlag(svc, row.id);
        return true;
    case kActScenarioReset:
        ok = svc.reset_scenario_step != nullptr && svc.reset_scenario_step();
        return true;
    case kActAllChestsOpen:
    case kActAllChestsClear:
        ok = svc.set_all_chests != nullptr && svc.set_all_chests(id == kActAllChestsOpen);
        return true;
    case kActAllSpotsFound:
    case kActAllSpotsClear:
        ok = svc.set_all_search_spots != nullptr &&
             svc.set_all_search_spots(id == kActAllSpotsFound);
        return true;
    default:
        return false;
    }
}

bool TryExecuteLabAction(const runtime::DevRoom& svc, int id, bool& ok)
{
    constexpr int kMaxBgmTrack = 255;
    constexpr int kDefaultEncounterSteps = 100;
    constexpr int kLabZennyPreset = 10000;
    constexpr int kHallHubArea = 190;
    constexpr int kHallHubX = 50;
    constexpr int kHallHubY = 40;
    runtime::DevRoomDiagnostics diag{};
    switch (id)
    {
    case kActBgmPrev:
        ok = svc.diagnostics != nullptr && svc.diagnostics(diag) && svc.set_bgm != nullptr &&
             svc.set_bgm(std::max(0, diag.bgm - 1));
        return true;
    case kActBgmNext:
        ok = svc.diagnostics != nullptr && svc.diagnostics(diag) && svc.set_bgm != nullptr &&
             svc.set_bgm(std::min(kMaxBgmTrack, diag.bgm + 1));
        return true;
    case kActBgmStop:
        ok = svc.set_bgm != nullptr && svc.set_bgm(0);
        return true;
    case kActEncountersZero:
        ok = svc.set_encounter_steps != nullptr && svc.set_encounter_steps(0);
        return true;
    case kActEncountersNormal:
        ok = svc.set_encounter_steps != nullptr && svc.set_encounter_steps(kDefaultEncounterSteps);
        return true;
    case kActZennyZero:
        ok = svc.set_zenny != nullptr && svc.set_zenny(0);
        return true;
    case kActZenny10k:
        ok = svc.set_zenny != nullptr && svc.set_zenny(kLabZennyPreset);
        return true;
    case kActPartyLowHp:
        ok = svc.set_party_stats != nullptr && svc.set_party_stats(0, 1, -1);
        return true;
    case kActWarpHub:
        ok = svc.warp_area_at != nullptr && svc.warp_area_at(kHallHubArea, kHallHubX, kHallHubY);
        return true;
    case kActReturnToHall:
        ok = svc.return_to_hall != nullptr && svc.return_to_hall();
        return true;
    default:
        return false;
    }
}

bool ExecuteImmediateAction(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row,
                            int id)
{
    bool ok = false;
    if (TryExecuteItemAction(svc, row, id, ok) ||
        TryExecutePartyAndAbilityAction(st, svc, row, id, ok) ||
        TryExecutePartyStatAction(svc, row, id, ok) ||
        TryExecuteActorSpriteAction(svc, row, id, ok) || TryExecuteFlagAction(svc, row, id, ok) ||
        TryExecuteLabAction(svc, id, ok))
    {
        return ok;
    }
    if (id == kActAllEnemies1Hp || id == kActRestoreAllEnemies)
    {
        return SetAllEnemiesHp(svc, id == kActAllEnemies1Hp);
    }
    if (id == kActEnemyHp1 || id == kActEnemyHpMax)
    {
        return svc.set_enemy_hp != nullptr &&
               svc.set_enemy_hp(row.id, id == kActEnemyHp1 ? 1 : row.max_hp);
    }
    if (id == kActGoAssets)
    {
        st.tab = static_cast<int>(DevRoomTab::Assets);
        st.map_room = RoomForTab(st.tab);
        st.search.clear();
        st.list_cursor = 0;
        st.list_scroll = 0;
        return true;
    }
    return false;
}

ActionResult ExecuteAction(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row,
                           const DevRoomActionView& action, OverlayState& ov)
{
    const int id = action.id;
    if (id == kActExtension)
    {
        return ExecuteExtensionAction(st, svc, row, ov);
    }
    if (id == kActCycleBattleReveal)
    {
        if (ov.cfg.host.settings == nullptr)
        {
            st.result = "Settings unavailable.";
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
            return ActionResult::Failed;
        }
        static constexpr std::array<const char*, 3> kRevealLabels = {"Off", "Silhouette", "Cutout"};
        const int next = (ov.cfg.host.settings->battle_occlusion_reveal + 1) % 3;
        ov.cfg.host.settings->battle_occlusion_reveal = next;
        st.result = std::format("Battle occlusion reveal: {}",
                                kRevealLabels[static_cast<std::size_t>(next)]);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
        return ActionResult::Done;
    }
    bool ok = false;
    if (TryExecuteQueuedAction(st, svc, row, id, ok))
    {
        if (ok)
        {
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
            ui::detail::CloseAllMenus(ov);
            return ActionResult::Close;
        }
        st.result = "Action rejected. Enter the field first.";
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
        return ActionResult::Failed;
    }
    ok = ExecuteImmediateAction(st, svc, row, id);
    if (ok)
    {
        st.result = ActionSuccessMessage(id, row, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
        RefreshAll(st, svc);
        return ActionResult::Done;
    }
    st.result = "Action failed.";
    ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
    return ActionResult::Failed;
}

// ---- Overlay drawing ----------------------------------------------------------

// NOLINTBEGIN(readability-magic-numbers, readability-math-missing-parentheses)
std::string_view NextWrappedWord(std::string_view text, std::size_t& pos)
{
    while (pos < text.size() && text[pos] == ' ')
    {
        ++pos;
    }
    if (pos >= text.size())
    {
        return {};
    }
    const std::size_t end = text.find(' ', pos);
    const std::size_t next = end == std::string_view::npos ? text.size() : end;
    const std::string_view word = text.substr(pos, next - pos);
    pos = next;
    return word;
}

void EmitWrappedLine(const Canvas& c, std::string_view value, float x, float& y, float max_w,
                     float font, float line_h, Color4 col, float alpha, const ui::UITheme& ui_theme,
                     int& lines)
{
    DrawUIText(c, {x, y}, font, col, alpha, FitUIText(c, value, font, max_w, ui_theme), ui_theme);
    y += line_h;
    ++lines;
}

void WrapNextWord(const Canvas& c, std::string_view word, std::string& line, float x, float& y,
                  float max_w, float font, float line_h, Color4 col, float alpha,
                  const ui::UITheme& ui_theme, int& lines, int max_lines)
{
    std::string candidate = line.empty() ? std::string(word) : line + " " + std::string(word);
    const bool overflows = MeasureUIText(c, candidate, font, ui_theme).x > max_w;
    if (!line.empty() && overflows)
    {
        EmitWrappedLine(c, line, x, y, max_w, font, line_h, col, alpha, ui_theme, lines);
        line.clear();
        candidate = std::string(word);
    }
    if (lines >= max_lines)
    {
        return;
    }
    if (line.empty() && MeasureUIText(c, candidate, font, ui_theme).x > max_w)
    {
        EmitWrappedLine(c, candidate, x, y, max_w, font, line_h, col, alpha, ui_theme, lines);
        return;
    }
    line = std::move(candidate);
}

float DrawWrappedText(const Canvas& c, std::string_view text, float x, float y, float max_w,
                      float font, float line_h, Color4 col, float alpha,
                      const ui::UITheme& ui_theme, int max_lines = kDrawAllLines)
{
    if (text.empty() || max_lines <= 0)
    {
        return y;
    }
    std::string line;
    int lines = 0;
    std::size_t pos = 0;
    while (lines < max_lines)
    {
        const std::string_view word = NextWrappedWord(text, pos);
        if (word.empty())
        {
            break;
        }
        WrapNextWord(c, word, line, x, y, max_w, font, line_h, col, alpha, ui_theme, lines,
                     max_lines);
    }
    if (!line.empty() && lines < max_lines)
    {
        EmitWrappedLine(c, line, x, y, max_w, font, line_h, col, alpha, ui_theme, lines);
    }
    return y;
}

[[nodiscard]] std::size_t RoomCatalogCount(const DevRoomState& st, int room) noexcept
{
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::Arena:
        return st.actors.size() + st.flags.size();
    case DevRoomRoom::World:
        return st.areas.size() + st.assets.size();
    case DevRoomRoom::Bestiary:
        return st.enemies.size() + st.encounters.size();
    case DevRoomRoom::Inventory:
        return st.items.size() + st.shops.size();
    case DevRoomRoom::Training:
        return st.abilities.size() + st.masters.size();
    case DevRoomRoom::Count:
        break;
    }
    return 0U;
}

[[nodiscard]] Color4 ClassifyActionTone(std::string_view label, const ui::UITheme& ui_theme)
{
    const std::string lower = Lower(label);
    const bool destructive = lower.contains("clear") || lower.contains("reset") ||
                             lower.contains("1 hp") || lower.contains("delete") ||
                             lower.contains("kill") || lower.contains("remove") ||
                             lower.contains("drain");
    if (destructive)
    {
        return ui_theme.danger;
    }
    const bool safe_boost = lower.contains("restore") || lower.contains("heal") ||
                            lower.contains("give") || lower.contains("learn") ||
                            lower.contains("max") || lower.contains("unlock") ||
                            lower.contains("grant");
    if (safe_boost)
    {
        return ui_theme.accent;
    }
    return ui_theme.text_primary;
}

[[nodiscard]] Color4 ClassifyResultTone(std::string_view result, const ui::UITheme& ui_theme)
{
    const std::string lower = Lower(result);
    if (lower.contains("fail") || lower.contains("error") || lower.contains("locked") ||
        lower.contains("cannot") || lower.contains("invalid") || lower.contains("unable"))
    {
        return ui_theme.danger;
    }
    if (lower.contains("cleared") || lower.contains("removed") || lower.contains("reset"))
    {
        return Color4{0.96F, 0.72F, 0.28F, 1.0F};
    }
    return Color4{0.42F, 0.84F, 0.50F, 1.0F};
}

void DrawFooterStatusPill(const Canvas& c, const Rect& footer, std::string_view status,
                          const ui::UITheme& ui_theme, float font)
{
    if (status.empty())
    {
        return;
    }
    const float pill_font = font * 0.84F;
    const float max_w = footer.W() * 0.45F;
    const float pad_x = font * 0.55F;
    const std::string fitted = FitUIText(c, status, pill_font, max_w - (pad_x * 2.0F), ui_theme);
    const Vec2 measured = MeasureUIText(c, fitted, pill_font, ui_theme);
    const float pill_w = measured.x + (pad_x * 2.0F);
    const Rect pill{footer.x1 - pill_w, footer.y0 + ((footer.H() - (font * 1.28F)) * 0.5F),
                    footer.x1, footer.y0 + ((footer.H() + (font * 1.28F)) * 0.5F)};
    const Color4 tone = ClassifyResultTone(status, ui_theme);
    c.Fill(pill, Color(tone, 0.16F), font * 0.35F);
    c.Border(pill, Color(tone, 0.72F), c.Px(1.2F), font * 0.35F);
    c.Note(ProbeKind::Region, "dev_room_status_pill", pill);
    DrawUIText(c, {pill.x0 + pad_x, pill.y0 + ((pill.H() - measured.y) * 0.5F)}, pill_font, tone,
               1.0F, fitted, ui_theme, true);
}

float DrawDevRoomHeader(const Canvas& c, const Rect& panel, const DevRoomState& st,
                        const ui::UITheme& ui_theme, float font, float pad)
{
    const float title_size = font * 1.15F;
    const float x = panel.x0 + pad;
    float y = panel.y0 + pad;
    DrawUIText(c, {x, y}, title_size, ui_theme.accent, 1.0F, "DEV ROOM", ui_theme, true);
    const char* warning = "Live save edits: use a disposable save.";
    const float warn_w = MeasureUIText(c, warning, font * 0.9F, ui_theme).x;
    const float warn_x = std::max(x + MeasureUIText(c, "DEV ROOM", title_size, ui_theme).x + pad,
                                  panel.x1 - pad - warn_w);
    const float pill_pad = font * 0.45F;
    const Rect warn_pill{warn_x - pill_pad, y - font * 0.08F, panel.x1 - pad, y + font * 1.38F};
    c.Fill(warn_pill, Color(ui_theme.danger, 0.14F), font * 0.35F);
    c.Border(warn_pill, Color(ui_theme.danger, 0.55F), c.Px(1.0F), font * 0.35F);
    DrawUIText(c, {warn_x, y + (title_size - font * 0.9F) * 0.55F}, font * 0.9F, ui_theme.danger,
               1.0F, warning, ui_theme);
    y += font * 1.75F;
    const int room_idx = std::clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const int tab_idx = std::clamp(st.tab, 0, static_cast<int>(DevRoomTab::Count) - 1);
    if (!st.InMapView())
    {
        const std::string crumb = std::format(
            "Map  /  {}  /  {}   ({} entries)", kRoomInfo[static_cast<std::size_t>(room_idx)].title,
            kTabNames[static_cast<std::size_t>(tab_idx)], st.rows.size());
        DrawUIText(c, {x, y}, font * 0.92F, ui_theme.text_secondary, 1.0F, crumb, ui_theme);
        const std::string_view quick = "Q/E Tab  |  Esc Map";
        const float qw = MeasureUIText(c, quick, font * 0.82F, ui_theme).x;
        DrawUIText(c, {panel.x1 - pad - qw, y}, font * 0.82F, ui_theme.text_muted, 1.0F, quick,
                   ui_theme);
    }
    else
    {
        DrawUIText(c, {x, y}, font * 0.92F, ui_theme.text_secondary, 1.0F,
                   "Map: press 1-5 to jump straight into a hall, or arrows + Confirm.", ui_theme);
        const std::string_view quick = "1-5 Hall  |  Esc Close";
        const float qw = MeasureUIText(c, quick, font * 0.82F, ui_theme).x;
        DrawUIText(c, {panel.x1 - pad - qw, y}, font * 0.82F, ui_theme.text_muted, 1.0F, quick,
                   ui_theme);
    }
    return panel.y0 + pad + font * 2.85F;
}

void DrawTabButton(const Canvas& c, const Rect& tab, int tab_id, bool selected,
                   const ui::UITheme& ui_theme, float font, float tab_font, float radius)
{
    const Color4 fill = selected ? ui_theme.accent_tint : ui_theme.card;
    c.Fill(tab, Color(fill, selected ? 0.96F : 0.68F), radius);
    c.Border(tab, Color(selected ? ui_theme.accent : ui_theme.border, selected ? 1.0F : 0.55F),
             c.Px(selected ? 1.8F : 1.0F), radius);
    if (selected)
    {
        const float bar_w = std::max(c.Px(2.0F), font * 0.16F);
        c.Fill({tab.x0 + font * 0.35F, tab.y0 + font * 0.3F, tab.x0 + font * 0.35F + bar_w,
                tab.y1 - font * 0.3F},
               Color(ui_theme.accent, 1.0F), bar_w * 0.5F);
    }
    const std::string label = FitUIText(c, kTabNames[static_cast<std::size_t>(tab_id)], tab_font,
                                        tab.W() - font * 1.2F, ui_theme);
    const Vec2 measured = MeasureUIText(c, label, tab_font, ui_theme);
    DrawUIText(c, {tab.x0 + (tab.W() - measured.x) * 0.5F, tab.y0 + (tab.H() - measured.y) * 0.5F},
               tab_font, selected ? ui_theme.text_primary : ui_theme.text_secondary, 1.0F, label,
               ui_theme, selected);
}

void DrawTabStrip(const Canvas& c, const DevRoomState& st, const Rect& area,
                  const ui::UITheme& ui_theme, float font)
{
    const float tab_font = font * 0.95F;
    const float radius = font * 0.35F;
    const int room = std::clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const auto tabs = TabsForRoom(room);
    const int count = CountRoomTabs(tabs);
    if (count <= 0)
    {
        return;
    }
    const float gap = font * 0.35F;
    const float tab_w =
        (area.W() - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
    for (int i = 0; i < count; ++i)
    {
        const int tab_id = tabs[static_cast<std::size_t>(i)];
        const Rect tab{area.x0 + (tab_w + gap) * static_cast<float>(i), area.y0,
                       area.x0 + (tab_w + gap) * static_cast<float>(i) + tab_w, area.y1};
        DrawTabButton(c, tab, tab_id, tab_id == st.tab, ui_theme, font, tab_font, radius);
    }
}

void DrawRoomGlyph(const Canvas& c, int room, const Rect& r, const ui::UITheme& ui_theme,
                   float font)
{
    const float s = std::min(r.W(), r.H());
    const Color32 ink = Color(ui_theme.accent, 0.95F);
    const Color32 paper = Color(ui_theme.card, 1.0F);
    const float cx = (r.x0 + r.x1) * 0.5F;
    const float cy = (r.y0 + r.y1) * 0.5F;
    const float th = std::max(c.Px(1.2F), font * 0.08F);
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::World:
        c.Border({cx - s * 0.34F, cy - s * 0.26F, cx + s * 0.34F, cy + s * 0.26F}, ink, th * 0.8F,
                 s * 0.04F);
        c.Line({cx - s * 0.12F, cy - s * 0.26F}, {cx - s * 0.12F, cy + s * 0.26F}, ink, th * 0.7F);
        c.Line({cx + s * 0.12F, cy - s * 0.26F}, {cx + s * 0.12F, cy + s * 0.26F}, ink, th * 0.7F);
        c.CircleFilled({cx, cy}, s * 0.07F, ink);
        break;
    case DevRoomRoom::Bestiary:
        c.CircleFilled({cx, cy}, s * 0.34F, ink);
        c.CircleFilled({cx, cy}, s * 0.24F, paper);
        c.CircleFilled({cx + s * 0.06F, cy - s * 0.02F}, s * 0.09F, ink);
        break;
    case DevRoomRoom::Inventory:
        c.Border({cx - s * 0.26F, cy - s * 0.14F, cx + s * 0.26F, cy + s * 0.32F}, ink, th,
                 s * 0.1F);
        c.Line({cx - s * 0.17F, cy - s * 0.15F}, {cx - s * 0.09F, cy - s * 0.34F}, ink, th);
        c.Line({cx + s * 0.17F, cy - s * 0.15F}, {cx + s * 0.09F, cy - s * 0.34F}, ink, th);
        c.Line({cx - s * 0.09F, cy - s * 0.34F}, {cx + s * 0.09F, cy - s * 0.34F}, ink, th);
        c.CircleFilled({cx, cy + s * 0.09F}, s * 0.07F, ink);
        break;
    case DevRoomRoom::Training:
        c.Border({cx - s * 0.3F, cy - s * 0.3F, cx + s * 0.3F, cy + s * 0.3F}, ink, th, s * 0.04F);
        c.Line({cx, cy - s * 0.3F}, {cx, cy + s * 0.3F}, ink, th * 0.8F);
        c.Line({cx - s * 0.18F, cy - s * 0.12F}, {cx - s * 0.06F, cy - s * 0.12F}, ink, th * 0.7F);
        c.Line({cx + s * 0.06F, cy - s * 0.12F}, {cx + s * 0.18F, cy - s * 0.12F}, ink, th * 0.7F);
        break;
    case DevRoomRoom::Arena:
    default:
        c.Border({cx - s * 0.34F, cy - s * 0.28F, cx + s * 0.34F, cy + s * 0.16F}, ink, th,
                 s * 0.06F);
        c.Fill({cx - s * 0.25F, cy - s * 0.19F, cx + s * 0.25F, cy + s * 0.06F},
               Color(ui_theme.accent_tint, 0.85F), s * 0.03F);
        c.Line({cx - s * 0.16F, cy + s * 0.18F}, {cx + s * 0.16F, cy + s * 0.18F}, ink, th);
        c.Line({cx, cy + s * 0.16F}, {cx, cy + s * 0.26F}, ink, th);
        c.Line({cx - s * 0.18F, cy + s * 0.28F}, {cx + s * 0.18F, cy + s * 0.28F}, ink, th);
        break;
    }
}

void DrawCozyDeskCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme, float font,
                        float th, float radius)
{
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    const Color4 muted = ui_theme.text_secondary;
    const Color4 card_active = ui_theme.card_active;
    c.Fill(cell, Color(tint, 0.18F), radius);
    c.Border(cell, Color(ui_theme.border, 0.45F), th * 0.7F, radius);
    const float dx0 = cell.x0 + cell.W() * 0.12F;
    const float dx1 = cell.x1 - cell.W() * 0.12F;
    c.Fill({dx0, cell.y0 + cell.H() * 0.58F, dx1, cell.y0 + cell.H() * 0.72F}, Color(muted, 0.55F),
           font * 0.25F);
    const Rect mon{cell.x0 + cell.W() * 0.22F, cell.y0 + cell.H() * 0.26F,
                   cell.x0 + cell.W() * 0.66F, cell.y0 + cell.H() * 0.53F};
    c.Fill(mon, Color(ui_theme.card, 0.98F), font * 0.2F);
    c.Border(mon, Color(accent, 0.95F), th, font * 0.2F);
    c.Fill({mon.x0 + mon.W() * 0.12F, mon.y0 + mon.H() * 0.24F, mon.x1 - mon.W() * 0.12F,
            mon.y0 + mon.H() * 0.68F},
           Color(tint, 0.9F), font * 0.12F);
    c.Line({(mon.x0 + mon.x1) * 0.5F, mon.y1},
           {(mon.x0 + mon.x1) * 0.5F, cell.y0 + cell.H() * 0.58F}, Color(accent, 0.9F), th);
    const Vec2 mug{cell.x0 + cell.W() * 0.78F, cell.y0 + cell.H() * 0.56F};
    c.Fill({mug.x - cell.W() * 0.07F, mug.y, mug.x + cell.W() * 0.07F, mug.y + cell.H() * 0.1F},
           Color(accent, 0.85F), font * 0.18F);
    c.CircleFilled({mug.x + cell.W() * 0.08F, mug.y + cell.H() * 0.05F}, cell.W() * 0.045F,
                   Color(accent, 0.85F));
    c.CircleFilled({mug.x + cell.W() * 0.08F, mug.y + cell.H() * 0.05F}, cell.W() * 0.03F,
                   Color(card_active, 1.0F));
    c.Line({cell.x0 + cell.W() * 0.14F, cell.y0 + cell.H() * 0.25F},
           {cell.x0 + cell.W() * 0.14F, cell.y0 + cell.H() * 0.63F}, Color(muted, 0.7F), th * 0.9F);
    c.TriangleFilled({cell.x0 + cell.W() * 0.05F, cell.y0 + cell.H() * 0.25F},
                     {cell.x0 + cell.W() * 0.14F, cell.y0 + cell.H() * 0.12F},
                     {cell.x0 + cell.W() * 0.23F, cell.y0 + cell.H() * 0.25F}, Color(accent, 0.7F));
}

void DrawCozyTeaCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme, float font,
                       float th, float radius)
{
    const Color4 card_active = ui_theme.card_active;
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    c.Fill(cell, Color(card_active, 0.35F), radius);
    c.Border(cell, Color(ui_theme.border, 0.35F), th * 0.7F, radius);
    const Vec2 cup{cell.x0 + cell.W() * 0.48F, cell.y0 + cell.H() * 0.58F};
    c.Fill({cup.x - cell.W() * 0.16F, cup.y - cell.H() * 0.11F, cup.x + cell.W() * 0.16F,
            cup.y + cell.H() * 0.14F},
           Color(tint, 0.9F), font * 0.35F);
    c.Border({cup.x - cell.W() * 0.16F, cup.y - cell.H() * 0.11F, cup.x + cell.W() * 0.16F,
              cup.y + cell.H() * 0.14F},
             Color(accent, 0.9F), th, font * 0.35F);
    c.Border({cup.x + cell.W() * 0.12F, cup.y - cell.H() * 0.03F, cup.x + cell.W() * 0.27F,
              cup.y + cell.H() * 0.07F},
             Color(accent, 0.9F), th * 0.9F, font * 0.25F);
    for (int i = 0; i < 3; ++i)
    {
        const float sx = cell.x0 + cell.W() * (0.24F + 0.17F * static_cast<float>(i));
        c.Line({sx, cell.y0 + cell.H() * 0.30F},
               {sx + cell.W() * 0.03F, cell.y0 + cell.H() * 0.21F}, Color(accent, 0.55F),
               th * 0.8F);
    }
    for (int i = 0; i < 3; ++i)
    {
        const Vec2 star{cell.x0 + cell.W() * (0.18F + 0.29F * static_cast<float>(i)),
                        cell.y0 + cell.H() * (0.22F + (i % 2 == 0 ? 0.0F : 0.16F))};
        c.CircleFilled(star, std::max(c.Px(1.3F), font * 0.11F), Color(accent, 0.75F));
    }
}

void DrawCozyArmchairCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme,
                            float font, float th, float radius)
{
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    const Color4 muted = ui_theme.text_secondary;
    c.Fill(cell, Color(tint, 0.16F), radius);
    c.Border(cell, Color(ui_theme.border, 0.4F), th * 0.7F, radius);
    const Rect chair{cell.x0 + cell.W() * 0.22F, cell.y0 + cell.H() * 0.3F,
                     cell.x0 + cell.W() * 0.78F, cell.y0 + cell.H() * 0.76F};
    c.Fill(chair, Color(ui_theme.card, 0.98F), font * 0.45F);
    c.Border(chair, Color(accent, 0.8F), th, font * 0.45F);
    c.Fill({chair.x0 + chair.W() * 0.16F, chair.y0 + chair.H() * 0.1F, chair.x1 - chair.W() * 0.16F,
            chair.y0 + chair.H() * 0.52F},
           Color(tint, 0.85F), font * 0.35F);
    c.Fill({chair.x0 - chair.W() * 0.07F, chair.y0 + chair.H() * 0.42F, chair.x0 + chair.W() * 0.1F,
            chair.y1},
           Color(accent, 0.65F), font * 0.3F);
    c.Fill({chair.x1 - chair.W() * 0.1F, chair.y0 + chair.H() * 0.42F, chair.x1 + chair.W() * 0.07F,
            chair.y1},
           Color(accent, 0.65F), font * 0.3F);
    c.CircleFilled({cell.x0 + cell.W() * 0.82F, cell.y0 + cell.H() * 0.78F}, cell.W() * 0.09F,
                   Color(muted, 0.45F));
}

void DrawCozyBookshelfCorner(const Canvas& c, const Rect& cell, const ui::UITheme& ui_theme,
                             float font, float th, float radius)
{
    const Color4 card_active = ui_theme.card_active;
    const Color4 accent = ui_theme.accent;
    const Color4 tint = ui_theme.accent_tint;
    const Color4 muted = ui_theme.text_secondary;
    c.Fill(cell, Color(card_active, 0.3F), radius);
    c.Border(cell, Color(ui_theme.border, 0.35F), th * 0.7F, radius);
    const float bx0 = cell.x0 + cell.W() * 0.16F;
    const float bx1 = cell.x0 + cell.W() * 0.58F;
    for (int i = 0; i < 3; ++i)
    {
        const float by0 = cell.y0 + cell.H() * (0.3F + 0.17F * static_cast<float>(i));
        c.Fill({bx0, by0, bx1, by0 + cell.H() * 0.1F}, Color(i == 1 ? accent : tint, 0.8F),
               font * 0.12F);
    }
    c.Fill({cell.x0 + cell.W() * 0.66F, cell.y0 + cell.H() * 0.64F, cell.x0 + cell.W() * 0.88F,
            cell.y0 + cell.H() * 0.82F},
           Color(muted, 0.6F), font * 0.2F);
    c.Line({cell.x0 + cell.W() * 0.77F, cell.y0 + cell.H() * 0.64F},
           {cell.x0 + cell.W() * 0.77F, cell.y0 + cell.H() * 0.36F}, Color(accent, 0.8F), th);
    for (int i = 0; i < 4; ++i)
    {
        const float leaf_x = cell.x0 + cell.W() * (0.64F + 0.09F * static_cast<float>(i));
        const float leaf_y = cell.y0 + cell.H() * (0.42F - 0.06F * static_cast<float>(i % 2));
        c.CircleFilled({leaf_x, leaf_y}, cell.W() * 0.075F, Color(accent, 0.65F));
    }
}

// Small vector vignettes in the empty corners of the plus-shaped map keep the
// screen feeling like a den without competing with the room cards.
void DrawCozyCornerArt(const Canvas& c, const Rect& map_rect, float cell, float gap,
                       const ui::UITheme& ui_theme, float font)
{
    const float gx = map_rect.x0 + (map_rect.W() - cell * 3.0F) * 0.5F;
    const float gy = map_rect.y0 + (map_rect.H() - cell * 3.0F) * 0.5F;
    const float half = gap * 0.5F;
    const float radius = font * 0.5F;
    const auto cell_rect = [&](int col, int row)
    {
        return Rect{gx + static_cast<float>(col) * cell + half,
                    gy + static_cast<float>(row) * cell + half,
                    gx + static_cast<float>(col + 1) * cell - half,
                    gy + static_cast<float>(row + 1) * cell - half};
    };
    const float th = std::max(c.Px(1.0F), font * 0.08F);
    DrawCozyDeskCorner(c, cell_rect(0, 0), ui_theme, font, th, radius);
    DrawCozyTeaCorner(c, cell_rect(2, 0), ui_theme, font, th, radius);
    DrawCozyArmchairCorner(c, cell_rect(0, 2), ui_theme, font, th, radius);
    DrawCozyBookshelfCorner(c, cell_rect(2, 2), ui_theme, font, th, radius);
}

Rect RoomRect(const Rect& map_rect, float cell, int room)
{
    const float gap = cell * 0.08F;
    const float x0 = map_rect.x0 + (map_rect.W() - cell * 3.0F) * 0.5F +
                     static_cast<float>(kRoomCol[static_cast<std::size_t>(room)]) * cell +
                     gap * 0.5F;
    const float y0 = map_rect.y0 + (map_rect.H() - cell * 3.0F) * 0.5F +
                     static_cast<float>(kRoomRow[static_cast<std::size_t>(room)]) * cell +
                     gap * 0.5F;
    return {x0, y0, x0 + cell - gap, y0 + cell - gap};
}

void DrawMapRoomCard(const Canvas& c, const DevRoomState& st, const Rect& rect, int room,
                     const ui::UITheme& ui_theme, float font)
{
    const RoomInfo& info = kRoomInfo[static_cast<std::size_t>(room)];
    const bool selected = st.map_room == room;
    const float radius = font * 0.55F;
    if (selected)
    {
        const float glow = c.Px(3.0F);
        c.Fill({rect.x0 - glow, rect.y0 - glow, rect.x1 + glow, rect.y1 + glow},
               Color(ui_theme.accent, 0.18F), radius + glow * 0.5F);
    }
    c.Fill(rect, Color(selected ? ui_theme.accent_tint : ui_theme.card, 0.98F), radius);
    c.Border(rect, Color(selected ? ui_theme.accent : ui_theme.border, 1.0F),
             c.Px(selected ? 2.6F : 1.1F), radius);
    const float inset = font * 0.55F;
    const Rect glyph_rect{rect.x0 + inset, rect.y0 + inset, rect.x0 + inset + font * 1.55F,
                          rect.y0 + inset + font * 1.55F};
    c.Fill(glyph_rect, Color(selected ? ui_theme.card : ui_theme.accent_tint, 0.85F), font * 0.35F);
    DrawRoomGlyph(c, room, glyph_rect, ui_theme, font);
    const float tx = glyph_rect.x1 + font * 0.45F;
    float ty = rect.y0 + inset + font * 0.05F;
    const std::string title_with_key = std::format("[{}] {}", room + 1, info.title);
    DrawUIText(c, {tx, ty}, font * 0.98F, ui_theme.text_primary, 1.0F,
               FitUIText(c, title_with_key, font * 0.98F, rect.x1 - tx - inset, ui_theme), ui_theme,
               true);
    ty += font * 1.28F;
    const std::string badge = std::format("{} entries", RoomCatalogCount(st, room));
    const float badge_font = font * 0.72F;
    const float bw = MeasureUIText(c, badge, badge_font, ui_theme).x + (font * 0.55F);
    const Rect count_pill{tx, ty, std::min(rect.x1 - inset, tx + bw), ty + (font * 1.02F)};
    c.Fill(count_pill, Color(selected ? ui_theme.card : ui_theme.accent_tint, 0.88F), font * 0.3F);
    c.Border(count_pill, Color(selected ? ui_theme.accent : ui_theme.border, 0.55F), c.Px(1.0F),
             font * 0.3F);
    DrawUIText(c, {count_pill.x0 + font * 0.27F, ty + font * 0.12F}, badge_font,
               selected ? ui_theme.accent : ui_theme.text_secondary, 1.0F,
               FitUIText(c, badge, badge_font, count_pill.W() - font * 0.4F, ui_theme), ui_theme,
               true);
    ty += font * 1.38F;
    DrawUIText(c, {rect.x0 + inset, ty}, font * 0.78F, ui_theme.text_secondary, 1.0F,
               FitUIText(c, info.short_label, font * 0.78F, rect.W() - inset * 2.0F, ui_theme),
               ui_theme);
    if (selected)
    {
        DrawUIText(c, {rect.x0 + inset, rect.y1 - inset - font * 0.85F}, font * 0.8F,
                   ui_theme.accent, 1.0F, "> enter hall", ui_theme, true);
    }
}

void DrawMapInfoFooter(const Canvas& c, const DevRoomState& st, const Rect& info_rect, float tx,
                       float ty, float max_w, const ui::UITheme& ui_theme, float font, float pad)
{
    ty = std::max(ty + font * 0.25F, info_rect.y1 - pad - font * 2.9F);
    c.Fill({tx, ty, info_rect.x1 - pad, ty + c.Px(1.0F)}, Color(ui_theme.border, 0.55F));
    ty += font * 0.45F;
    DrawUIText(
        c, {tx, ty}, font * 0.82F, ui_theme.text_muted, 1.0F,
        FitUIText(
            c,
            std::format("{} areas · {} scripted · {} items · {} abilities · {} shops · {} masters",
                        st.areas.size(), st.encounters.size(), st.items.size(), st.abilities.size(),
                        st.shops.size(), st.masters.size()),
            font * 0.82F, max_w, ui_theme),
        ui_theme);
    ty += font * 1.15F;
    DrawUIText(c, {tx, ty}, font * 0.76F, ui_theme.text_muted, 1.0F,
               FitUIText(c, "1-5: jump  |  Confirm: enter  |  Arrows/Tab: move  |  Back: close",
                         font * 0.76F, max_w, ui_theme),
               ui_theme);
    ty += font * 0.95F;
    DrawUIText(c, {tx, ty}, font * 0.76F, ui_theme.accent, 0.9F,
               FitUIText(c, "Pick a hall, then pick a tab. Everything is live; use a spare save.",
                         font * 0.76F, max_w, ui_theme),
               ui_theme);
}

void DrawMapInfoPanel(const Canvas& c, const DevRoomState& st, const Rect& info_rect,
                      const ui::UITheme& ui_theme, float font, float pad)
{
    float ty = info_rect.y0 + pad;
    const float tx = info_rect.x0 + pad;
    const float max_w = info_rect.W() - pad * 2.0F;
    const int room = std::clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const RoomInfo& info = kRoomInfo[static_cast<std::size_t>(room)];
    const Rect label_pill{tx, ty - font * 0.1F,
                          tx + MeasureUIText(c, "HALL", font * 0.75F, ui_theme).x + font * 0.9F,
                          ty + font * 1.05F};
    c.Fill(label_pill, Color(ui_theme.accent_tint, 0.9F), font * 0.35F);
    DrawUIText(c, {label_pill.x0 + font * 0.45F, ty + font * 0.04F}, font * 0.75F, ui_theme.accent,
               1.0F, "HALL", ui_theme, true);
    DrawUIText(c, {tx + label_pill.W() + font * 0.6F, ty}, font * 1.2F, ui_theme.text_primary, 1.0F,
               info.title, ui_theme, true);
    ty += font * 1.7F;
    DrawUIText(c, {tx, ty}, font * 0.78F, ui_theme.accent, 1.0F, info.short_label, ui_theme);
    ty += font * 1.25F;
    ty = DrawWrappedText(c, info.description, tx, ty, max_w, font * 0.82F, font * 1.2F,
                         ui_theme.text_primary, 1.0F, ui_theme, 3);
    ty += font * 0.35F;
    c.Fill({tx, ty, info_rect.x1 - pad, ty + c.Px(1.0F)}, Color(ui_theme.border, 0.7F));
    ty += font * 0.5F;
    for (int i = 0; i < info.sub_count; ++i)
    {
        const RoomSubInfo& sub = info.subs[static_cast<std::size_t>(i)];
        c.CircleFilled({tx + font * 0.2F, ty + font * 0.42F}, font * 0.14F,
                       Color(ui_theme.accent, 0.9F));
        const std::string line = std::format("{}: {}", sub.tab_name, sub.info);
        ty = DrawWrappedText(c, line, tx + font * 0.62F, ty, max_w - font * 0.62F, font * 0.78F,
                             font * 1.1F, ui_theme.text_secondary, 1.0F, ui_theme, 2);
        ty += font * 0.18F;
    }
    DrawMapInfoFooter(c, st, info_rect, tx, ty, max_w, ui_theme, font, pad);
}

void DrawMapView(const Canvas& c, const DevRoomState& st, const Rect& body,
                 const ui::UITheme& ui_theme, float font)
{
    const float pad = font * 0.8F;
    const float gap = font * 1.0F;
    const Rect map_rect{body.x0, body.y0, body.x0 + body.W() * 0.60F, body.y1};
    const Rect info_rect{map_rect.x1 + gap, body.y0, body.x1, body.y1};
    DrawGameSubBox(c, map_rect, ui_theme, 0.94F);
    DrawGameSubBox(c, info_rect, ui_theme, 0.94F);
    c.Note(ProbeKind::Region, "dev_room_map", map_rect);
    c.Note(ProbeKind::Region, "dev_room_map_info", info_rect);

    const float cell =
        std::min((map_rect.W() - pad * 2.0F) / 3.0F, (map_rect.H() - pad * 2.0F) / 3.0F);
    const Rect center = RoomRect(map_rect, cell, static_cast<int>(DevRoomRoom::Arena));
    const float corridor = cell * 0.18F;
    const float center_x = (center.x0 + center.x1) * 0.5F;
    const float center_y = (center.y0 + center.y1) * 0.5F;
    const Rect vertical{center_x - corridor * 0.5F, center.y0 - cell, center_x + corridor * 0.5F,
                        center.y1 + cell};
    const Rect horizontal{center.x0 - cell, center_y - corridor * 0.5F, center.x1 + cell,
                          center_y + corridor * 0.5F};
    c.Fill(vertical, Color(ui_theme.accent_tint, 0.42F), corridor * 0.25F);
    c.Fill(horizontal, Color(ui_theme.accent_tint, 0.42F), corridor * 0.25F);
    c.Border(vertical, Color(ui_theme.border, 0.35F), c.Px(1.0F), corridor * 0.25F);
    c.Border(horizontal, Color(ui_theme.border, 0.35F), c.Px(1.0F), corridor * 0.25F);
    DrawCozyCornerArt(c, map_rect, cell, cell * 0.08F, ui_theme, font);

    for (int room = 0; room < static_cast<int>(DevRoomRoom::Count); ++room)
    {
        DrawMapRoomCard(c, st, RoomRect(map_rect, cell, room), room, ui_theme, font);
    }
    DrawMapInfoPanel(c, st, info_rect, ui_theme, font, pad);
}

Rect DrawHallSearchBox(const Canvas& c, const DevRoomState& st, const Rect& left,
                       const ui::UITheme& ui_theme, float font, float pad)
{
    const float search_h = font * 1.9F;
    const Rect search_rect{left.x0 + pad * 0.6F, left.y0 + pad * 0.6F, left.x1 - pad * 0.6F,
                           left.y0 + pad * 0.6F + search_h};
    c.Fill(search_rect, Color(ui_theme.card, 0.96F), font * 0.3F);
    c.Border(search_rect, Color(st.InActionPane() ? ui_theme.border : ui_theme.accent, 0.9F),
             c.Px(1.2F), font * 0.3F);
    const std::string search_text =
        st.search.empty() ? "Filter this hall..." : "Filter: " + st.search + "_";
    c.CircleFilled({search_rect.x0 + font * 0.85F, (search_rect.y0 + search_rect.y1) * 0.5F},
                   font * 0.32F, Color(ui_theme.accent, 0.75F));
    c.CircleFilled({search_rect.x0 + font * 0.85F, (search_rect.y0 + search_rect.y1) * 0.5F},
                   font * 0.21F,
                   Color(st.search.empty() ? ui_theme.card : ui_theme.card_active, 1.0F));
    c.Line({search_rect.x0 + font * 1.08F, search_rect.y0 + search_rect.H() * 0.62F},
           {search_rect.x0 + font * 1.32F, search_rect.y0 + search_rect.H() * 0.82F},
           Color(ui_theme.accent, 0.75F), std::max(c.Px(1.2F), font * 0.1F));
    const std::string count_pill = std::format("{} / {}", st.visible.size(), st.rows.size());
    const float pill_font = font * 0.76F;
    const float pill_pad_x = font * 0.45F;
    const float pill_w = MeasureUIText(c, count_pill, pill_font, ui_theme).x + (pill_pad_x * 2.0F);
    const Rect pill_rect{search_rect.x1 - pill_w - font * 0.25F, search_rect.y0 + font * 0.24F,
                         search_rect.x1 - font * 0.25F, search_rect.y1 - font * 0.24F};
    c.Fill(pill_rect, Color(ui_theme.accent_tint, st.search.empty() ? 0.48F : 0.90F), font * 0.28F);
    c.Border(pill_rect, Color(st.search.empty() ? ui_theme.border : ui_theme.accent, 0.65F),
             c.Px(1.0F), font * 0.28F);
    c.Note(ProbeKind::Region, "dev_room_match_count", pill_rect);
    const Vec2 pill_measured = MeasureUIText(c, count_pill, pill_font, ui_theme);
    DrawUIText(c,
               {pill_rect.x0 + pill_pad_x, pill_rect.y0 + (pill_rect.H() - pill_measured.y) * 0.5F},
               pill_font, st.visible.empty() ? ui_theme.danger : ui_theme.text_secondary, 1.0F,
               count_pill, ui_theme, true);
    const float text_max_w = std::max(font * 2.0F, pill_rect.x0 - (search_rect.x0 + font * 1.9F));
    DrawUIText(c,
               {search_rect.x0 + font * 1.6F,
                search_rect.y0 +
                    (search_rect.H() - MeasureUIText(c, search_text, font, ui_theme).y) * 0.5F},
               font * 0.92F, st.search.empty() ? ui_theme.text_muted : ui_theme.text_primary, 1.0F,
               FitUIText(c, search_text, font * 0.92F, text_max_w, ui_theme), ui_theme);
    return search_rect;
}

void DrawHallListRow(const Canvas& c, const DevRoomRow& row, const Rect& row_rect,
                     const ui::UITheme& ui_theme, float font, bool odd, bool selected,
                     bool action_focus)
{
    const float row_h = row_rect.H();
    if (odd)
    {
        c.Fill(row_rect, Color(ui_theme.card_active, 0.22F), font * 0.25F);
    }
    if (selected)
    {
        c.Fill(row_rect, Color(ui_theme.accent_tint, action_focus ? 0.45F : 0.95F), font * 0.25F);
        if (!action_focus)
        {
            const float bar_w = std::max(c.Px(2.0F), font * 0.14F);
            c.Fill({row_rect.x0, row_rect.y0 + font * 0.2F, row_rect.x0 + bar_w,
                    row_rect.y1 - font * 0.2F},
                   Color(ui_theme.accent, 0.95F), bar_w * 0.5F);
            c.Border(row_rect, Color(ui_theme.accent, 0.75F), c.Px(1.2F), font * 0.25F);
            DrawUIText(c, {row_rect.x0 + font * 0.3F, row_rect.y0 + (row_h - font) * 0.5F}, font,
                       ui_theme.accent, 1.0F, ">", ui_theme);
        }
    }
    Color4 text_color = ui_theme.text_secondary;
    if (row.disabled)
    {
        text_color = ui_theme.text_muted;
    }
    else if (selected)
    {
        text_color = ui_theme.text_primary;
    }
    const float list_font = font * 0.85F;
    const std::string label =
        FitUIText(c, row.label, list_font, row_rect.W() - font * 1.6F, ui_theme);
    DrawUIText(c,
               {row_rect.x0 + font * 1.1F,
                row_rect.y0 + (row_h - MeasureUIText(c, label, list_font, ui_theme).y) * 0.5F},
               list_font, text_color, 1.0F, label, ui_theme, selected && !action_focus);
}

void DrawHallList(const Canvas& c, const DevRoomState& st, const Rect& left,
                  const Rect& search_rect, const ui::UITheme& ui_theme, float font, float pad)
{
    const float list_top = search_rect.y1 + pad * 0.6F;
    const float list_bottom = left.y1 - pad * 0.6F;
    const float row_h = std::max(font * 1.42F, (list_bottom - list_top) / kDevRoomVisibleRows);
    const int start = std::clamp(
        st.list_scroll, 0, std::max(0, static_cast<int>(st.visible.size()) - kDevRoomVisibleRows));
    for (int i = 0; i < kDevRoomVisibleRows; ++i)
    {
        const int index = start + i;
        if (std::cmp_greater_equal(index, st.visible.size()))
        {
            break;
        }
        const DevRoomRow& row =
            st.rows[static_cast<std::size_t>(st.visible[static_cast<std::size_t>(index)])];
        const float y0 = list_top + row_h * static_cast<float>(i);
        const Rect row_rect{left.x0 + pad * 0.4F, y0, left.x1 - pad * 0.4F, y0 + row_h};
        DrawHallListRow(c, row, row_rect, ui_theme, font, (i % 2) != 0, index == st.list_cursor,
                        st.InActionPane());
    }
    const Rect track{left.x1 - pad * 0.7F, list_top, left.x1 - pad * 0.45F, list_bottom};
    DrawGameScrollbar(c, track, static_cast<float>(start), static_cast<float>(kDevRoomVisibleRows),
                      static_cast<float>(std::max<int>(1, static_cast<int>(st.visible.size()))),
                      ui_theme, 1.0F);
}

void DrawHallActions(const Canvas& c, const DevRoomState& st, const Rect& right, float actions_top,
                     float action_row_h, const ui::UITheme& ui_theme, float font, float pad)
{
    const float details_left = right.x0 + pad;
    c.Fill(Rect{details_left, actions_top - font * 0.35F, right.x1 - pad,
                actions_top - font * 0.35F + c.Px(1.0F)},
           Color(ui_theme.border, 0.8F));
    DrawUIText(c, {details_left, actions_top}, font * 0.82F, ui_theme.text_secondary, 1.0F,
               "Actions", ui_theme, true);
    float ay = actions_top + font * 1.5F;
    for (int i = 0; std::cmp_less(i, st.actions.size()); ++i)
    {
        const DevRoomActionView& action = st.actions[static_cast<std::size_t>(i)];
        const Rect ar{right.x0 + pad * 0.5F, ay, right.x1 - pad * 0.5F, ay + action_row_h};
        const bool selected = st.InActionPane() && i == st.action_cursor;
        if (selected)
        {
            c.Fill(ar, Color(ui_theme.accent_tint, 0.95F), font * 0.25F);
            c.Border(ar, Color(ui_theme.accent, 1.0F), c.Px(1.5F), font * 0.25F);
            DrawUIText(c, {ar.x0 + font * 0.3F, ay + (action_row_h - font) * 0.5F}, font,
                       ui_theme.accent, 1.0F, ">", ui_theme);
        }
        const float action_font = font * 0.82F;
        const std::string action_label =
            FitUIText(c, action.label, action_font, ar.W() - font * 1.5F, ui_theme);
        const Color4 tone =
            action.disabled ? ui_theme.text_muted : ClassifyActionTone(action.label, ui_theme);
        DrawUIText(
            c,
            {ar.x0 + font * 1.1F,
             ay + (action_row_h - MeasureUIText(c, action_label, action_font, ui_theme).y) * 0.5F},
            action_font, tone, 1.0F, action_label, ui_theme, selected);
        ay += action_row_h;
    }
    if (st.actions.empty())
    {
        DrawUIText(c, {details_left, actions_top + font * 1.5F}, font * 0.9F, ui_theme.text_muted,
                   1.0F, "No actions.", ui_theme);
    }
}

void DrawHallView(const Canvas& c, const DevRoomState& st, const Rect& body,
                  const ui::UITheme& ui_theme, float font)
{
    const float pad = font * 0.8F;
    const float gap = font * 0.9F;
    const Rect left{body.x0, body.y0, body.x0 + body.W() * 0.42F, body.y1};
    const Rect right{left.x1 + gap, body.y0, body.x1, body.y1};
    const bool list_active = !st.InActionPane();
    DrawGameSubBox(c, left, ui_theme, list_active ? 0.97F : 0.80F);
    DrawGameSubBox(c, right, ui_theme, list_active ? 0.82F : 0.97F);
    const Rect& active_pane = list_active ? left : right;
    const float rail_w = std::max(c.Px(2.5F), font * 0.18F);
    c.Fill({active_pane.x0, active_pane.y0 + font * 0.35F, active_pane.x0 + rail_w,
            active_pane.y1 - font * 0.35F},
           Color(ui_theme.accent, 0.95F), rail_w * 0.5F);
    c.Border(active_pane, Color(ui_theme.accent, 0.72F), c.Px(1.5F), font * 0.35F);
    c.Note(ProbeKind::Region, "dev_room_list", left);
    c.Note(ProbeKind::Region, "dev_room_detail", right);

    const Rect search_rect = DrawHallSearchBox(c, st, left, ui_theme, font, pad);
    DrawHallList(c, st, left, search_rect, ui_theme, font, pad);

    const int action_count = std::max<int>(1, static_cast<int>(st.actions.size()));
    const float max_actions_h = right.H() * 0.58F;
    float action_row_h = font * 1.5F;
    if (font * 1.7F + action_row_h * static_cast<float>(action_count) > max_actions_h)
    {
        action_row_h = std::max(font * 1.05F,
                                (max_actions_h - font * 1.7F) / static_cast<float>(action_count));
    }
    const float actions_h = font * 1.7F + action_row_h * static_cast<float>(action_count);
    const float actions_top = std::max(right.y0 + pad, right.y1 - pad - actions_h);
    const float details_bottom = actions_top - font * 0.6F;
    const float detail_font = font * 0.8F;
    const float line_h = font * 1.12F;
    float ty = right.y0 + pad;
    for (const std::string& line : st.details)
    {
        if (ty + line_h > details_bottom)
        {
            break;
        }
        ty = DrawWrappedText(c, line, right.x0 + pad, ty, right.W() - pad * 2.0F, detail_font,
                             line_h, ui_theme.text_primary, 1.0F, ui_theme, 1);
    }
    DrawHallActions(c, st, right, actions_top, action_row_h, ui_theme, font, pad);
}

} // namespace

// ---- State bootstrap and scrolling -------------------------------------------

namespace
{
template <typename T>
void LoadIndexedCatalog(int (*count_fn)(), bool (*get_fn)(int, T&), std::vector<T>& out,
                        int start_index = 0)
{
    if (count_fn == nullptr || get_fn == nullptr)
    {
        return;
    }
    const int count = count_fn();
    for (int i = start_index; i < count; ++i)
    {
        T entry{};
        if (get_fn(i, entry))
        {
            out.push_back(entry);
        }
    }
}
} // namespace

void DevRoomInitState(DevRoomState& st, const runtime::DevRoom& svc)
{
    const Localization* saved_localization = st.localization;
    st = DevRoomState{};
    st.localization = saved_localization;
    LoadIndexedCatalog(svc.area_count, svc.area, st.areas);
    LoadIndexedCatalog(svc.scripted_count, svc.scripted, st.encounters, 1);
    LoadIndexedCatalog(svc.enemy_count, svc.enemy, st.enemies);
    LoadIndexedCatalog(svc.flag_count, svc.flag, st.flags);
    LoadIndexedCatalog(svc.asset_count, svc.asset, st.assets);
    if (svc.actor_count != nullptr && svc.actor != nullptr)
    {
        const int count = svc.actor_count();
        for (int i = 0; i < count; ++i)
        {
            runtime::DevRoomActor actor{};
            if (svc.actor(i, actor) && !actor.party && actor.in_use)
            {
                st.actors.push_back(actor);
            }
        }
    }
    if (svc.item_count != nullptr && svc.item != nullptr)
    {
        for (int category = 0; category < 5; ++category)
        {
            const int count = svc.item_count(category);
            for (int id = 1; id < count; ++id)
            {
                runtime::DevRoomItem item{};
                if (svc.item(category, id, item))
                {
                    st.items.push_back(item);
                }
            }
        }
    }
    LoadIndexedCatalog(svc.ability_count, svc.ability, st.abilities, 1);
    LoadIndexedCatalog(svc.shop_count, svc.shop, st.shops);
    LoadIndexedCatalog(svc.master_count, svc.master, st.masters);
    st.initialized = true;
    st.EnterMapView();
    st.map_room = static_cast<int>(DevRoomRoom::Arena);
    st.tab = static_cast<int>(DevRoomTab::Areas);
    RefreshAll(st, svc);
}

void DevRoomOpenRoom(DevRoomState& st, int room, const runtime::DevRoom& svc)
{
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
    EnterRoom(st, room, svc);
}

void DevRoomOpenRoomAtTab(DevRoomState& st, int room, int tab, const runtime::DevRoom& svc)
{
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
    if (tab >= 0 && tab < static_cast<int>(DevRoomTab::Count))
    {
        st.tab = tab;
        const int resolved_room = RoomForTab(tab);
        EnterRoom(st, resolved_room, svc);
        return;
    }
    EnterRoom(st, room, svc);
}

void DevRoomScroll(DevRoomState& st, const runtime::DevRoom& svc, int delta)
{
    if (st.InMapView() || st.visible.empty() || delta == 0)
    {
        return;
    }
    st.list_cursor = std::clamp(st.list_cursor + delta, 0, static_cast<int>(st.visible.size()) - 1);
    KeepCursorVisible(st);
    RefreshSelection(st, svc);
}

// ---- Input handling -----------------------------------------------------------

namespace
{
NavMask NormalizeDevRoomNav(const TextInputEvent& text_ev, NavMask nav_fired)
{
    NavMask nav = nav_fired;
    if (text_ev.up)
    {
        nav |= Bit(NavKey::Up);
    }
    if (text_ev.down)
    {
        nav |= Bit(NavKey::Down);
    }
    if (text_ev.page_up)
    {
        nav |= Bit(NavKey::CoarsePrev);
    }
    if (text_ev.page_down)
    {
        nav |= Bit(NavKey::CoarseNext);
    }
    return nav;
}

int VerticalNavDelta(NavMask nav, int page_step)
{
    if ((nav & Bit(NavKey::Up)) != 0U)
    {
        return -1;
    }
    if ((nav & Bit(NavKey::Down)) != 0U)
    {
        return 1;
    }
    if ((nav & Bit(NavKey::CoarsePrev)) != 0U)
    {
        return -page_step;
    }
    if ((nav & Bit(NavKey::CoarseNext)) != 0U)
    {
        return page_step;
    }
    return 0;
}

bool MoveMapViewCursor(DevRoomState& st, NavMask nav, OverlayState& ov)
{
    int dx = 0;
    int dy = 0;
    if ((nav & Bit(NavKey::Left)) != 0U)
    {
        dx = -1;
    }
    else if ((nav & Bit(NavKey::Right)) != 0U)
    {
        dx = 1;
    }
    else if ((nav & Bit(NavKey::Up)) != 0U)
    {
        dy = -1;
    }
    else if ((nav & Bit(NavKey::Down)) != 0U)
    {
        dy = 1;
    }
    if (dx == 0 && dy == 0)
    {
        return false;
    }
    const int next = MoveMapRoom(st.map_room, dx, dy);
    if (next != st.map_room)
    {
        st.map_room = next;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
    }
    return true;
}

bool UpdateDevRoomMapView(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav, bool back,
                          bool confirm, const runtime::DevRoom& svc, OverlayState& ov)
{
    if (back)
    {
        return true;
    }
    for (const char ch : text_ev.text)
    {
        if (ch >= '1' && ch <= '5')
        {
            const int target_room = ch - '1';
            st.map_room = target_room;
            EnterRoom(st, target_room, svc);
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
            return false;
        }
    }
    if ((nav & (Bit(NavKey::TabNext) | Bit(NavKey::TabPrev))) != 0U)
    {
        const int delta = (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1;
        const int count = static_cast<int>(DevRoomRoom::Count);
        st.map_room = (st.map_room + delta + count) % count;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (MoveMapViewCursor(st, nav, ov))
    {
        return false;
    }
    if (confirm)
    {
        EnterRoom(st, st.map_room, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
    }
    return false;
}

void HandleActionCursorMove(DevRoomState& st, NavMask nav, OverlayState& ov)
{
    const int last = static_cast<int>(st.actions.size()) - 1;
    int next = 0;
    if ((nav & Bit(NavKey::First)) != 0U)
    {
        next = 0;
    }
    else if ((nav & Bit(NavKey::Last)) != 0U)
    {
        next = last;
    }
    else
    {
        next = std::clamp(st.action_cursor + VerticalNavDelta(nav, kDevRoomPageStep), 0, last);
    }
    if (next != st.action_cursor)
    {
        st.action_cursor = next;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
    }
}

bool HandleActionHorizontalOrConfirm(DevRoomState& st, NavMask nav, bool confirm,
                                     const runtime::DevRoom& svc, OverlayState& ov)
{
    const DevRoomActionView action = st.actions[static_cast<std::size_t>(st.action_cursor)];
    if ((nav & Bit(NavKey::Left)) != 0U)
    {
        if (action.choice)
        {
            CycleChoice(st, action, -1, svc);
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        }
        else
        {
            st.EnterListPane();
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Cancel);
        }
        return false;
    }
    if (action.choice && ((nav & Bit(NavKey::Right)) != 0U || confirm))
    {
        CycleChoice(st, action, 1, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (confirm)
    {
        const DevRoomRow row =
            st.rows[static_cast<std::size_t>(st.visible[static_cast<std::size_t>(st.list_cursor)])];
        return ExecuteAction(st, svc, row, action, ov) == ActionResult::Close;
    }
    return false;
}

bool UpdateDevRoomActionFocus(DevRoomState& st, NavMask nav, bool back, bool confirm,
                              const runtime::DevRoom& svc, OverlayState& ov)
{
    if (back)
    {
        st.EnterListPane();
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Cancel);
        return false;
    }
    if ((nav & (Bit(NavKey::TabNext) | Bit(NavKey::TabPrev))) != 0U)
    {
        ChangeTab(st, (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (st.actions.empty())
    {
        return false;
    }
    st.action_cursor = std::clamp(st.action_cursor, 0, static_cast<int>(st.actions.size()) - 1);
    const int prev_cursor = st.action_cursor;
    HandleActionCursorMove(st, nav, ov);
    constexpr NavMask kVerticalMask = Bit(NavKey::Up) | Bit(NavKey::Down) |
                                      Bit(NavKey::CoarsePrev) | Bit(NavKey::CoarseNext) |
                                      Bit(NavKey::First) | Bit(NavKey::Last);
    if (st.action_cursor != prev_cursor || (nav & kVerticalMask) != 0U)
    {
        return false;
    }
    return HandleActionHorizontalOrConfirm(st, nav, confirm, svc, ov);
}

bool ApplyDevRoomSearchInput(DevRoomState& st, const TextInputEvent& text_ev,
                             const runtime::DevRoom& svc)
{
    bool changed = false;
    if (text_ev.backspace && !st.search.empty())
    {
        st.search.pop_back();
        changed = true;
    }
    for (const char ch : text_ev.text)
    {
        if (ch == '\x15' && !st.search.empty())
        {
            st.search.clear();
            changed = true;
            continue;
        }
        const auto u = static_cast<unsigned char>(ch);
        if (u >= kSearchPrintableMin && u <= kSearchPrintableMax)
        {
            st.search.push_back(ch);
            changed = true;
        }
    }
    if (changed)
    {
        st.list_cursor = 0;
        st.list_scroll = 0;
        RebuildVisible(st);
        RefreshSelection(st, svc);
    }
    return changed;
}

void UpdateDevRoomListNav(DevRoomState& st, NavMask nav, bool confirm, const runtime::DevRoom& svc,
                          OverlayState& ov)
{
    if (st.visible.empty())
    {
        return;
    }
    const int last = static_cast<int>(st.visible.size()) - 1;
    int target = 0;
    if ((nav & Bit(NavKey::First)) != 0U)
    {
        target = 0;
    }
    else if ((nav & Bit(NavKey::Last)) != 0U)
    {
        target = last;
    }
    else
    {
        target = std::clamp(st.list_cursor + VerticalNavDelta(nav, kDevRoomVisibleRows), 0, last);
    }
    if (target != st.list_cursor)
    {
        st.list_cursor = target;
        KeepCursorVisible(st);
        RefreshSelection(st, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return;
    }
    if (!st.actions.empty() && ((nav & Bit(NavKey::Right)) != 0U || confirm))
    {
        st.EnterActionPane();
        st.action_cursor = 0;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
    }
}
} // namespace

bool UpdateDevRoom(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov)
{
    if (ov.cfg.host.game == nullptr || ov.cfg.host.game->dev_room.area_count == nullptr)
    {
        return true;
    }
    const runtime::DevRoom& svc = ov.cfg.host.game->dev_room;
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
    const NavMask nav = NormalizeDevRoomNav(text_ev, nav_fired);
    const bool back = text_ev.escape || (nav & Bit(NavKey::Back)) != 0U;
    const bool confirm = text_ev.enter || (nav & Bit(NavKey::Confirm)) != 0U;
    if (st.InMapView())
    {
        return UpdateDevRoomMapView(st, text_ev, nav, back, confirm, svc, ov);
    }
    if (st.InActionPane())
    {
        return UpdateDevRoomActionFocus(st, nav, back, confirm, svc, ov);
    }
    if (back)
    {
        st.EnterMapView();
        st.map_room = RoomForTab(st.tab);
        st.result.clear();
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Cancel);
        return false;
    }
    if ((nav & (Bit(NavKey::TabNext) | Bit(NavKey::TabPrev))) != 0U)
    {
        ChangeTab(st, (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
        return false;
    }
    if (!ApplyDevRoomSearchInput(st, text_ev, svc))
    {
        UpdateDevRoomListNav(st, nav, confirm, svc, ov);
    }
    return false;
}

// ---- Public overlay render ---------------------------------------------------

namespace
{
void DrawDevRoomFooter(const Canvas& c, const DevRoomState& st, const Rect& footer, Device device,
                       const Keybindings& bindings, const ui::UITheme& ui_theme, float font)
{
    static constexpr std::array<HintSpec, 3> kMapHints = {{
        {"Navigate", {NavKey::Up, NavKey::Down}},
        {"Select", {NavKey::Confirm, NavKey::Count}},
        {"Back", {NavKey::Back, NavKey::Count}},
    }};
    static constexpr std::array<HintSpec, 4> kHallHints = {{
        {"Navigate", {NavKey::Up, NavKey::Down}},
        {"Select", {NavKey::Confirm, NavKey::Count}},
        {"Back", {NavKey::Back, NavKey::Count}},
        {"Switch tab", {NavKey::TabPrev, NavKey::TabNext}},
    }};
    const FooterHintBarSpec spec{
        .area = footer,
        .font = font,
        .hint_font = font * 0.88F,
        .status_font = font * 0.88F,
        .alpha = 1.0F,
        .pad = 0.0F,
        .hints = st.InMapView() ? std::span<const HintSpec>(kMapHints)
                                : std::span<const HintSpec>(kHallHints),
        .status = {},
        .probe_name = {},
        .draw_box = false,
    };
    DrawFooterHintBar(c, spec, device, bindings, ui_theme);
    DrawFooterStatusPill(c, footer, st.result, ui_theme, font);
}
} // namespace

void DrawDevRoom(const Canvas& c, const DevRoomState& st, Device device,
                 const Keybindings& bindings, const ui::UITheme& ui_theme)
{
    const UIFrame& fr = c.Frame();
    const bool gs = ui_theme.HasGameStyle();
    const float font =
        gs ? (12.0F * static_cast<float>(std::min(GamePixelScale(c), 2))) : c.Px(14.0F);
    const float pad = std::max(c.Px(10.0F), font * 0.6F);
    const float margin = c.Px(14.0F);
    const Rect safe = fr.Safe();
    const Rect panel{safe.x0 + margin, safe.y0 + margin, safe.x1 - margin, safe.y1 - margin};
    c.Fill(
        fr.Window(),
        Color(Color4{ui_theme.backdrop.r, ui_theme.backdrop.g, ui_theme.backdrop.b, 1.0F}, 1.0F));
    DrawThemedPanel(c, panel, ui_theme, 0.98F, font * 0.45F);
    c.Note(ProbeKind::Region, "dev_room", panel);

    const float header_bottom = DrawDevRoomHeader(c, panel, st, ui_theme, font, pad);
    const Rect footer{panel.x0 + pad, panel.y1 - pad - font * 1.6F, panel.x1 - pad, panel.y1 - pad};
    const Rect inner{panel.x0 + pad, header_bottom, panel.x1 - pad, footer.y0 - font * 0.5F};
    if (st.InMapView())
    {
        DrawMapView(c, st, inner, ui_theme, font);
    }
    else
    {
        const Rect tabs{inner.x0, inner.y0, inner.x1, inner.y0 + font * 1.8F};
        DrawTabStrip(c, st, tabs, ui_theme, font);
        const Rect body{inner.x0, tabs.y1 + font * 0.6F, inner.x1, inner.y1};
        DrawHallView(c, st, body, ui_theme, font);
    }
    DrawDevRoomFooter(c, st, footer, device, bindings, ui_theme, font);
}

// NOLINTEND(readability-magic-numbers, readability-math-missing-parentheses)

} // namespace ui

// ---- Overlay entry and mode integration ---------------------------------------

namespace ui::detail
{

void OpenDevRoom(OverlayState& ov, int room, int tab)
{
    const Settings* settings = ov.cfg.host.settings;
    const runtime::DevRoom* svc =
        ov.cfg.host.game != nullptr ? &ov.cfg.host.game->dev_room : nullptr;
    if (AssistsLocked(ov))
    {
        PushToast(ov,
                  ov.cfg.host.vanilla ? "Dev Room is unavailable in vanilla mode"
                                      : "Dev Room is disabled in Hardcore mode",
                  ActiveTheme(ov).danger);
        return;
    }
    if (settings == nullptr || !settings->developer_mode || svc == nullptr ||
        svc->area_count == nullptr)
    {
        PushToast(ov, "Dev Room unavailable (developer mode required)", ActiveTheme(ov).danger);
        return;
    }
    if (svc->load_catalog != nullptr && ov.cfg.host.disc != nullptr)
    {
        svc->load_catalog(ov.cfg.host.disc);
    }
    ov.dev_room.localization = &ov.localization;
    ui::DevRoomInitState(ov.dev_room, *svc);
    if (tab >= 0)
    {
        ui::DevRoomOpenRoomAtTab(ov.dev_room, room, tab, *svc);
    }
    else if (room >= 0)
    {
        ui::DevRoomOpenRoom(ov.dev_room, room, *svc);
    }
    EnsureSkinAtlasLoaded(ov);
    SetMode(ov, OverlayMode::DevRoom);
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(true);
    }
}

void DrawDevRoomMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::DevRoom || ov.active_backend == nullptr)
    {
        return;
    }
    ov.dev_room.localization = &ov.localization;
    EnsureSkinAtlasLoaded(ov);
    const float wheel = ov.active_backend->Input().mouse_wheel;
    if (wheel != 0.0F && ov.cfg.host.game != nullptr)
    {
        constexpr int kWheelStep = 3;
        ui::DevRoomScroll(ov.dev_room, ov.cfg.host.game->dev_room,
                          wheel > 0.0F ? -kWheelStep : kWheelStep);
    }
    if (ui::UpdateDevRoom(ov.dev_room, ov.active_backend->ConsumeTextInput(), ov.nav_fired, ov))
    {
        if (ov.mode != OverlayMode::Hidden)
        {
            CloseAllMenus(ov);
        }
        return;
    }
    ui::DrawDevRoom(ui::Canvas(ov.active_backend, CurrentFrame(ov)), ov.dev_room, ActiveDevice(ov),
                    ov.bindings, ActiveTheme(ov));
}

namespace
{
constexpr float kNpcBoxMaxWidthPx = 680.0F;
constexpr float kNpcBoxMinWidthPx = 300.0F;
constexpr float kNpcBoxMarginPx = 22.0F;
constexpr float kNpcBoxPadPx = 14.0F;
constexpr float kNpcNameplateHeightPx = 24.0F;
constexpr float kNpcNameplatePadPx = 12.0F;
constexpr float kNpcNameplateOffsetYPx = 12.0F;
constexpr float kNpcGreetingFontPx = 14.0F;
constexpr float kNpcNameFontPx = 13.0F;
constexpr float kNpcChoiceFontPx = 13.0F;
constexpr float kNpcRowHeightPx = 22.0F;
constexpr float kNpcSectionGapPx = 10.0F;
constexpr float kNpcGreetingHeightPx = 26.0F;
constexpr float kNpcGreetingTopOffsetPx = 4.0F;
constexpr float kNpcBorderOuterPx = 2.0F;
constexpr float kNpcBorderInnerPx = 1.5F;
constexpr float kNpcCornerRadiusPx = 6.0F;
constexpr float kNpcChoiceHighlightInsetPx = 4.0F;
constexpr float kNpcDouble = 2.0F;
constexpr std::size_t kNpcResultBufCap = 128U;

constexpr Color4 kNpcGradTop{0.08F, 0.19F, 0.46F, 0.94F};
constexpr Color4 kNpcGradBottom{0.03F, 0.08F, 0.24F, 0.96F};
constexpr Color4 kNpcBorderDark{0.08F, 0.12F, 0.22F, 0.98F};
constexpr Color4 kNpcBorderSilver{0.84F, 0.89F, 0.97F, 1.0F};
constexpr Color4 kNpcBorderBevel{0.46F, 0.60F, 0.84F, 0.95F};
constexpr Color4 kNpcNameplateBg{0.10F, 0.23F, 0.54F, 0.98F};
constexpr Color4 kNpcNameGold{0.98F, 0.86F, 0.46F, 1.0F};
constexpr Color4 kNpcChoiceActiveBg{0.28F, 0.48F, 0.86F, 0.42F};

[[nodiscard]] bool IsNpcConfirmEvent(const platform::HostEvent& event) noexcept
{
    if (event.type == platform::HostEventType::KeyDown && !event.key.repeat)
    {
        return event.key.key == platform::KeyCode::Return ||
               event.key.key == platform::KeyCode::Space || event.key.key == platform::KeyCode::Z;
    }
    return event.type == platform::HostEventType::GamepadButtonDown &&
           event.gamepad.button == platform::GamepadButton::South;
}

[[nodiscard]] bool IsNpcCancelEvent(const platform::HostEvent& event) noexcept
{
    if (event.type == platform::HostEventType::KeyDown && !event.key.repeat)
    {
        return event.key.key == platform::KeyCode::Escape ||
               event.key.key == platform::KeyCode::X ||
               event.key.key == platform::KeyCode::Backspace;
    }
    return event.type == platform::HostEventType::GamepadButtonDown &&
           event.gamepad.button == platform::GamepadButton::East;
}

[[nodiscard]] int KeyVerticalStep(platform::KeyCode key) noexcept
{
    if (key == platform::KeyCode::Up || key == platform::KeyCode::W)
    {
        return -1;
    }
    if (key == platform::KeyCode::Down || key == platform::KeyCode::S)
    {
        return 1;
    }
    return 0;
}

[[nodiscard]] int GamepadVerticalStep(platform::GamepadButton button) noexcept
{
    if (button == platform::GamepadButton::DpadUp)
    {
        return -1;
    }
    if (button == platform::GamepadButton::DpadDown)
    {
        return 1;
    }
    return 0;
}

[[nodiscard]] int NpcVerticalStep(const platform::HostEvent& event) noexcept
{
    if (event.type == platform::HostEventType::KeyDown && !event.key.repeat)
    {
        return KeyVerticalStep(event.key.key);
    }
    if (event.type == platform::HostEventType::GamepadButtonDown)
    {
        return GamepadVerticalStep(event.gamepad.button);
    }
    return 0;
}

void InvokeActiveNpcChoice(OverlayState& ov, const runtime::DevRoom& svc)
{
    ui::DevRoomNpcDialogState& st = ov.dev_room.npc_dialog;
    if (svc.invoke_npc_choice == nullptr || st.dialog.choice_count <= 0)
    {
        st.open = false;
        return;
    }
    char result_buf[kNpcResultBufCap] = {};
    const bool ok =
        svc.invoke_npc_choice(st.dialog.npc_index, st.cursor, result_buf, sizeof(result_buf));
    st.open = false;
    if (result_buf[0] != '\0')
    {
        PushToast(ov, result_buf, ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
    }
}

void DrawJrpgDialogFrame(const ui::Canvas& c, const core::Rect& box, const ui::UITheme& ui_theme)
{
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameWindow(c, box, ui_theme, 1.0F);
        return;
    }
    if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, box, ui_theme, 1.0F, 0.0F);
        return;
    }
    const Color32 top = ui::Color(kNpcGradTop, 1.0F);
    const Color32 bot = ui::Color(kNpcGradBottom, 1.0F);
    c.FillMultiColor(box, top, top, bot, bot);
    c.Border(box, ui::Color(kNpcBorderDark, 1.0F), c.Px(kNpcBorderOuterPx), 0.0F);
    c.Border(box.Inset(c.Px(kNpcBorderOuterPx)), ui::Color(kNpcBorderSilver, 1.0F),
             c.Px(kNpcBorderInnerPx), 0.0F);
    c.Border(box.Inset(c.Px(kNpcBorderOuterPx + kNpcBorderInnerPx)),
             ui::Color(kNpcBorderBevel, 1.0F), c.Px(1.0F), 0.0F);
}

void DrawNpcNameplate(const ui::Canvas& c, const core::Rect& box,
                      const runtime::DevRoomNpcDialog& dlg, const ui::UITheme& ui_theme)
{
    const std::string plate_text =
        dlg.role[0] != '\0' ? std::format("{}  ·  {}", dlg.name, dlg.role) : std::string(dlg.name);
    const float font = c.Px(kNpcNameFontPx);
    const float pad_x = c.Px(kNpcNameplatePadPx);
    const float plate_h = c.Px(kNpcNameplateHeightPx);
    const float plate_w =
        ui::MeasureUIText(c, plate_text, font, ui_theme, true).x + (pad_x * kNpcDouble);
    const float x0 = box.x0 + c.Px(kNpcBoxPadPx);
    const float y0 = box.y0 - c.Px(kNpcNameplateOffsetYPx);
    const core::Rect plate{x0, y0, std::min(x0 + plate_w, box.x1 - c.Px(kNpcBoxPadPx)),
                           y0 + plate_h};
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, plate, ui_theme, 1.0F, false, true);
    }
    else if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, plate, ui_theme, 1.0F, c.Px(kNpcCornerRadiusPx));
    }
    else
    {
        c.Fill(plate, ui::Color(kNpcNameplateBg, 1.0F), c.Px(kNpcCornerRadiusPx));
        c.Border(plate, ui::Color(kNpcBorderSilver, 1.0F), c.Px(kNpcBorderInnerPx),
                 c.Px(kNpcCornerRadiusPx));
    }
    const std::string fitted =
        ui::FitUIText(c, plate_text, font, plate.W() - (pad_x * kNpcDouble), ui_theme, true);
    const ui::Color4 name_col = ui_theme.HasGameStyle() ? ui_theme.accent : kNpcNameGold;
    ui::DrawUIText(c, {plate.x0 + pad_x, plate.y0 + ((plate.H() - font) * kHalf)}, font, name_col,
                   1.0F, fitted, ui_theme, true, true);
}
} // namespace

[[nodiscard]] bool TryOpenNearbyNpcDialog(OverlayState& ov, const runtime::DevRoom& svc,
                                          const platform::HostEvent& event)
{
    if (!IsNpcConfirmEvent(event) || svc.nearby_npc_dialog == nullptr)
    {
        return false;
    }
    runtime::DevRoomNpcDialog dlg{};
    if (!svc.nearby_npc_dialog(dlg) || !dlg.active)
    {
        return false;
    }
    ui::DevRoomNpcDialogState& st = ov.dev_room.npc_dialog;
    st.open = true;
    st.cursor = 0;
    st.feedback.clear();
    st.dialog = dlg;
    return true;
}

bool HandleDevRoomNpcDialogEvent(OverlayState& ov, const platform::HostEvent& event)
{
    if (ov.mode != OverlayMode::Hidden || ov.cfg.host.game == nullptr ||
        ov.cfg.host.settings == nullptr || !ov.cfg.host.settings->developer_mode)
    {
        ov.dev_room.npc_dialog.open = false;
        return false;
    }
    const runtime::DevRoom& svc = ov.cfg.host.game->dev_room;
    ui::DevRoomNpcDialogState& st = ov.dev_room.npc_dialog;
    if (!st.open)
    {
        return TryOpenNearbyNpcDialog(ov, svc, event);
    }
    if (IsNpcCancelEvent(event))
    {
        st.open = false;
        return true;
    }
    if (const int step = NpcVerticalStep(event); step != 0 && st.dialog.choice_count > 0)
    {
        st.cursor = (st.cursor + step + st.dialog.choice_count) % st.dialog.choice_count;
        return true;
    }
    if (IsNpcConfirmEvent(event))
    {
        InvokeActiveNpcChoice(ov, svc);
        return true;
    }
    return false;
}

namespace
{
void DrawDevRoomNpcChoiceHighlight(const ui::Canvas& c, const core::Rect& hl, float inner_x,
                                   float cy, float row_h, float choice_font,
                                   const ui::UITheme& ui_theme)
{
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, hl, ui_theme, 1.0F, true, false);
        ui::DrawCursorSprite(c, {inner_x + choice_font, cy + (row_h * kHalf)}, choice_font,
                             ui_theme, 1.0F);
        return;
    }
    if (ui_theme.HasSkin())
    {
        ui::DrawFocusFrame(c, hl, ui_theme, 1.0F, c.Px(kNpcChoiceHighlightInsetPx), true);
        return;
    }
    c.Fill(hl, ui::Color(kNpcChoiceActiveBg, 1.0F), c.Px(kNpcChoiceHighlightInsetPx));
}

void DrawDevRoomNpcChoices(const ui::Canvas& c, const ui::DevRoomNpcDialogState& st,
                           const core::Rect& box, float pad, float inner_x, float row_h, int rows,
                           const ui::UITheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float choice_font = c.Px(kNpcChoiceFontPx);
    const ui::Color4 active_col = gs ? ui_theme.accent : kNpcNameGold;
    const float inset = c.Px(kNpcChoiceHighlightInsetPx);
    const float text_x = gs ? (inner_x + choice_font + inset) : inner_x;
    float cy = box.y0 + pad + c.Px(kNpcGreetingHeightPx) + c.Px(kNpcSectionGapPx);
    for (int i = 0; i < rows; ++i)
    {
        const bool active = i == st.cursor;
        if (active)
        {
            const core::Rect hl{inner_x - inset, cy, box.x1 - pad + inset, cy + row_h};
            DrawDevRoomNpcChoiceHighlight(c, hl, inner_x, cy, row_h, choice_font, ui_theme);
        }
        const std::string_view prefix = active ? "> " : "  ";
        const std::string label = gs ? std::string(st.dialog.choice_labels[i])
                                     : std::format("{}{}", prefix, st.dialog.choice_labels[i]);
        const ui::Color4 label_col = active ? active_col : ui_theme.text_primary;
        ui::DrawUIText(c, {text_x, cy + ((row_h - choice_font) * kHalf)}, choice_font, label_col,
                       1.0F, label, ui_theme, active, active);
        cy += row_h;
    }
}
} // namespace

void DrawDevRoomNpcDialog(OverlayState& ov, const ui::UIFrame& frame, const ui::UITheme& ui_theme)
{
    const ui::DevRoomNpcDialogState& st = ov.dev_room.npc_dialog;
    if (!st.open || ov.mode != OverlayMode::Hidden || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::Canvas c(ov.active_backend, frame);
    const core::Rect safe = frame.Safe();
    const float pad = c.Px(kNpcBoxPadPx);
    const float margin = c.Px(kNpcBoxMarginPx);
    const float row_h = c.Px(kNpcRowHeightPx);
    const float width =
        std::min(c.Px(kNpcBoxMaxWidthPx),
                 std::max(c.Px(kNpcBoxMinWidthPx), safe.W() - (margin * kNpcDouble)));
    const int rows = std::max(0, std::min(st.dialog.choice_count, runtime::kDevRoomMaxNpcChoices));
    const float height = (pad * kNpcDouble) + c.Px(kNpcGreetingHeightPx) + c.Px(kNpcSectionGapPx) +
                         (static_cast<float>(rows) * row_h);
    const float x0 = safe.x0 + ((safe.W() - width) * kHalf);
    const float y1 = safe.y1 - margin;
    const core::Rect box{x0, y1 - height, x0 + width, y1};

    DrawJrpgDialogFrame(c, box, ui_theme);
    DrawNpcNameplate(c, box, st.dialog, ui_theme);
    const float inner_x = box.x0 + pad;
    const float inner_w = box.W() - (pad * kNpcDouble);
    const float greet_font = c.Px(kNpcGreetingFontPx);
    const std::string greeting =
        ui::FitUIText(c, st.dialog.greeting, greet_font, inner_w, ui_theme);
    ui::DrawUIText(c, {inner_x, box.y0 + pad + c.Px(kNpcGreetingTopOffsetPx)}, greet_font,
                   ui_theme.text_primary, 1.0F, greeting, ui_theme);
    DrawDevRoomNpcChoices(c, st, box, pad, inner_x, row_h, rows, ui_theme);
    c.Note(ui::ProbeKind::Region, "dev-room-npc-dialog", box);
}

} // namespace ui::detail
