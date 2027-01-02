#include "compat/psx/pad/pad_bits.h"
#include "engine/core/math/geometry.h"
#include "engine/input/keybindings.h"
#include "engine/platform/api/events.h"
#include "engine/platform/api/host_os.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/dev_room_internal.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{
bool FightCurrentBattleFormation(const runtime::DevRoom& svc, int formation_id)
{
    return svc.fight_formation != nullptr && svc.diagnostics != nullptr && [&]()
    {
        runtime::DevRoomDiagnostics diag{};
        return svc.diagnostics(diag) && svc.fight_formation(diag.area, formation_id);
    }();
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

} // namespace

bool SetAllEnemiesHp(const runtime::DevRoom& svc, bool one_hp)
{
    if (svc.set_battle_all_enemies_hp != nullptr)
    {
        return svc.set_battle_all_enemies_hp(one_hp ? 1 : -1);
    }
    if (svc.battle_slots == nullptr || svc.set_enemy_hp == nullptr)
    {
        return false;
    }
    std::array<runtime::DevRoomBattleSlot, static_cast<std::size_t>(kBattleSlotCapacity)> slots{};
    const int count = svc.battle_slots(slots.data(), static_cast<int>(slots.size()));
    bool any = false;
    for (int i = 0; i < count; ++i)
    {
        const auto& slot = slots[static_cast<std::size_t>(i)];
        if (!slot.party)
        {
            any |= svc.set_enemy_hp(slot.slot, one_hp ? 1 : slot.max_hp);
        }
    }
    return any;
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
    AppendRow(st, {.label = "000  Physical attack"});
    for (const runtime::DevRoomAbility& ability : st.abilities)
    {
        DevRoomRow row{};
        row.id = ability.id;
        row.label = std::format("{:03d}  {}", ability.id,
                                SandboxAbility(ability.id) ? ability.name : "Reserved");
        AppendRow(st, std::move(row));
    }
    for (const int module : kSandboxEffectModules)
    {
        DevRoomRow row{};
        row.module = true;
        row.id = module;
        row.label = std::format("Module {:03d}", module);
        AppendRow(st, std::move(row));
    }
    for (std::size_t i = 0; i < kPreviewAuras.size(); ++i)
    {
        DevRoomRow row{};
        row.synthetic = true;
        row.id = static_cast<int>(i);
        row.label = std::format("Aura {:02d}  {}", i, kPreviewAuras[i].label);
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
    if (CanStageDummy(svc))
    {
        AppendRow(st, {.label = kDummy.label, .search = "revenge dummy arena"});
    }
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
    AddAction(st, kActStage, "Stage retail encounter");
    AddAction(st, kActFightEncounter, "Fight in this room");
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
        AddAction(st, kActStage, "Stage retail formation");
        AddAction(st, kActCastHere, "Use for ability tests");
        AddAction(st, kActFightEnemyFormation, "Fight in this room");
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
    if (!row.synthetic && !row.module && !SandboxAbility(row.id))
    {
        st.details.emplace_back("Reserved disc record. No retail command.");
        return;
    }
    AddAction(st, kActPreviewEffect,
              row.synthetic ? "Stage aura" : (row.module ? "Stage effect module" : "Stage action"));
    AddAction(st, kActCaster, std::format("Caster  {}", kCasters[st.preview.caster].name), true);
    if (st.preview.formation >= 0)
    {
        AddAction(st, kActArena,
                  std::format("Area {}  Formation {}", st.preview.area, st.preview.formation),
                  true);
    }
    else if (!st.encounters.empty())
    {
        const auto& arena = st.encounters[static_cast<std::size_t>(st.preview.encounter)];
        AddAction(st, kActArena, std::format("Arena  {:02d} {}", arena.id, arena.name), true);
    }
    if (!row.synthetic)
    {
        AddAction(st, kActLoop, st.preview.loop ? "Repeat full rounds" : "Cast once", true);
    }
    if (row.synthetic || row.module || row.id == 0)
    {
        st.details.push_back(row.label);
        return;
    }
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
    if (!row.synthetic && !row.enemy && !row.party)
    {
        st.details.emplace_back("Reverse Story");
        st.details.emplace_back("Your party cannot fall. AP stays full.");
        st.details.emplace_back("Both opponents refill each round.");
        st.details.emplace_back("Escape or F10 restores the sanctuary.");
        AddAction(st, kActStage, "Start dummy fight");
        return;
    }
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
        AddAction(st, kActLighting, "Toggle lighting");
        AddAction(st, kActCycleBattleReveal, "Cycle battle reveal mode");
        AddAction(st, kActLookPreset, "Cycle visual preset");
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

// ---- Diegetic Sanctuary NPC dialog -----------------------------------------

namespace
{
constexpr float kNpcBoxMaxWidthPx = 680.0F;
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

[[nodiscard]] std::uint16_t ResolveGameActionMask(const OverlayState& ov,
                                                  runtime::GameInputAction action,
                                                  std::uint16_t fallback) noexcept
{
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->gameplay.read_action_mask != nullptr)
    {
        if (const std::uint16_t mask = ov.cfg.host.game->gameplay.read_action_mask(action);
            mask != 0U)
        {
            return mask;
        }
    }
    return fallback;
}

[[nodiscard]] constexpr psx::PadToken
GamepadButtonToPadToken(platform::GamepadButton button) noexcept
{
    switch (button)
    {
    case platform::GamepadButton::South:
        return psx::PadToken::South;
    case platform::GamepadButton::East:
        return psx::PadToken::East;
    case platform::GamepadButton::West:
        return psx::PadToken::West;
    case platform::GamepadButton::North:
        return psx::PadToken::North;
    case platform::GamepadButton::Back:
        return psx::PadToken::Back;
    case platform::GamepadButton::Guide:
        return psx::PadToken::Guide;
    case platform::GamepadButton::Start:
        return psx::PadToken::Start;
    case platform::GamepadButton::LeftStick:
        return psx::PadToken::LeftStick;
    case platform::GamepadButton::RightStick:
        return psx::PadToken::RightStick;
    case platform::GamepadButton::LeftShoulder:
        return psx::PadToken::LeftShoulder;
    case platform::GamepadButton::RightShoulder:
        return psx::PadToken::RightShoulder;
    case platform::GamepadButton::DpadUp:
        return psx::PadToken::DpadUp;
    case platform::GamepadButton::DpadDown:
        return psx::PadToken::DpadDown;
    case platform::GamepadButton::DpadLeft:
        return psx::PadToken::DpadLeft;
    case platform::GamepadButton::DpadRight:
        return psx::PadToken::DpadRight;
    case platform::GamepadButton::Other:
        break;
    }
    return psx::PadToken::None;
}

[[nodiscard]] bool EventMatchesWirePadMask(const OverlayState& ov, const platform::HostEvent& event,
                                           std::uint16_t wire_mask) noexcept
{
    const std::uint16_t pad_bits = psx::detail::ToPsyqMask(wire_mask);
    if (pad_bits == 0U)
    {
        return false;
    }
    if (event.type == platform::HostEventType::KeyDown && !event.key.repeat)
    {
        if (platform::HasKeyMod(event.key.mod, platform::KeyMod::Ctrl) ||
            platform::HasKeyMod(event.key.mod, platform::KeyMod::Alt) ||
            platform::HasKeyMod(event.key.mod, platform::KeyMod::Gui) ||
            event.key.raw_scancode == 0U)
        {
            return false;
        }
        const int pressed_sc = static_cast<int>(event.key.raw_scancode);
        for (std::size_t i = 0U; i < runtime::kPadButtonCount; ++i)
        {
            if ((pad_bits & static_cast<std::uint16_t>(1U << i)) == 0U)
            {
                continue;
            }
            for (const std::string& spec : ov.bindings.keys[i])
            {
                if (spec.find('+') != std::string::npos)
                {
                    continue;
                }
                const int bound_sc = platform::HostOs().ResolveKeyScancode(spec);
                if (bound_sc > 0 && bound_sc == pressed_sc)
                {
                    return true;
                }
            }
        }
        return false;
    }
    if (event.type == platform::HostEventType::GamepadButtonDown)
    {
        const psx::PadToken token = GamepadButtonToPadToken(event.gamepad.button);
        if (token == psx::PadToken::None)
        {
            return false;
        }
        for (std::size_t i = 0U; i < runtime::kPadButtonCount; ++i)
        {
            if ((pad_bits & static_cast<std::uint16_t>(1U << i)) == 0U)
            {
                continue;
            }
            for (const std::string& spec : ov.bindings.pad[i])
            {
                runtime::PadChord chord;
                if (runtime::ParsePadChord(spec, chord) && chord.tokens.size() == 1U &&
                    chord.tokens[0] == token)
                {
                    return true;
                }
            }
        }
    }
    return false;
}

[[nodiscard]] bool IsNpcInteractEvent(const OverlayState& ov,
                                      const platform::HostEvent& event) noexcept
{
    const std::uint16_t mask =
        ResolveGameActionMask(ov, runtime::GameInputAction::Interact, psx::detail::kCross);
    return EventMatchesWirePadMask(ov, event, mask);
}

[[nodiscard]] bool IsNpcConfirmEvent(const OverlayState& ov,
                                     const platform::HostEvent& event) noexcept
{
    const std::uint16_t mask =
        ResolveGameActionMask(ov, runtime::GameInputAction::Confirm, psx::detail::kCross);
    if (EventMatchesWirePadMask(ov, event, mask))
    {
        return true;
    }
    return event.type == platform::HostEventType::KeyDown && !event.key.repeat &&
           (event.key.key == platform::KeyCode::Return ||
            event.key.key == platform::KeyCode::KpEnter ||
            event.key.key == platform::KeyCode::Space);
}

[[nodiscard]] bool IsNpcCancelEvent(const OverlayState& ov,
                                    const platform::HostEvent& event) noexcept
{
    const std::uint16_t mask =
        ResolveGameActionMask(ov, runtime::GameInputAction::Cancel, psx::detail::kTriangle);
    if (EventMatchesWirePadMask(ov, event, mask))
    {
        return true;
    }
    return event.type == platform::HostEventType::KeyDown && !event.key.repeat &&
           (event.key.key == platform::KeyCode::Escape ||
            event.key.key == platform::KeyCode::Backspace);
}

[[nodiscard]] int NpcVerticalStep(const OverlayState& ov, const platform::HostEvent& event) noexcept
{
    if (EventMatchesWirePadMask(ov, event, psx::detail::kUp))
    {
        return -1;
    }
    if (EventMatchesWirePadMask(ov, event, psx::detail::kDown))
    {
        return 1;
    }
    if (event.type == platform::HostEventType::KeyDown && !event.key.repeat)
    {
        if (event.key.key == platform::KeyCode::Up)
        {
            return -1;
        }
        if (event.key.key == platform::KeyCode::Down)
        {
            return 1;
        }
    }
    if (event.type == platform::HostEventType::GamepadButtonDown)
    {
        if (event.gamepad.button == platform::GamepadButton::DpadUp)
        {
            return -1;
        }
        if (event.gamepad.button == platform::GamepadButton::DpadDown)
        {
            return 1;
        }
    }
    return 0;
}

[[nodiscard]] std::size_t PrimaryPadButtonIndex(std::uint16_t pad_bits) noexcept
{
    constexpr std::uint16_t kTriggerMask =
        static_cast<std::uint16_t>((1U << static_cast<unsigned>(runtime::PadButton::L2)) |
                                   (1U << static_cast<unsigned>(runtime::PadButton::R2)));
    const std::uint16_t preferred =
        static_cast<std::uint16_t>(pad_bits & static_cast<std::uint16_t>(~kTriggerMask));
    const std::uint16_t search = preferred != 0U ? preferred : pad_bits;
    for (std::size_t i = 0U; i < runtime::kPadButtonCount; ++i)
    {
        if ((search & static_cast<std::uint16_t>(1U << i)) != 0U)
        {
            return i;
        }
    }
    return runtime::kPadButtonCount;
}

[[nodiscard]] std::string_view PadTokenLabelForDevice(ui::Device device,
                                                      psx::PadToken token) noexcept
{
    switch (token)
    {
    case psx::PadToken::South:
        return device == ui::Device::PlayStation ? "Cross"
                                                 : (device == ui::Device::Switch ? "B" : "A");
    case psx::PadToken::East:
        return device == ui::Device::PlayStation ? "Circle"
                                                 : (device == ui::Device::Switch ? "A" : "B");
    case psx::PadToken::West:
        return device == ui::Device::PlayStation ? "Square"
                                                 : (device == ui::Device::Switch ? "Y" : "X");
    case psx::PadToken::North:
        return device == ui::Device::PlayStation ? "Triangle"
                                                 : (device == ui::Device::Switch ? "X" : "Y");
    case psx::PadToken::LeftShoulder:
        return device == ui::Device::PlayStation ? "L1"
                                                 : (device == ui::Device::Switch ? "L" : "LB");
    case psx::PadToken::RightShoulder:
        return device == ui::Device::PlayStation ? "R1"
                                                 : (device == ui::Device::Switch ? "R" : "RB");
    case psx::PadToken::LeftTrigger:
        return device == ui::Device::PlayStation ? "L2"
                                                 : (device == ui::Device::Switch ? "ZL" : "LT");
    case psx::PadToken::RightTrigger:
        return device == ui::Device::PlayStation ? "R2"
                                                 : (device == ui::Device::Switch ? "ZR" : "RT");
    case psx::PadToken::Start:
        return device == ui::Device::PlayStation ? "Start"
                                                 : (device == ui::Device::Switch ? "+" : "Menu");
    case psx::PadToken::Back:
        return device == ui::Device::PlayStation ? "Select"
                                                 : (device == ui::Device::Switch ? "-" : "View");
    default:
        return {};
    }
}

[[nodiscard]] bool NpcActionClosesDialog(runtime::DevRoomNpcAction action) noexcept
{
    using A = runtime::DevRoomNpcAction;
    return action == A::SafeReturn || action == A::OpenWorkbench ||
           action == A::EnterBossColiseum || action == A::EnterBarracks ||
           action == A::EnterWorkshop || action == A::EnterWorldGate ||
           action == A::ReturnToPlaza || action == A::FightBoss ||
           action == A::FightAreaFormation || action == A::EnterSubRoom;
}

void StartDummyFromDialog(OverlayState& ov)
{
    auto& st = ov.dev_room.npc_dialog;
    const bool ok = StageSandbox(ov, kDummy.stage);
    st.open = !ok;
    st.feedback = ok ? "" : ov.dev_room.result;
    PlayUISfx(ov, ok ? SkinSfxID::Confirm : SkinSfxID::Error);
}

void InvokeActiveNpcChoice(OverlayState& ov, const runtime::DevRoom& svc)
{
    ui::DevRoomNpcDialogState& st = ov.dev_room.npc_dialog;
    if (svc.invoke_npc_choice == nullptr || st.dialog.choice_count <= 0)
    {
        st.open = false;
        return;
    }
    const auto action = static_cast<runtime::DevRoomNpcAction>(st.dialog.choice_actions[st.cursor]);
    if (action == runtime::DevRoomNpcAction::StartDummy)
    {
        StartDummyFromDialog(ov);
        return;
    }
    if (action == runtime::DevRoomNpcAction::CycleDragonTier && ov.cfg.host.settings != nullptr)
    {
        const int step =
            st.dialog.choice_params[st.cursor] != 0 ? st.dialog.choice_params[st.cursor] : 1;
        int& tier = ov.cfg.host.settings->cheats.world_tier;
        tier = (tier + step + 21) % 21;
        st.feedback = std::format("Dragon Tier set to {}", tier);
        PushToast(ov, st.feedback, ActiveTheme(ov).accent);
        return;
    }
    char result_buf[kNpcResultBufCap] = {};
    const bool ok =
        svc.invoke_npc_choice(st.dialog.npc_index, st.cursor, result_buf, sizeof(result_buf));
    PlayUISfx(ov, ok ? SkinSfxID::Confirm : SkinSfxID::Error);
    st.open = !NpcActionClosesDialog(action);
    st.feedback = st.open ? result_buf : "";
    if (result_buf[0] != '\0')
    {
        PushToast(ov, result_buf, ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
    }
}

void DrawJrpgDialogFrame(const ui::Canvas& c, const core::math::Rect& box,
                         const ui::UITheme& ui_theme)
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

void DrawNpcNameplate(const ui::Canvas& c, const core::math::Rect& box,
                      ui::DevRoomNpcDialogState& st, const ui::UITheme& ui_theme)
{
    const auto& dlg = st.dialog;
    std::array<char, runtime::kDevRoomNameMax * 2 + 8> text{};
    const auto end =
        std::format_to(text.begin(), "{}{}{}", dlg.name, dlg.role[0] ? "  ·  " : "", dlg.role);
    const std::string_view plate_text(text.begin(), end);
    const float font = c.Px(kNpcNameFontPx);
    const float pad_x = c.Px(kNpcNameplatePadPx);
    const float plate_h = c.Px(kNpcNameplateHeightPx);
    const float plate_w =
        ui::MeasureUIText(c, plate_text, font, ui_theme, true).x + (pad_x * kNpcDouble);
    const float x0 = box.x0 + c.Px(kNpcBoxPadPx);
    const float y0 = box.y0 - c.Px(kNpcNameplateOffsetYPx);
    const core::math::Rect plate{x0, y0, std::min(x0 + plate_w, box.x1 - c.Px(kNpcBoxPadPx)),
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
    const auto fitted = ui::FitUITextInto(st.fit_buffer, c, plate_text, font,
                                          plate.W() - (pad_x * kNpcDouble), ui_theme, true);
    const ui::Color4 name_col = ui_theme.HasGameStyle() ? ui_theme.accent : kNpcNameGold;
    ui::DrawUIText(c, {plate.x0 + pad_x, plate.y0 + ((plate.H() - font) * kHalf)}, font, name_col,
                   1.0F, fitted, ui_theme, true, true);
}
} // namespace

std::string_view ResolveDevRoomInteractLabel(const OverlayState& ov) noexcept
{
    const std::uint16_t wire_mask =
        ResolveGameActionMask(ov, runtime::GameInputAction::Interact, psx::detail::kCross);
    const std::size_t idx = PrimaryPadButtonIndex(psx::detail::ToPsyqMask(wire_mask));
    if (idx >= runtime::kPadButtonCount)
    {
        return "Interact";
    }
    const ui::Device device = ActiveDevice(ov);
    if (device == ui::Device::Keyboard)
    {
        return !ov.bindings.keys[idx].empty() ? std::string_view(ov.bindings.keys[idx].front())
                                              : std::string_view("Interact");
    }
    if (!ov.bindings.pad[idx].empty())
    {
        runtime::PadChord chord;
        if (runtime::ParsePadChord(ov.bindings.pad[idx].front(), chord) && !chord.tokens.empty())
        {
            if (const std::string_view label = PadTokenLabelForDevice(device, chord.tokens.front());
                !label.empty())
            {
                return label;
            }
        }
    }
    return "Interact";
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
        runtime::DevRoomNpcDialog dlg{};
        if (!IsNpcInteractEvent(ov, event) || svc.nearby_npc_dialog == nullptr ||
            !svc.nearby_npc_dialog(dlg) || !dlg.active)
        {
            return false;
        }
        st.open = true;
        st.cursor = 0;
        st.feedback.clear();
        st.dialog = dlg;
        st.fit_buffer.reserve(runtime::kDevRoomNpcGreetingMax + kNpcResultBufCap);
        PlayUISfx(ov, SkinSfxID::Open);
        return true;
    }
    if (IsNpcCancelEvent(ov, event))
    {
        PlayUISfx(ov, SkinSfxID::Cancel);
        st.open = false;
        return true;
    }
    if (const int step = NpcVerticalStep(ov, event); step != 0 && st.dialog.choice_count > 0)
    {
        PlayUISfx(ov, SkinSfxID::Move);
        st.cursor = (st.cursor + step + st.dialog.choice_count) % st.dialog.choice_count;
        return true;
    }
    if (IsNpcConfirmEvent(ov, event))
    {
        InvokeActiveNpcChoice(ov, svc);
        return true;
    }
    return false;
}

namespace
{
void DrawDevRoomNpcChoiceHighlight(const ui::Canvas& c, const core::math::Rect& hl, float inner_x,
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
                           const core::math::Rect& box, float pad, float inner_x, float row_h,
                           int rows, const ui::UITheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float choice_font = c.Px(kNpcChoiceFontPx);
    const ui::Color4 active_col = gs ? ui_theme.accent : kNpcNameGold;
    const float inset = c.Px(kNpcChoiceHighlightInsetPx);
    const float text_x = inner_x + choice_font + inset;
    float cy = box.y0 + pad + c.Px(kNpcGreetingHeightPx) + c.Px(kNpcSectionGapPx);
    for (int i = 0; i < rows; ++i)
    {
        const bool active = i == st.cursor;
        if (active)
        {
            const core::math::Rect hl{inner_x - inset, cy, box.x1 - pad + inset, cy + row_h};
            DrawDevRoomNpcChoiceHighlight(c, hl, inner_x, cy, row_h, choice_font, ui_theme);
        }
        const std::string_view label = st.dialog.choice_labels[i];
        if (!gs && active)
        {
            ui::DrawUIText(c, {inner_x, cy + ((row_h - choice_font) * kHalf)}, choice_font,
                           active_col, 1.0F, ">", ui_theme, true, true);
        }
        const ui::Color4 label_col = active ? active_col : ui_theme.text_primary;
        ui::DrawUIText(c, {text_x, cy + ((row_h - choice_font) * kHalf)}, choice_font, label_col,
                       1.0F, label, ui_theme, active, active);
        cy += row_h;
    }
}
} // namespace

void DrawDevRoomNpcDialog(OverlayState& ov, const ui::UIFrame& frame, const ui::UITheme& ui_theme)
{
    auto& st = ov.dev_room.npc_dialog;
    if (!st.open || ov.mode != OverlayMode::Hidden || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::Canvas c(ov.active_backend, frame);
    const core::math::Rect safe = frame.Safe();
    const float pad = c.Px(kNpcBoxPadPx);
    const float margin = c.Px(kNpcBoxMarginPx);
    const float row_h = c.Px(kNpcRowHeightPx);
    const float width = std::min(c.Px(kNpcBoxMaxWidthPx), safe.W() - (margin * kNpcDouble));
    const int rows = std::max(0, std::min(st.dialog.choice_count, runtime::kDevRoomMaxNpcChoices));
    const float height = (pad * kNpcDouble) + c.Px(kNpcGreetingHeightPx) + c.Px(kNpcSectionGapPx) +
                         (static_cast<float>(rows) * row_h);
    const float x0 = safe.x0 + ((safe.W() - width) * kHalf);
    const float y1 = safe.y1 - margin;
    const core::math::Rect box{x0, y1 - height, x0 + width, y1};
    DrawJrpgDialogFrame(c, box, ui_theme);
    DrawNpcNameplate(c, box, st, ui_theme);
    const float inner_x = box.x0 + pad;
    const float inner_w = box.W() - (pad * kNpcDouble);
    const float greet_font = c.Px(kNpcGreetingFontPx);
    const std::string_view prompt_text =
        st.feedback.empty() ? std::string_view(st.dialog.greeting) : std::string_view(st.feedback);
    const auto greeting =
        ui::FitUITextInto(st.fit_buffer, c, prompt_text, greet_font, inner_w, ui_theme);
    const ui::Color4 greet_col = st.feedback.empty() ? ui_theme.text_primary : ui_theme.accent;
    ui::DrawUIText(c, {inner_x, box.y0 + pad + c.Px(kNpcGreetingTopOffsetPx)}, greet_font,
                   greet_col, 1.0F, greeting, ui_theme);
    DrawDevRoomNpcChoices(c, st, box, pad, inner_x, row_h, rows, ui_theme);
    c.Note(ui::ProbeKind::Region, "dev-room-npc-dialog", box);
}

} // namespace ui::detail
