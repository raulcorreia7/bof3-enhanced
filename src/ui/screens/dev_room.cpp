#include "ui/screens/dev_room.h"

#include "base/strings.h"
#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "runtime/dev_room.h"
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

namespace engine::ui
{
namespace
{

enum ActionId : std::uint8_t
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

constexpr std::size_t kRoomSubCapacity = 3U;
constexpr int kFormationSlotCount = machine::kDevRoomFormationCount;
constexpr int kBattleSlotCapacity = 11;
constexpr int kShopStockLimit = 11;
constexpr int kDefaultCharacterSlots = 8;
constexpr int kDevRoomPageStep = 5;
constexpr std::size_t kDevRoomResultCap = 192U;
constexpr int kDevRoomGiveTen = 10;
constexpr int kDevRoomGiveMax = 99;
constexpr int kDevRoomLevelFifty = 50;
constexpr int kDevRoomLevelNinetyNine = 99;
constexpr unsigned char kSearchPrintableMin = 0x20U;
constexpr unsigned char kSearchPrintableMax = 0x7EU;
constexpr int kDrawAllLines = 999;
constexpr int kMapInfoLines = 4;
constexpr int kSubInfoLines = 3;
constexpr int kItemCategoryAccessory = 3;
constexpr int kItemCategoryVital = 4;
constexpr int kAbilityTypeMask = 3;

struct RoomInfo
{
    const char* title;
    const char* short_label;
    const char* description;
    std::array<RoomSubInfo, kRoomSubCapacity> subs{};
    int sub_count = 0;
};

constexpr std::array<const char*, static_cast<std::size_t>(DevRoomTab::Count)> kTabNames = {
    "Areas", "Battles",   "Bosses",  "Enemies", "Items",
    "Shops", "Abilities", "Masters", "Party",   "Battle",
};

constexpr std::array<RoomInfo, static_cast<std::size_t>(DevRoomRoom::Count)> kRoomInfo = {{
    {"Arena",
     "Live battle",
     "Live battle controls: party and enemy slots, enemy HP and party HP/AP.",
     {{{"Battle", "Inspect live slots; set enemy HP; restore party HP/AP."}}},
     1},
    {"World Hall",
     "Areas · Battles",
     "Visit every area and launch its local encounter formations.",
     {{{"Areas", "Warp to any area and launch its local formations."},
       {"Battles", "Current area's formations with weights and enemy names."}}},
     2},
    {"Bestiary Hall",
     "Enemies · Bosses",
     "Every area enemy template and every scripted/boss battle.",
     {{{"Bosses", "Scripted battles, mapped area and boss slot; launch or warp."},
       {"Enemies", "Enemy stats, drops and a direct formation fight link."}}},
     2},
    {"Inventory Hall",
     "Items · Shops",
     "Every item, weapon, armor, accessory and vital record, plus every shop.",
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

std::string Lower(std::string_view text)
{
    return core::LowerAscii(text);
}

int RoomForTab(int tab)
{
    switch (static_cast<DevRoomTab>(tab))
    {
    case DevRoomTab::Battle:
        return static_cast<int>(DevRoomRoom::Arena);
    case DevRoomTab::Areas:
    case DevRoomTab::Battles:
        return static_cast<int>(DevRoomRoom::World);
    case DevRoomTab::Bosses:
    case DevRoomTab::Enemies:
        return static_cast<int>(DevRoomRoom::Bestiary);
    case DevRoomTab::Items:
    case DevRoomTab::Shops:
        return static_cast<int>(DevRoomRoom::Inventory);
    case DevRoomTab::Abilities:
    case DevRoomTab::Masters:
    case DevRoomTab::Party:
        return static_cast<int>(DevRoomRoom::Training);
    default:
        return static_cast<int>(DevRoomRoom::Arena);
    }
}

int FirstTabForRoom(int room)
{
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::World:
        return static_cast<int>(DevRoomTab::Areas);
    case DevRoomRoom::Bestiary:
        return static_cast<int>(DevRoomTab::Bosses);
    case DevRoomRoom::Inventory:
        return static_cast<int>(DevRoomTab::Items);
    case DevRoomRoom::Training:
        return static_cast<int>(DevRoomTab::Abilities);
    case DevRoomRoom::Arena:
    default:
        return static_cast<int>(DevRoomTab::Battle);
    }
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

std::string CharacterNameFor(const machine::DevRoom& svc, int index)
{
    if (svc.character != nullptr)
    {
        machine::DevRoomCharacter chr{};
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

bool ResolveExtension(const machine::DevRoom& svc, int provider_index, int record_index,
                      machine::DevRoomExtension& extension, machine::DevRoomExtensionRecord& record)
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

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void AppendExtensionRows(DevRoomState& st, const machine::DevRoom& svc)
{
    if (svc.extension_count == nullptr || svc.extension == nullptr)
    {
        return;
    }
    const int providers = std::clamp(svc.extension_count(), 0, 64);
    for (int provider = 0; provider < providers; ++provider)
    {
        machine::DevRoomExtension extension{};
        if (!svc.extension(provider, extension) || extension.count == nullptr ||
            extension.record == nullptr)
        {
            continue;
        }
        const int records = std::clamp(extension.count(extension.context), 0, 512);
        for (int index = 0; index < records; ++index)
        {
            machine::DevRoomExtensionRecord record{};
            if (!extension.record(extension.context, index, record) || record.label == nullptr ||
                record.label[0] == '\0' || record.tab != st.tab)
            {
                continue;
            }
            DevRoomRow row{};
            row.id = index;
            row.extension = provider;
            row.extension_record = index;
            row.label = record.label;
            row.search = Lower(std::format("{} {} {} {}", row.label,
                                           record.summary != nullptr ? record.summary : "",
                                           record.detail != nullptr ? record.detail : "",
                                           extension.name != nullptr ? extension.name : ""));
            st.rows.push_back(std::move(row));
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void RefreshRows(DevRoomState& st, const machine::DevRoom& svc)
{
    st.rows.clear();
    switch (static_cast<DevRoomTab>(st.tab))
    {
    case DevRoomTab::Areas:
        for (const machine::DevRoomArea& area : st.areas)
        {
            DevRoomRow row{};
            row.id = area.id;
            row.label = std::format("{:03d}  {}", area.id, area.name);
            AppendRow(st, std::move(row));
        }
        break;
    case DevRoomTab::Battles:
    {
        const int count = svc.formation_count != nullptr ? svc.formation_count() : 0;
        if (count <= 0)
        {
            DevRoomRow row{};
            row.disabled = true;
            row.label = "Enter a field area first";
            AppendRow(st, std::move(row));
            break;
        }
        for (int i = 0; i < count; ++i)
        {
            machine::DevRoomFormation formation{};
            if (svc.formation == nullptr || !svc.formation(i, formation))
            {
                continue;
            }
            DevRoomRow row{};
            row.id = i;
            row.label = std::format("Formation {}  weight {}", i, formation.weight);
            AppendRow(st, std::move(row));
        }
        break;
    }
    case DevRoomTab::Bosses:
        for (const machine::DevRoomEncounter& enc : st.encounters)
        {
            DevRoomRow row{};
            row.id = enc.id;
            row.area = enc.area;
            row.label = std::format("{:03d}  {}", enc.id, enc.name);
            AppendRow(st, std::move(row));
        }
        break;
    case DevRoomTab::Enemies:
    {
        st.enemies.clear();
        const int count = svc.enemy_count != nullptr ? svc.enemy_count() : 0;
        for (int i = 0; i < count; ++i)
        {
            machine::DevRoomEnemy enemy{};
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
            row.label = std::format("{:03d}  {}  Lv.{}  HP {}", enemy.area, enemy.name, enemy.level,
                                    enemy.hp);
            row.search = Lower(row.label) + " " + Lower(AreaNameFor(st, enemy.area));
            st.rows.push_back(std::move(row));
        }
        break;
    }
    case DevRoomTab::Items:
    {
        DevRoomRow all{};
        all.synthetic = true;
        all.label = "Give all items & equipment";
        AppendRow(st, std::move(all));
        for (machine::DevRoomItem& item : st.items)
        {
            machine::DevRoomItem fresh{};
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
        break;
    }
    case DevRoomTab::Shops:
        for (const machine::DevRoomShop& shop : st.shops)
        {
            DevRoomRow row{};
            row.id = shop.id;
            row.label = std::format("{:03d}  {}", shop.id, shop.name);
            AppendRow(st, std::move(row));
        }
        break;
    case DevRoomTab::Abilities:
        for (const machine::DevRoomAbility& ability : st.abilities)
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
        break;
    case DevRoomTab::Masters:
        for (const machine::DevRoomMaster& master : st.masters)
        {
            DevRoomRow row{};
            row.id = master.id;
            row.label = std::format("{:03d}  {}", master.id, master.name);
            AppendRow(st, std::move(row));
        }
        break;
    case DevRoomTab::Party:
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
            machine::DevRoomCharacter chr{};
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
        break;
    }
    case DevRoomTab::Battle:
    {
        DevRoomRow synthetic{};
        synthetic.synthetic = true;
        synthetic.label = "Battle controls";
        AppendRow(st, std::move(synthetic));
        machine::DevRoomBattleState state{};
        if (svc.battle_state != nullptr && svc.battle_state(state) && state.active &&
            svc.battle_slots != nullptr)
        {
            std::array<machine::DevRoomBattleSlot, kBattleSlotCapacity> slots{};
            const int count = svc.battle_slots(slots.data(), static_cast<int>(slots.size()));
            for (int pass = 0; pass < 2; ++pass)
            {
                for (int i = 0; i < count; ++i)
                {
                    const machine::DevRoomBattleSlot& slot = slots[static_cast<std::size_t>(i)];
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
                    const char* prefix = slot.party ? "Party" : "Enemy";
                    row.label = std::format("{} {}  {}  HP {}/{}", prefix, slot.slot, slot.name,
                                            slot.hp, slot.max_hp);
                    AppendRow(st, std::move(row));
                }
            }
        }
        break;
    }
    default:
        break;
    }
    AppendExtensionRows(st, svc);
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

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void RefreshSelection(DevRoomState& st, const machine::DevRoom& svc)
{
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
        machine::DevRoomExtension extension{};
        machine::DevRoomExtensionRecord record{};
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
            std::string_view text(record.detail);
            while (!text.empty())
            {
                const std::size_t split = text.find('\n');
                const std::string_view line =
                    split == std::string_view::npos ? text : text.substr(0, split);
                if (!line.empty())
                {
                    st.details.emplace_back(line);
                }
                if (split == std::string_view::npos)
                {
                    break;
                }
                text.remove_prefix(split + 1);
            }
        }
        if (record.action_label != nullptr && record.action_label[0] != '\0' &&
            record.invoke != nullptr)
        {
            AddAction(st, kActExtension, record.action_label);
        }
        return;
    }

    switch (static_cast<DevRoomTab>(st.tab))
    {
    case DevRoomTab::Areas:
        st.details.push_back(std::format("Area {:03d}", row.id));
        st.details.push_back(AreaNameFor(st, row.id));
        st.details.emplace_back("Warp places the party on a safe walkable cell.");
        AddAction(st, kActWarpArea, "Warp here");
        AddAction(st, kActChoiceFormation, std::format("Formation: {}", st.formation_choice), true);
        AddAction(st, kActFightAreaFormation, "Load area & fight formation");
        break;
    case DevRoomTab::Battles:
        if (row.disabled)
        {
            st.details.emplace_back("Enter a field area first.");
            break;
        }
        {
            machine::DevRoomFormation formation{};
            if (svc.formation != nullptr && svc.formation(row.id, formation))
            {
                st.details.push_back(std::format("Formation {}", formation.index));
                st.details.push_back(std::format("Weight {}", formation.weight));
                for (int i = 0; i < kFormationSlotCount; ++i)
                {
                    st.details.push_back(std::format("Slot {}: {}", i + 1, formation.enemies[i]));
                }
            }
        }
        AddAction(st, kActFightBattleFormation, "Fight formation");
        break;
    case DevRoomTab::Bosses:
    {
        machine::DevRoomEncounter enc{};
        if (svc.scripted != nullptr && svc.scripted(row.id, enc))
        {
            st.details.push_back(std::format("Scripted battle {:03d}", enc.id));
            st.details.emplace_back(enc.name);
            st.details.push_back(
                std::format("Area: {:03d} {}", enc.area, AreaNameFor(st, enc.area)));
            st.details.push_back(std::format("Boss slot: {}", enc.boss_slot));
        }
        AddAction(st, kActFightEncounter, "Load area & fight");
        AddAction(st, kActWarpEncounterArea, "Warp to area");
        break;
    }
    case DevRoomTab::Enemies:
    {
        machine::DevRoomEnemy enemy{};
        if (svc.enemy != nullptr && svc.enemy(row.id, enemy))
        {
            st.details.emplace_back(enemy.name);
            st.details.push_back(
                std::format("Area: {:03d} {}", enemy.area, AreaNameFor(st, enemy.area)));
            st.details.push_back(std::format("Enemy id {}  Record slot {}", enemy.id, enemy.slot));
            st.details.push_back(
                std::format("Lv.{}  HP {}  AP {}", enemy.level, enemy.hp, enemy.ap));
            st.details.push_back(std::format("PWR {}  DEF {}  AGI {}  INT {}", enemy.power,
                                             enemy.defense, enemy.agility, enemy.intelligence));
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
        break;
    }
    case DevRoomTab::Items:
        if (row.synthetic)
        {
            st.details.emplace_back("Give all items & equipment");
            st.details.emplace_back(
                "Fills every valid item, weapon, armor, accessory and vital record.");
            st.details.emplace_back("Standard stacks are set to 99; vital items are set to 1.");
            AddAction(st, kActGiveAll, "Fill inventory");
            break;
        }
        {
            machine::DevRoomItem item{};
            if (svc.item != nullptr && svc.item(row.category, row.id, item))
            {
                st.details.emplace_back(item.name);
                st.details.push_back(std::format("[{}] category {}  id {}",
                                                 CategoryLabel(item.category), item.category,
                                                 item.id));
                st.details.push_back(std::format("Current count: {}", item.count));
            }
        }
        AddAction(st, kActGive1, "Give 1");
        if (row.category != kItemCategoryVital)
        {
            AddAction(st, kActGive10, "Give 10");
            AddAction(st, kActGive99, "Give 99");
        }
        AddAction(st, kActClearItem, "Clear");
        break;
    case DevRoomTab::Shops:
    {
        machine::DevRoomShop shop{};
        if (svc.shop != nullptr && svc.shop(row.id, shop))
        {
            st.details.emplace_back(shop.name);
            st.details.push_back(
                std::format("Shop id {}  Stock items {}", shop.id, shop.item_count));
            if (svc.shop_stock != nullptr)
            {
                std::array<machine::DevRoomShopItem, kShopStockLimit> stock{};
                const int count =
                    svc.shop_stock(row.id, stock.data(), static_cast<int>(stock.size()));
                for (int i = 0; i < count; ++i)
                {
                    const machine::DevRoomShopItem& item = stock[static_cast<std::size_t>(i)];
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
        break;
    }
    case DevRoomTab::Masters:
    {
        machine::DevRoomMaster master{};
        if (svc.master != nullptr && svc.master(row.id, master))
        {
            st.details.emplace_back(master.name);
            st.details.push_back(
                std::format("HP {:+d}  AP {:+d}  PWR {:+d}  DEF {:+d}  AGI {:+d}  INT {:+d}",
                            master.hp_bonus, master.ap_bonus, master.power_bonus,
                            master.defense_bonus, master.agility_bonus, master.intelligence_bonus));
            if (master.skill_count == 0)
            {
                st.details.emplace_back("No lessons.");
            }
            for (int i = 0; i < machine::kDevRoomMasterSkillCount; ++i)
            {
                const int ability_id = master.skill_ability[i];
                if (ability_id <= 0)
                {
                    continue;
                }
                std::string name = std::format("Ability {}", ability_id);
                machine::DevRoomAbility ability{};
                if (svc.ability != nullptr && svc.ability(ability_id, ability) &&
                    ability.name[0] != '\0')
                {
                    name = ability.name;
                }
                st.details.push_back(std::format("Lv.{:>2}  {}", master.skill_level[i], name));
            }
        }
        AddAction(st, kActChoiceTarget,
                  std::format("Target: {}", CharacterNameFor(svc, st.target_character)), true);
        AddAction(st, kActSetMaster, "Set as target's master");
        AddAction(st, kActLearnMasterSkills, "Learn master skills");
        break;
    }
    case DevRoomTab::Abilities:
    {
        machine::DevRoomAbility ability{};
        if (svc.ability != nullptr && svc.ability(row.id, ability))
        {
            st.details.emplace_back(ability.name);
            st.details.push_back(
                std::format("ID {}  Type: {}", ability.id, TypeLabel(ability.type)));
            st.details.push_back(std::format("Element {}  Cost {} AP  Power {}", ability.element,
                                             ability.cost, ability.power));
        }
        AddAction(st, kActChoiceTarget,
                  std::format("Target: {}", CharacterNameFor(svc, st.target_character)), true);
        AddAction(st, kActLearnAbility, "Learn");
        AddAction(st, kActEquipAbility, "Replace first slot");
        AddAction(st, kActClearAbilities, "Clear target's abilities");
        AddAction(st, kActClearSkillNote, "Clear Skill Note");
        break;
    }
    case DevRoomTab::Party:
        if (row.synthetic)
        {
            st.details.emplace_back("Party & wallet");
            if (svc.zenny != nullptr)
            {
                st.details.push_back(std::format("Current zenny: {}", svc.zenny()));
            }
            st.details.emplace_back("Heal restores every saved and active member's HP/AP.");
            AddAction(st, kActHealParty, "Heal party");
            AddAction(st, kActMaxZenny, "Max zenny");
            AddAction(st, kActUnlockGenes, "Unlock all genes");
            break;
        }
        {
            machine::DevRoomCharacter chr{};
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
        }
        AddAction(st, kActSetLevel50, "Set Lv 50");
        AddAction(st, kActSetLevel99, "Set Lv 99");
        AddAction(st, kActSetLevel1, "Set Lv 1");
        AddAction(st, kActJoinCharacter, "Join active party");
        AddAction(st, kActRemoveCharacter, "Remove from party");
        break;
    case DevRoomTab::Battle:
        if (row.synthetic)
        {
            st.details.emplace_back("Battle controls");
            machine::DevRoomBattleState state{};
            if (svc.battle_state != nullptr && svc.battle_state(state))
            {
                if (state.active)
                {
                    st.details.push_back(
                        std::format("Live battle: area {:03d}, encounter {}, round {}", state.area,
                                    state.encounter, state.round));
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
            break;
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
        break;
    default:
        break;
    }
    if (st.actions.empty())
    {
        st.action_focus = false;
    }
}

void RefreshAll(DevRoomState& st, const machine::DevRoom& svc)
{
    RefreshRows(st, svc);
    RefreshSelection(st, svc);
}

void ChangeTab(DevRoomState& st, int delta, const machine::DevRoom& svc)
{
    const int count = static_cast<int>(DevRoomTab::Count);
    st.tab = (st.tab + delta % count + count) % count;
    st.map_room = RoomForTab(st.tab);
    st.search.clear();
    st.list_cursor = 0;
    st.list_scroll = 0;
    st.action_focus = false;
    st.action_cursor = 0;
    st.result.clear();
    RefreshAll(st, svc);
}

void EnterRoom(DevRoomState& st, int room, const machine::DevRoom& svc)
{
    if (room < 0 || room >= static_cast<int>(DevRoomRoom::Count))
    {
        return;
    }
    st.map_view = false;
    st.map_room = room;
    if (RoomForTab(st.tab) != room)
    {
        st.tab = FirstTabForRoom(room);
    }
    st.search.clear();
    st.list_cursor = 0;
    st.list_scroll = 0;
    st.action_focus = false;
    st.action_cursor = 0;
    st.result.clear();
    RefreshAll(st, svc);
}

void CycleChoice(DevRoomState& st, const DevRoomActionView& action, int delta,
                 const machine::DevRoom& svc)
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

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
std::string ActionSuccessMessage(int action_id, const DevRoomRow& row, const machine::DevRoom& svc)
{
    switch (action_id)
    {
    case kActGiveAll:
        return "Filled all item/equipment records.";
    case kActGive1:
    case kActGive10:
    case kActGive99:
    case kActClearItem:
    {
        machine::DevRoomItem item{};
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
        if (count == 0)
        {
            return std::format("Cleared {}.", name);
        }
        return std::format("Set {} to {}.", name, count);
    }
    case kActGiveShopStock:
        return "Added shop stock to the bag.";
    case kActSetMaster:
        return "Assigned master to target.";
    case kActLearnMasterSkills:
        return "Taught master skills to target.";
    case kActLearnAbility:
        return "Learned ability on target.";
    case kActEquipAbility:
        return "Replaced the first ability slot.";
    case kActClearAbilities:
        return "Cleared target's abilities.";
    case kActClearSkillNote:
        return "Cleared the Skill Note.";
    case kActHealParty:
    case kActRestorePartyHpAp:
        return "Restored party HP/AP.";
    case kActMaxZenny:
        return "Set zenny to 9999999.";
    case kActUnlockGenes:
        return "Unlocked all 18 dragon genes.";
    case kActSetLevel50:
        return std::format("Set target level to {}.", kDevRoomLevelFifty);
    case kActSetLevel99:
        return std::format("Set target level to {}.", kDevRoomLevelNinetyNine);
    case kActSetLevel1:
        return "Set target level to 1.";
    case kActRefillPartyAp:
        return "Refilled party AP.";
    case kActAllEnemies1Hp:
        return "Set all live enemies to 1 HP.";
    case kActRestoreAllEnemies:
        return "Restored all live enemies to full HP.";
    case kActEnemyHp1:
        return "Set enemy HP to 1.";
    case kActEnemyHpMax:
        return "Restored enemy HP.";
    default:
        return "Done.";
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
ActionResult ExecuteAction(DevRoomState& st, const machine::DevRoom& svc, const DevRoomRow& row,
                           const DevRoomActionView& action, OverlayState& ov)
{
    const int id = action.id;
    bool ok = false;
    bool queued = false;
    const int row_id = row.id;
    const int row_category = row.category;
    const int row_area = row.area;
    const int row_formation = row.formation;
    const int row_max_hp = row.max_hp;
    const int row_extension = row.extension;
    const int row_extension_record = row.extension_record;

    if (id == kActExtension)
    {
        machine::DevRoomExtension extension{};
        machine::DevRoomExtensionRecord record{};
        if (!ResolveExtension(svc, row_extension, row_extension_record, extension, record) ||
            record.invoke == nullptr)
        {
            st.result = "Extension entry unavailable.";
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Error);
            return ActionResult::Failed;
        }
        std::array<char, kDevRoomResultCap> message{};
        const bool ran =
            record.invoke(record.context, row_extension_record, message.data(), message.size());
        if (message[0] != '\0')
        {
            st.result = message.data();
        }
        else
        {
            st.result = ran ? "Extension action complete." : "Extension action failed.";
        }
        RefreshAll(st, svc);
        overlay_detail::PlayUISfx(ov,
                                  ran ? machine::SkinSfxId::Confirm : machine::SkinSfxId::Error);
        return ran ? ActionResult::Done : ActionResult::Failed;
    }

    switch (id)
    {
    case kActWarpArea:
        queued = true;
        ok = svc.warp_area != nullptr && svc.warp_area(row_id);
        break;
    case kActFightAreaFormation:
        queued = true;
        ok = svc.fight_formation != nullptr && svc.fight_formation(row_id, st.formation_choice);
        break;
    case kActFightBattleFormation:
    {
        queued = true;
        machine::DevRoomBattleState state{};
        const int area = svc.battle_state != nullptr && svc.battle_state(state) ? state.area : -1;
        ok = area >= 0 && svc.fight_formation != nullptr && svc.fight_formation(area, row_id);
        break;
    }
    case kActFightEncounter:
        queued = true;
        ok = svc.fight_encounter != nullptr && svc.fight_encounter(row_id);
        break;
    case kActWarpEncounterArea:
    {
        queued = true;
        machine::DevRoomEncounter enc{};
        ok = svc.scripted != nullptr && svc.scripted(row_id, enc) && svc.warp_area != nullptr &&
             svc.warp_area(enc.area);
        break;
    }
    case kActFightEnemyFormation:
        queued = true;
        ok = row_formation >= 0 && svc.fight_formation != nullptr &&
             svc.fight_formation(row_area, row_formation);
        break;
    case kActWarpEnemyArea:
        queued = true;
        ok = svc.warp_area != nullptr && svc.warp_area(row_area);
        break;
    case kActJoinCharacter:
        queued = true;
        ok = svc.join_character != nullptr && svc.join_character(row_id);
        break;
    case kActRemoveCharacter:
        queued = true;
        ok = svc.remove_character != nullptr && svc.remove_character(row_id);
        break;
    case kActGiveAll:
        ok = svc.give_all_items != nullptr && svc.give_all_items();
        break;
    case kActGive1:
        ok = svc.give_item != nullptr && svc.give_item(row_category, row_id, 1);
        break;
    case kActGive10:
        ok = svc.give_item != nullptr && svc.give_item(row_category, row_id, kDevRoomGiveTen);
        break;
    case kActGive99:
        ok = svc.give_item != nullptr && svc.give_item(row_category, row_id, kDevRoomGiveMax);
        break;
    case kActClearItem:
        ok = svc.give_item != nullptr && svc.give_item(row_category, row_id, 0);
        break;
    case kActGiveShopStock:
        ok = svc.give_shop_stock != nullptr && svc.give_shop_stock(row_id);
        break;
    case kActSetMaster:
        ok = svc.set_master != nullptr && svc.set_master(st.target_character, row_id);
        break;
    case kActLearnMasterSkills:
        ok = svc.learn_master_skills != nullptr &&
             svc.learn_master_skills(st.target_character, row_id);
        break;
    case kActLearnAbility:
        ok = svc.learn_ability != nullptr && svc.learn_ability(st.target_character, row_id);
        break;
    case kActEquipAbility:
        ok = svc.equip_ability != nullptr && svc.equip_ability(st.target_character, row_id);
        break;
    case kActClearAbilities:
        ok = svc.clear_abilities != nullptr && svc.clear_abilities(st.target_character);
        break;
    case kActClearSkillNote:
        ok = svc.clear_skill_note != nullptr && svc.clear_skill_note();
        break;
    case kActHealParty:
    case kActRestorePartyHpAp:
        ok = svc.heal_party != nullptr && svc.heal_party();
        break;
    case kActMaxZenny:
        ok = svc.max_zenny != nullptr && svc.max_zenny();
        break;
    case kActUnlockGenes:
        ok = svc.unlock_genes != nullptr && svc.unlock_genes();
        break;
    case kActSetLevel50:
        ok = svc.set_level != nullptr && svc.set_level(row_id, kDevRoomLevelFifty);
        break;
    case kActSetLevel99:
        ok = svc.set_level != nullptr && svc.set_level(row_id, kDevRoomLevelNinetyNine);
        break;
    case kActSetLevel1:
        ok = svc.set_level != nullptr && svc.set_level(row_id, 1);
        break;
    case kActRefillPartyAp:
        ok = svc.refill_party_ap != nullptr && svc.refill_party_ap();
        break;
    case kActAllEnemies1Hp:
    case kActRestoreAllEnemies:
    {
        machine::DevRoomBattleState state{};
        if (svc.battle_state == nullptr || !svc.battle_state(state) || !state.active ||
            svc.battle_slots == nullptr || svc.set_enemy_hp == nullptr)
        {
            ok = false;
            break;
        }
        std::array<machine::DevRoomBattleSlot, kBattleSlotCapacity> slots{};
        const int count = svc.battle_slots(slots.data(), static_cast<int>(slots.size()));
        bool found = false;
        ok = true;
        for (int i = 0; i < count; ++i)
        {
            const machine::DevRoomBattleSlot& slot = slots[static_cast<std::size_t>(i)];
            if (slot.party)
            {
                continue;
            }
            found = true;
            const int hp = id == kActAllEnemies1Hp ? 1 : slot.max_hp;
            if (!svc.set_enemy_hp(slot.slot, hp))
            {
                ok = false;
            }
        }
        ok = ok && found;
        break;
    }
    case kActEnemyHp1:
        ok = svc.set_enemy_hp != nullptr && svc.set_enemy_hp(row_id, 1);
        break;
    case kActEnemyHpMax:
        ok = svc.set_enemy_hp != nullptr && svc.set_enemy_hp(row_id, row_max_hp);
        break;
    default:
        break;
    }

    if (queued)
    {
        if (ok)
        {
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Confirm);
            overlay_detail::CloseAllMenus(ov);
            return ActionResult::Close;
        }
        st.result = "Action rejected. Enter the field first.";
        overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Error);
        return ActionResult::Failed;
    }
    if (ok)
    {
        st.result = ActionSuccessMessage(id, row, svc);
        overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Confirm);
        RefreshAll(st, svc);
        return ActionResult::Done;
    }
    st.result = "Action failed.";
    overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Error);
    return ActionResult::Failed;
}

// NOLINTBEGIN(readability-magic-numbers, readability-math-missing-parentheses)
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
float DrawWrappedText(const Canvas& c, std::string_view text, float x, float y, float max_w,
                      float font, float line_h, Color4 col, float alpha,
                      const theme::UITheme& ui_theme, int max_lines = kDrawAllLines)
{
    if (text.empty() || max_lines <= 0)
    {
        return y;
    }
    std::string line;
    int lines = 0;
    std::size_t pos = 0;
    while (pos < text.size() && lines < max_lines)
    {
        while (pos < text.size() && text[pos] == ' ')
        {
            ++pos;
        }
        if (pos >= text.size())
        {
            break;
        }
        std::size_t end = text.find(' ', pos);
        if (end == std::string_view::npos)
        {
            end = text.size();
        }
        const std::string_view word = text.substr(pos, end - pos);
        std::string candidate = line.empty() ? std::string(word) : line + " " + std::string(word);
        if (!line.empty() && MeasureUIText(c, candidate, font, ui_theme).x > max_w)
        {
            DrawUIText(c, {x, y}, font, col, alpha, FitUIText(c, line, font, max_w, ui_theme),
                       ui_theme);
            y += line_h;
            ++lines;
            if (lines >= max_lines)
            {
                return y;
            }
            line.clear();
            candidate = std::string(word);
        }
        if (line.empty() && MeasureUIText(c, candidate, font, ui_theme).x > max_w)
        {
            DrawUIText(c, {x, y}, font, col, alpha, FitUIText(c, candidate, font, max_w, ui_theme),
                       ui_theme);
            y += line_h;
            ++lines;
        }
        else
        {
            line = std::move(candidate);
        }
        pos = end;
    }
    if (!line.empty() && lines < max_lines)
    {
        DrawUIText(c, {x, y}, font, col, alpha, FitUIText(c, line, font, max_w, ui_theme),
                   ui_theme);
        y += line_h;
    }
    return y;
}

float DrawDevRoomHeader(const Canvas& c, const Rect& panel, const DevRoomState& st,
                        const theme::UITheme& ui_theme, float font, float pad)
{
    const float title_size = font * 1.15F;
    const float x = panel.x0 + pad;
    float y = panel.y0 + pad;
    DrawUIText(c, {x, y}, title_size, ui_theme.accent, 1.0F, "DEV ROOM", ui_theme, true);
    const char* warning = "DEV ROOM — live save edits. Use a disposable save.";
    const float warn_w = MeasureUIText(c, warning, font, ui_theme).x;
    const float warn_x = std::max(x + MeasureUIText(c, "DEV ROOM", title_size, ui_theme).x + pad,
                                  panel.x1 - pad - warn_w);
    DrawUIText(c, {warn_x, y + (title_size - font) * 0.4F}, font, ui_theme.danger, 1.0F, warning,
               ui_theme);
    y += font * 1.7F;
    if (!st.map_view)
    {
        const std::string crumb =
            std::format("{}  /  {}",
                        kRoomInfo[static_cast<std::size_t>(std::clamp(
                                      st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1))]
                            .title,
                        kTabNames[static_cast<std::size_t>(
                            std::clamp(st.tab, 0, static_cast<int>(DevRoomTab::Count) - 1))]);
        DrawUIText(c, {x, y}, font * 0.95F, ui_theme.text_secondary, 1.0F, crumb, ui_theme);
    }
    else
    {
        DrawUIText(c, {x, y}, font * 0.95F, ui_theme.text_secondary, 1.0F,
                   "Map — choose a hall to test every area, battle, entity and state.", ui_theme);
    }
    return panel.y0 + pad + font * 2.8F;
}

void DrawTabStrip(const Canvas& c, const DevRoomState& st, const Rect& area,
                  const theme::UITheme& ui_theme, float font)
{
    const float tab_font = font * 0.9F;
    const float radius = font * 0.3F;
    const int count = static_cast<int>(DevRoomTab::Count);
    const float tab_w = area.W() / static_cast<float>(count);
    for (int i = 0; i < count; ++i)
    {
        const Rect tab{area.x0 + tab_w * static_cast<float>(i), area.y0,
                       area.x0 + tab_w * static_cast<float>(i + 1), area.y1};
        const bool selected = i == st.tab;
        const Color4 fill = selected ? ui_theme.accent_tint : ui_theme.card;
        c.Fill(tab, Color(fill, selected ? 0.95F : 0.75F), radius);
        if (selected)
        {
            c.Border(tab, Color(ui_theme.accent, 1.0F), c.Px(1.8F), radius);
        }
        const std::string label = FitUIText(c, kTabNames[static_cast<std::size_t>(i)], tab_font,
                                            tab.W() - font * 0.6F, ui_theme);
        const Vec2 measured = MeasureUIText(c, label, tab_font, ui_theme);
        DrawUIText(c,
                   {tab.x0 + (tab.W() - measured.x) * 0.5F, tab.y0 + (tab.H() - measured.y) * 0.5F},
                   tab_font, selected ? ui_theme.text_primary : ui_theme.text_secondary, 1.0F,
                   label, ui_theme, selected);
    }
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

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void DrawMapView(const Canvas& c, const DevRoomState& st, const Rect& body,
                 const theme::UITheme& ui_theme, float font)
{
    const float pad = font * 0.8F;
    const float gap = font * 1.0F;
    const Rect map_rect{body.x0, body.y0, body.x0 + body.W() * 0.60F, body.y1};
    const Rect info_rect{map_rect.x1 + gap, body.y0, body.x1, body.y1};
    DrawGameSubBox(c, map_rect, ui_theme, 0.94F);
    DrawGameSubBox(c, info_rect, ui_theme, 0.94F);
    c.Note(ProbeKind::Region, "dev_room_map", map_rect);

    const float cell =
        std::min((map_rect.W() - pad * 2.0F) / 3.0F, (map_rect.H() - pad * 2.0F) / 3.0F);
    const Rect center = RoomRect(map_rect, cell, static_cast<int>(DevRoomRoom::Arena));
    const float corridor = cell * 0.16F;
    const float center_x = (center.x0 + center.x1) * 0.5F;
    const float center_y = (center.y0 + center.y1) * 0.5F;
    const Rect vertical{center_x - corridor * 0.5F, center.y0 - cell, center_x + corridor * 0.5F,
                        center.y1 + cell};
    const Rect horizontal{center.x0 - cell, center_y - corridor * 0.5F, center.x1 + cell,
                          center_y + corridor * 0.5F};
    c.Fill(vertical, Color(ui_theme.card_active, 0.7F), corridor * 0.2F);
    c.Fill(horizontal, Color(ui_theme.card_active, 0.7F), corridor * 0.2F);

    for (int room = 0; room < static_cast<int>(DevRoomRoom::Count); ++room)
    {
        const RoomInfo& info = kRoomInfo[static_cast<std::size_t>(room)];
        const Rect rect = RoomRect(map_rect, cell, room);
        const bool selected = st.map_room == room;
        const float radius = font * 0.4F;
        c.Fill(rect, Color(selected ? ui_theme.accent_tint : ui_theme.card, 0.98F), radius);
        c.Border(rect, Color(selected ? ui_theme.accent : ui_theme.border, 1.0F),
                 c.Px(selected ? 2.6F : 1.2F), radius);
        const float tx = rect.x0 + font * 0.6F;
        float ty = rect.y0 + font * 0.5F;
        if (selected)
        {
            DrawUIText(c, {rect.x0 - font * 0.8F, ty}, font, ui_theme.accent, 1.0F, ">", ui_theme);
        }
        DrawUIText(c, {tx, ty}, font * 1.05F, ui_theme.text_primary, 1.0F,
                   FitUIText(c, info.title, font * 1.05F, rect.W() - font * 1.2F, ui_theme),
                   ui_theme, true);
        ty += font * 1.35F;
        DrawWrappedText(c, info.description, tx, ty, rect.W() - font * 1.2F, font * 0.85F,
                        font * 1.15F, ui_theme.text_secondary, 1.0F, ui_theme, 4);
    }

    float ty = info_rect.y0 + pad;
    const float tx = info_rect.x0 + pad;
    const float max_w = info_rect.W() - pad * 2.0F;
    const int room = std::clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const RoomInfo& info = kRoomInfo[static_cast<std::size_t>(room)];
    DrawUIText(c, {tx, ty}, font * 1.15F, ui_theme.accent, 1.0F, info.title, ui_theme, true);
    ty += font * 1.55F;
    DrawUIText(c, {tx, ty}, font * 0.9F, ui_theme.text_secondary, 1.0F, info.short_label, ui_theme);
    ty += font * 1.4F;
    ty = DrawWrappedText(c, info.description, tx, ty, max_w, font, font * 1.35F,
                         ui_theme.text_primary, 1.0F, ui_theme, 4);
    ty += font * 0.5F;
    for (int i = 0; i < info.sub_count; ++i)
    {
        const RoomSubInfo& sub = info.subs[static_cast<std::size_t>(i)];
        DrawUIText(c, {tx, ty}, font, ui_theme.accent, 1.0F, sub.tab_name, ui_theme, true);
        ty += font * 1.25F;
        ty = DrawWrappedText(c, sub.info, tx + font, ty, max_w - font, font * 0.88F, font * 1.2F,
                             ui_theme.text_secondary, 1.0F, ui_theme, 3);
        ty += font * 0.35F;
    }
    ty += font * 0.5F;
    DrawUIText(
        c, {tx, ty}, font * 0.85F, ui_theme.text_muted, 1.0F,
        FitUIText(
            c,
            std::format("{} areas · {} scripted · {} items · {} abilities · {} shops · {} masters",
                        st.areas.size(), st.encounters.size(), st.items.size(), st.abilities.size(),
                        st.shops.size(), st.masters.size()),
            font * 0.85F, max_w, ui_theme),
        ui_theme);
    ty += font * 1.25F;
    DrawUIText(c, {tx, ty}, font * 0.85F, ui_theme.text_muted, 1.0F,
               "Confirm: enter hall   Back: close", ui_theme);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void DrawHallView(const Canvas& c, const DevRoomState& st, const Rect& body,
                  const theme::UITheme& ui_theme, float font)
{
    const float pad = font * 0.8F;
    const float gap = font * 0.9F;
    const Rect left{body.x0, body.y0, body.x0 + body.W() * 0.42F, body.y1};
    const Rect right{left.x1 + gap, body.y0, body.x1, body.y1};
    DrawGameSubBox(c, left, ui_theme, 0.94F);
    DrawGameSubBox(c, right, ui_theme, 0.95F);
    c.Note(ProbeKind::Region, "dev_room_list", left);
    c.Note(ProbeKind::Region, "dev_room_detail", right);

    const float search_h = font * 1.9F;
    const Rect search_rect{left.x0 + pad * 0.6F, left.y0 + pad * 0.6F, left.x1 - pad * 0.6F,
                           left.y0 + pad * 0.6F + search_h};
    c.Fill(search_rect, Color(ui_theme.card, 0.96F), font * 0.3F);
    c.Border(search_rect, Color(st.action_focus ? ui_theme.border : ui_theme.accent, 0.9F),
             c.Px(1.2F), font * 0.3F);
    const std::string search_text =
        st.search.empty() ? "Search: type to filter..." : "Search: " + st.search + "_";
    DrawUIText(c,
               {search_rect.x0 + font * 0.5F,
                search_rect.y0 +
                    (search_rect.H() - MeasureUIText(c, search_text, font, ui_theme).y) * 0.5F},
               font * 0.92F, st.search.empty() ? ui_theme.text_muted : ui_theme.text_primary, 1.0F,
               FitUIText(c, search_text, font * 0.92F, search_rect.W() - font, ui_theme), ui_theme);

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
        const int row_index = st.visible[static_cast<std::size_t>(index)];
        const DevRoomRow& row = st.rows[static_cast<std::size_t>(row_index)];
        const float y0 = list_top + row_h * static_cast<float>(i);
        const Rect row_rect{left.x0 + pad * 0.4F, y0, left.x1 - pad * 0.4F, y0 + row_h};
        const bool selected = index == st.list_cursor;
        if (selected)
        {
            c.Fill(row_rect, Color(ui_theme.accent_tint, st.action_focus ? 0.45F : 0.95F),
                   font * 0.25F);
            if (!st.action_focus)
            {
                c.Border(row_rect, Color(ui_theme.accent, 0.9F), c.Px(1.4F), font * 0.25F);
            }
        }
        if (selected && !st.action_focus)
        {
            DrawUIText(c, {row_rect.x0 + font * 0.3F, row_rect.y0 + (row_h - font) * 0.5F}, font,
                       ui_theme.accent, 1.0F, ">", ui_theme);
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
        const std::string label =
            FitUIText(c, row.label, font, row_rect.W() - font * 1.6F, ui_theme);
        DrawUIText(c, {row_rect.x0 + font * 1.1F, row_rect.y0 + (row_h - font) * 0.5F}, font,
                   text_color, 1.0F, label, ui_theme, selected && !st.action_focus);
    }
    const Rect track{left.x1 - pad * 0.7F, list_top, left.x1 - pad * 0.45F, list_bottom};
    DrawGameScrollbar(c, track, static_cast<float>(start), static_cast<float>(kDevRoomVisibleRows),
                      static_cast<float>(std::max<int>(1, static_cast<int>(st.visible.size()))),
                      ui_theme, 1.0F);

    const float action_row_h = font * 1.5F;
    const int action_count = std::max<int>(1, static_cast<int>(st.actions.size()));
    const float actions_h = font * 1.7F + action_row_h * static_cast<float>(action_count);
    const float actions_top = std::max(right.y0 + pad, right.y1 - pad - actions_h);
    const float details_left = right.x0 + pad;
    const float details_w = right.W() - pad * 2.0F;
    float ty = right.y0 + pad;
    const float details_bottom = actions_top - font * 0.6F;
    const float line_h = font * 1.32F;
    for (const std::string& line : st.details)
    {
        if (ty + line_h > details_bottom)
        {
            break;
        }
        ty = DrawWrappedText(c, line, details_left, ty, details_w, font * 0.95F, line_h,
                             ui_theme.text_primary, 1.0F, ui_theme, 1);
    }
    c.Fill(Rect{details_left, actions_top - font * 0.35F, right.x1 - pad,
                actions_top - font * 0.35F + c.Px(1.0F)},
           Color(ui_theme.border, 0.8F));
    DrawUIText(c, {details_left, actions_top}, font * 0.95F, ui_theme.text_secondary, 1.0F,
               "Actions", ui_theme, true);
    float ay = actions_top + font * 1.5F;
    for (int i = 0; std::cmp_less(i, st.actions.size()); ++i)
    {
        const DevRoomActionView& action = st.actions[static_cast<std::size_t>(i)];
        const Rect ar{right.x0 + pad * 0.5F, ay, right.x1 - pad * 0.5F, ay + action_row_h};
        const bool selected = st.action_focus && i == st.action_cursor;
        if (selected)
        {
            c.Fill(ar, Color(ui_theme.accent_tint, 0.95F), font * 0.25F);
            c.Border(ar, Color(ui_theme.accent, 1.0F), c.Px(1.5F), font * 0.25F);
            DrawUIText(c, {ar.x0 + font * 0.3F, ay + (action_row_h - font) * 0.5F}, font,
                       ui_theme.accent, 1.0F, ">", ui_theme);
        }
        DrawUIText(c, {ar.x0 + font * 1.1F, ay + (action_row_h - font) * 0.5F}, font * 0.95F,
                   action.disabled ? ui_theme.text_muted : ui_theme.text_primary, 1.0F,
                   FitUIText(c, action.label, font * 0.95F, ar.W() - font * 1.5F, ui_theme),
                   ui_theme, selected);
        ay += action_row_h;
    }
    if (st.actions.empty())
    {
        DrawUIText(c, {details_left, actions_top + font * 1.5F}, font * 0.9F, ui_theme.text_muted,
                   1.0F, "No actions.", ui_theme);
    }
}

} // namespace

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void DevRoomInitState(DevRoomState& st, const machine::DevRoom& svc)
{
    st = DevRoomState{};
    if (svc.area_count != nullptr && svc.area != nullptr)
    {
        const int count = svc.area_count();
        for (int i = 0; i < count; ++i)
        {
            machine::DevRoomArea area{};
            if (svc.area(i, area))
            {
                st.areas.push_back(area);
            }
        }
    }
    if (svc.scripted_count != nullptr && svc.scripted != nullptr)
    {
        const int count = svc.scripted_count();
        for (int i = 1; i < count; ++i)
        {
            machine::DevRoomEncounter enc{};
            if (svc.scripted(i, enc))
            {
                st.encounters.push_back(enc);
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
                machine::DevRoomItem item{};
                if (svc.item(category, id, item))
                {
                    st.items.push_back(item);
                }
            }
        }
    }
    if (svc.ability_count != nullptr && svc.ability != nullptr)
    {
        const int count = svc.ability_count();
        for (int id = 1; id < count; ++id)
        {
            machine::DevRoomAbility ability{};
            if (svc.ability(id, ability))
            {
                st.abilities.push_back(ability);
            }
        }
    }
    if (svc.shop_count != nullptr && svc.shop != nullptr)
    {
        const int count = svc.shop_count();
        for (int i = 0; i < count; ++i)
        {
            machine::DevRoomShop shop{};
            if (svc.shop(i, shop))
            {
                st.shops.push_back(shop);
            }
        }
    }
    if (svc.master_count != nullptr && svc.master != nullptr)
    {
        const int count = svc.master_count();
        for (int i = 0; i < count; ++i)
        {
            machine::DevRoomMaster master{};
            if (svc.master(i, master))
            {
                st.masters.push_back(master);
            }
        }
    }
    st.initialized = true;
    st.map_view = true;
    st.map_room = static_cast<int>(DevRoomRoom::Arena);
    st.tab = static_cast<int>(DevRoomTab::Areas);
    RefreshAll(st, svc);
}

void DevRoomScroll(DevRoomState& st, const machine::DevRoom& svc, int delta)
{
    if (st.map_view || st.visible.empty() || delta == 0)
    {
        return;
    }
    st.list_cursor = std::clamp(st.list_cursor + delta, 0, static_cast<int>(st.visible.size()) - 1);
    KeepCursorVisible(st);
    RefreshSelection(st, svc);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
bool UpdateDevRoom(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov)
{
    if (ov.cfg.game == nullptr || ov.cfg.game->dev_room.area_count == nullptr)
    {
        return true;
    }
    const machine::DevRoom& svc = ov.cfg.game->dev_room;
    if (!st.initialized)
    {
        DevRoomInitState(st, svc);
    }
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
    const bool back = text_ev.escape || (nav & Bit(NavKey::Back)) != 0U;
    const bool confirm = text_ev.enter || (nav & Bit(NavKey::Confirm)) != 0U;

    if (st.map_view)
    {
        if (back)
        {
            return true;
        }
        if ((nav & Bit(NavKey::TabNext)) != 0U || (nav & Bit(NavKey::TabPrev)) != 0U)
        {
            const int delta = (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1;
            const int count = static_cast<int>(DevRoomRoom::Count);
            st.map_room = (st.map_room + delta + count) % count;
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
            return false;
        }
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
        if (dx != 0 || dy != 0)
        {
            const int next = MoveMapRoom(st.map_room, dx, dy);
            if (next != st.map_room)
            {
                st.map_room = next;
                overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
            }
            return false;
        }
        if (confirm)
        {
            const int room = st.map_room;
            EnterRoom(st, room, svc);
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Confirm);
        }
        return false;
    }

    if (st.action_focus)
    {
        if (back)
        {
            st.action_focus = false;
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Cancel);
            return false;
        }
        if ((nav & Bit(NavKey::TabNext)) != 0U || (nav & Bit(NavKey::TabPrev)) != 0U)
        {
            ChangeTab(st, (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1, svc);
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
            return false;
        }
        if (!st.actions.empty())
        {
            st.action_cursor =
                std::clamp(st.action_cursor, 0, static_cast<int>(st.actions.size()) - 1);
            int move = 0;
            if ((nav & Bit(NavKey::Up)) != 0U)
            {
                move = -1;
            }
            else if ((nav & Bit(NavKey::Down)) != 0U)
            {
                move = 1;
            }
            else if ((nav & Bit(NavKey::CoarsePrev)) != 0U)
            {
                move = -kDevRoomPageStep;
            }
            else if ((nav & Bit(NavKey::CoarseNext)) != 0U)
            {
                move = kDevRoomPageStep;
            }
            else if ((nav & Bit(NavKey::First)) != 0U)
            {
                st.action_cursor = 0;
                overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
                return false;
            }
            else if ((nav & Bit(NavKey::Last)) != 0U)
            {
                st.action_cursor = static_cast<int>(st.actions.size()) - 1;
                overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
                return false;
            }
            if (move != 0)
            {
                const int next =
                    std::clamp(st.action_cursor + move, 0, static_cast<int>(st.actions.size()) - 1);
                if (next != st.action_cursor)
                {
                    st.action_cursor = next;
                    overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
                }
                return false;
            }
            const DevRoomActionView action = st.actions[static_cast<std::size_t>(st.action_cursor)];
            if ((nav & Bit(NavKey::Left)) != 0U)
            {
                if (action.choice)
                {
                    CycleChoice(st, action, -1, svc);
                    overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
                }
                else
                {
                    st.action_focus = false;
                    overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Cancel);
                }
                return false;
            }
            if ((nav & Bit(NavKey::Right)) != 0U)
            {
                if (action.choice)
                {
                    CycleChoice(st, action, 1, svc);
                    overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
                }
                return false;
            }
            if (confirm)
            {
                if (action.choice)
                {
                    CycleChoice(st, action, 1, svc);
                    overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
                    return false;
                }
                const DevRoomRow row = st.rows[static_cast<std::size_t>(
                    st.visible[static_cast<std::size_t>(st.list_cursor)])];
                const ActionResult result = ExecuteAction(st, svc, row, action, ov);
                return result == ActionResult::Close;
            }
        }
        return false;
    }

    if (back)
    {
        st.map_view = true;
        st.map_room = RoomForTab(st.tab);
        st.action_focus = false;
        st.result.clear();
        overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Cancel);
        return false;
    }
    if ((nav & Bit(NavKey::TabNext)) != 0U || (nav & Bit(NavKey::TabPrev)) != 0U)
    {
        ChangeTab(st, (nav & Bit(NavKey::TabNext)) != 0U ? 1 : -1, svc);
        overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
        return false;
    }

    bool search_changed = false;
    if (text_ev.backspace && !st.search.empty())
    {
        st.search.pop_back();
        search_changed = true;
    }
    for (const char ch : text_ev.text)
    {
        const auto u = static_cast<unsigned char>(ch);
        if (u >= kSearchPrintableMin && u <= kSearchPrintableMax)
        {
            st.search.push_back(ch);
            search_changed = true;
        }
    }
    if (search_changed)
    {
        st.list_cursor = 0;
        st.list_scroll = 0;
        RebuildVisible(st);
        RefreshSelection(st, svc);
        return false;
    }

    if (!st.visible.empty())
    {
        int move = 0;
        if ((nav & Bit(NavKey::Up)) != 0U)
        {
            move = -1;
        }
        else if ((nav & Bit(NavKey::Down)) != 0U)
        {
            move = 1;
        }
        else if ((nav & Bit(NavKey::CoarsePrev)) != 0U)
        {
            move = -kDevRoomVisibleRows;
        }
        else if ((nav & Bit(NavKey::CoarseNext)) != 0U)
        {
            move = kDevRoomVisibleRows;
        }
        if ((nav & Bit(NavKey::First)) != 0U)
        {
            if (st.list_cursor != 0)
            {
                st.list_cursor = 0;
                KeepCursorVisible(st);
                RefreshSelection(st, svc);
                overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
            }
            return false;
        }
        if ((nav & Bit(NavKey::Last)) != 0U)
        {
            const int last = static_cast<int>(st.visible.size()) - 1;
            if (st.list_cursor != last)
            {
                st.list_cursor = last;
                KeepCursorVisible(st);
                RefreshSelection(st, svc);
                overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
            }
            return false;
        }
        if (move != 0)
        {
            const int next =
                std::clamp(st.list_cursor + move, 0, static_cast<int>(st.visible.size()) - 1);
            if (next != st.list_cursor)
            {
                st.list_cursor = next;
                KeepCursorVisible(st);
                RefreshSelection(st, svc);
                overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Move);
            }
            return false;
        }
        if (!st.actions.empty() && ((nav & Bit(NavKey::Right)) != 0U || confirm))
        {
            st.action_focus = true;
            st.action_cursor = 0;
            overlay_detail::PlayUISfx(ov, machine::SkinSfxId::Confirm);
            return false;
        }
    }
    return false;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void DrawDevRoom(const Canvas& c, const DevRoomState& st, Device device,
                 const Keybindings& bindings, const theme::UITheme& ui_theme)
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
    const UIFrame& fr = c.Frame();
    const bool gs = ui_theme.HasGameStyle();
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float font = gs ? (12.0F * sf) : c.Px(14.0F);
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
    if (st.map_view)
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
    const FooterHintBarSpec spec{
        .area = footer,
        .font = font,
        .hint_font = font * 0.88F,
        .status_font = font * 0.88F,
        .alpha = 1.0F,
        .pad = 0.0F,
        .hints = st.map_view ? std::span<const HintSpec>(kMapHints)
                             : std::span<const HintSpec>(kHallHints),
        .status = st.result,
        .probe_name = {},
        .draw_box = false,
    };
    DrawFooterHintBar(c, spec, device, bindings, ui_theme);
}

// NOLINTEND(readability-magic-numbers, readability-math-missing-parentheses)

} // namespace engine::ui

namespace engine::overlay_detail
{

void OpenDevRoom(OverlayState& ov)
{
    const Settings* settings = ov.cfg.settings;
    const machine::DevRoom* svc = ov.cfg.game != nullptr ? &ov.cfg.game->dev_room : nullptr;
    if (settings == nullptr || !settings->developer_mode || AssistsLocked(ov) || svc == nullptr ||
        svc->area_count == nullptr)
    {
        PushToast(ov, "Dev Room unavailable (developer mode required)", ActiveTheme(ov).danger);
        return;
    }
    if (svc->load_catalog != nullptr && ov.cfg.disc != nullptr)
    {
        svc->load_catalog(ov.cfg.disc);
    }
    ui::DevRoomInitState(ov.dev_room, *svc);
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
    EnsureSkinAtlasLoaded(ov);
    const float wheel = ov.active_backend->Input().mouse_wheel;
    if (wheel != 0.0F && ov.cfg.game != nullptr)
    {
        constexpr int kWheelStep = 3;
        ui::DevRoomScroll(ov.dev_room, ov.cfg.game->dev_room,
                          wheel > 0.0F ? kWheelStep : -kWheelStep);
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

} // namespace engine::overlay_detail
