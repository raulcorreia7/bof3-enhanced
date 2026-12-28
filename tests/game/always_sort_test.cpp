#include "always_sort_fixture.h"
#include "engine/settings/options.h"
#include "games/bof3/descriptor.h"
#include "sdk/runtime/gameplay.h"

#include <array>
#include <doctest.h>
#include <filesystem>
#include <system_error>

namespace
{

constexpr int kListItems = 0;
constexpr int kListWeapons = 1;
constexpr int kListArmors = 2;
constexpr int kListAccessories = 3;
constexpr int kListAbilitiesAttack = 6;
constexpr int kListAbilitiesSkill = 7;
constexpr int kListAbilityStock = 8;

constexpr int kOrderManual = 0;
constexpr int kOrderItemNormal = 1;
constexpr int kOrderItemCombat = 2;
constexpr int kOrderWeaponPower = 3;
constexpr int kOrderArmorDefense = 4;
constexpr int kOrderKind = 5;
constexpr int kOrderApDesc = 1;
constexpr int kOrderApAsc = 2;

void Configure(bool always_sort, const std::array<int, runtime::kMaxSortLists>& orders)
{
    const auto services = bof3::GameplayServices();
    services.load_sort_orders(orders);
    runtime::CheatFrame frame{};
    frame.always_sort = always_sort;
    services.apply_cheats(frame);
}

void CheckRetailOff()
{
    AlwaysSortFixtureReset();
    Configure(false, runtime::kDefaultSortOrders);
    AlwaysSortFixtureSelect(kListWeapons, kOrderWeaponPower);
    CHECK(AlwaysSortFixtureQueryOrder(kListWeapons) == runtime::kSortOrderNone);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 1U, 2) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 2U, 5) == 1);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 1U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 0) == 2U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 1) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 1) == 5U);
    std::array<int, runtime::kMaxSortLists> polled = runtime::kDefaultSortOrders;
    CHECK(!bof3::GameplayServices().poll_sort_orders(polled));
}

void CheckWeaponsAndManualClear()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);

    AlwaysSortFixtureSelect(kListWeapons, kOrderWeaponPower);
    CHECK(AlwaysSortFixtureQueryOrder(kListWeapons) == kOrderWeaponPower);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 1U, 2) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 2U, 5) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 3U, 3) == 1);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 0) == 5U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 1) == 3U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 1) == 3U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 2) == 1U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 2) == 2U);

    CHECK(AlwaysSortFixtureRemoveItem(kListWeapons, 2U, 5) == 1);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 3U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 0) == 3U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 1) == 1U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 1) == 2U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 2) == 0U);

    AlwaysSortFixtureSelect(kListWeapons, kOrderManual);
    CHECK(AlwaysSortFixtureQueryOrder(kListWeapons) == runtime::kSortOrderNone);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 2U, 4) == 1);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 3U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 1) == 1U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 2) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 2) == 4U);
}

void CheckItemsArmorsAccessories()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);

    AlwaysSortFixtureSelect(kListItems, kOrderWeaponPower);
    CHECK(AlwaysSortFixtureAddItem(kListItems, 1U, 1) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListItems, 2U, 4) == 1);
    CHECK(AlwaysSortFixtureItemID(kListItems, 0) == 1U);
    CHECK(AlwaysSortFixtureItemID(kListItems, 1) == 2U);

    AlwaysSortFixtureSelect(kListItems, kOrderItemNormal);
    CHECK(AlwaysSortFixtureItemID(kListItems, 0) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListItems, 0) == 4U);
    CHECK(AlwaysSortFixtureItemID(kListItems, 1) == 1U);
    CHECK(AlwaysSortFixtureItemCount(kListItems, 1) == 1U);

    AlwaysSortFixtureSelect(kListItems, kOrderItemCombat);
    CHECK(AlwaysSortFixtureAddItem(kListItems, 3U, 7) == 1);
    CHECK(AlwaysSortFixtureItemID(kListItems, 0) == 3U);
    CHECK(AlwaysSortFixtureItemCount(kListItems, 0) == 7U);

    AlwaysSortFixtureSelect(kListArmors, kOrderArmorDefense);
    CHECK(AlwaysSortFixtureAddItem(kListArmors, 1U, 2) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListArmors, 2U, 6) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListArmors, 3U, 4) == 1);
    CHECK(AlwaysSortFixtureItemID(kListArmors, 0) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListArmors, 0) == 6U);
    CHECK(AlwaysSortFixtureItemID(kListArmors, 1) == 3U);
    CHECK(AlwaysSortFixtureItemCount(kListArmors, 1) == 4U);

    AlwaysSortFixtureSelect(kListArmors, kOrderKind);
    CHECK(AlwaysSortFixtureItemID(kListArmors, 0) == 3U);
    CHECK(AlwaysSortFixtureItemCount(kListArmors, 0) == 4U);
    CHECK(AlwaysSortFixtureItemID(kListArmors, 1) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListArmors, 1) == 6U);
    CHECK(AlwaysSortFixtureItemID(kListArmors, 2) == 1U);
    CHECK(AlwaysSortFixtureItemCount(kListArmors, 2) == 2U);

    AlwaysSortFixtureSelect(kListAccessories, kOrderKind);
    CHECK(AlwaysSortFixtureAddItem(kListAccessories, 1U, 1) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListAccessories, 2U, 3) == 1);
    CHECK(AlwaysSortFixtureItemID(kListAccessories, 0) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListAccessories, 0) == 3U);
    CHECK(AlwaysSortFixtureItemID(kListAccessories, 1) == 1U);
    CHECK(AlwaysSortFixtureItemCount(kListAccessories, 1) == 1U);
}

void CheckSkillsAndStock()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);

    AlwaysSortFixtureSelect(kListAbilitiesAttack, kOrderApDesc);
    CHECK(AlwaysSortFixtureAddAbility(1, 0, 0) == 1);
    CHECK(AlwaysSortFixtureAddAbility(2, 0, 0) == 1);
    CHECK(AlwaysSortFixtureAddAbility(3, 0, 0) == 1);
    CHECK(AlwaysSortFixtureCharAbility(0, 2, 0) == 2U);
    CHECK(AlwaysSortFixtureCharAbility(0, 2, 1) == 3U);
    CHECK(AlwaysSortFixtureCharAbility(0, 2, 2) == 1U);

    AlwaysSortFixtureSelect(kListAbilitiesSkill, kOrderApAsc);
    CHECK(AlwaysSortFixtureAddAbility(5, 0, 0) == 1);
    CHECK(AlwaysSortFixtureAddAbility(4, 0, 0) == 1);
    CHECK(AlwaysSortFixtureAddAbility(6, 0, 0) == 1);
    CHECK(AlwaysSortFixtureCharAbility(0, 3, 0) == 4U);
    CHECK(AlwaysSortFixtureCharAbility(0, 3, 1) == 6U);
    CHECK(AlwaysSortFixtureCharAbility(0, 3, 2) == 5U);

    AlwaysSortFixtureSelect(kListAbilityStock, kOrderApDesc);
    CHECK(AlwaysSortFixtureAddAbility(4, 0, 1) == 1);
    CHECK(AlwaysSortFixtureAddAbility(5, 0, 1) == 1);
    CHECK(AlwaysSortFixtureAddAbility(6, 0, 1) == 1);
    CHECK(AlwaysSortFixtureStockAbility(0) == 5U);
    CHECK(AlwaysSortFixtureStockAbility(1) == 6U);
    CHECK(AlwaysSortFixtureStockAbility(2) == 4U);
}

void CheckPersistenceRoundTrip()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);
    AlwaysSortFixtureSelect(kListWeapons, kOrderWeaponPower);
    AlwaysSortFixtureSelect(kListAbilityStock, kOrderApAsc);

    std::array<int, runtime::kMaxSortLists> polled = runtime::kDefaultSortOrders;
    CHECK(bof3::GameplayServices().poll_sort_orders(polled));
    CHECK(polled[kListWeapons] == kOrderWeaponPower);
    CHECK(polled[kListAbilityStock] == kOrderApAsc);
    CHECK(!bof3::GameplayServices().poll_sort_orders(polled));

    const std::filesystem::path file =
        std::filesystem::current_path() / "always_sort_settings_test.toml";
    std::error_code ec;
    std::filesystem::remove(file, ec);

    runtime::Settings saved{};
    saved.cheats.always_sort = true;
    saved.sort_orders = polled;
    CHECK(runtime::SaveSettings(file, saved));

    const runtime::Settings reloaded = runtime::ReadSettings(file);
    std::filesystem::remove(file, ec);
    CHECK(reloaded.cheats.always_sort);
    CHECK(reloaded.sort_orders[kListWeapons] == kOrderWeaponPower);
    CHECK(reloaded.sort_orders[kListAbilityStock] == kOrderApAsc);

    AlwaysSortFixtureReset();
    Configure(reloaded.cheats.always_sort, reloaded.sort_orders);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 1U, 1) == 1);
    CHECK(AlwaysSortFixtureAddItem(kListWeapons, 2U, 4) == 1);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
    CHECK(AlwaysSortFixtureItemCount(kListWeapons, 0) == 4U);
    CHECK(AlwaysSortFixtureAddAbility(5, 0, 1) == 1);
    CHECK(AlwaysSortFixtureAddAbility(4, 0, 1) == 1);
    CHECK(AlwaysSortFixtureStockAbility(0) == 4U);
    CHECK(AlwaysSortFixtureStockAbility(1) == 5U);
}

void CheckBattleAndImmediateApply()
{
    AlwaysSortFixtureReset();
    std::array<int, runtime::kMaxSortLists> orders = runtime::kDefaultSortOrders;
    orders[kListWeapons] = kOrderWeaponPower;
    orders[kListAbilitiesAttack] = kOrderApDesc;

    AlwaysSortFixtureSeedItem(kListWeapons, 0, 1U, 1U);
    AlwaysSortFixtureSeedItem(kListWeapons, 1, 2U, 3U);
    AlwaysSortFixtureSeedMemberAbility(0, 0, 1U);
    AlwaysSortFixtureSeedMemberAbility(0, 1, 2U);

    // Pre-existing unsorted lists sort immediately when always_sort is enabled.
    Configure(true, orders);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
    CHECK(AlwaysSortFixtureMemberAbility(0, 0) == 2U);

    // Depleted/unsorted slots and live battle-member abilities re-sort on battle boundaries.
    AlwaysSortFixtureSeedItem(kListWeapons, 0, 0U, 0U);
    AlwaysSortFixtureSeedItem(kListWeapons, 1, 1U, 2U);
    AlwaysSortFixtureSeedItem(kListWeapons, 2, 2U, 1U);
    AlwaysSortFixtureSeedMemberAbility(0, 0, 1U);
    AlwaysSortFixtureSeedMemberAbility(0, 1, 3U);
    AlwaysSortFixtureSeedMemberAbility(0, 2, 2U);
    AlwaysSortFixtureFireBattleEvent(0, 0);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 1) == 1U);
    CHECK(AlwaysSortFixtureMemberAbility(0, 0) == 2U);
    CHECK(AlwaysSortFixtureMemberAbility(0, 1) == 3U);
    CHECK(AlwaysSortFixtureMemberAbility(0, 2) == 1U);

    AlwaysSortFixtureSeedItem(kListWeapons, 0, 1U, 1U);
    AlwaysSortFixtureSeedItem(kListWeapons, 1, 2U, 1U);
    AlwaysSortFixtureFireBattleEvent(1, 0);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);

    AlwaysSortFixtureSeedItem(kListWeapons, 0, 1U, 1U);
    AlwaysSortFixtureSeedItem(kListWeapons, 1, 2U, 1U);
    AlwaysSortFixtureFireBattleEvent(2, 1);
    CHECK(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
}

} // namespace

TEST_CASE("always_sort_test: retail off, weapons, items, skills, and persistence")
{
    CheckRetailOff();
    CheckWeaponsAndManualClear();
    CheckItemsArmorsAccessories();
    CheckSkillsAndStock();
    CheckPersistenceRoundTrip();
    CheckBattleAndImmediateApply();
}
