#include "game/descriptor.h"

#include "../suite.h"
#include "always_sort_fixture.h"
#include "api/runtime/gameplay.h"
#include "engine/settings/options.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <source_location>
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

void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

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
    Check(AlwaysSortFixtureQueryOrder(kListWeapons) == runtime::kSortOrderNone);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 1U, 2) == 1);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 2U, 5) == 1);
    Check(AlwaysSortFixtureItemID(kListWeapons, 0) == 1U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 0) == 2U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 1) == 2U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 1) == 5U);
    std::array<int, runtime::kMaxSortLists> polled = runtime::kDefaultSortOrders;
    Check(!bof3::GameplayServices().poll_sort_orders(polled));
}

void CheckWeaponsAndManualClear()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);

    AlwaysSortFixtureSelect(kListWeapons, kOrderWeaponPower);
    Check(AlwaysSortFixtureQueryOrder(kListWeapons) == kOrderWeaponPower);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 1U, 2) == 1);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 2U, 5) == 1);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 3U, 3) == 1);
    Check(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 0) == 5U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 1) == 3U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 1) == 3U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 2) == 1U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 2) == 2U);

    Check(AlwaysSortFixtureRemoveItem(kListWeapons, 2U, 5) == 1);
    Check(AlwaysSortFixtureItemID(kListWeapons, 0) == 3U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 0) == 3U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 1) == 1U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 1) == 2U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 2) == 0U);

    AlwaysSortFixtureSelect(kListWeapons, kOrderManual);
    Check(AlwaysSortFixtureQueryOrder(kListWeapons) == runtime::kSortOrderNone);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 2U, 4) == 1);
    Check(AlwaysSortFixtureItemID(kListWeapons, 0) == 3U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 1) == 1U);
    Check(AlwaysSortFixtureItemID(kListWeapons, 2) == 2U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 2) == 4U);
}

void CheckItemsArmorsAccessories()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);

    AlwaysSortFixtureSelect(kListItems, kOrderWeaponPower);
    Check(AlwaysSortFixtureAddItem(kListItems, 1U, 1) == 1);
    Check(AlwaysSortFixtureAddItem(kListItems, 2U, 4) == 1);
    Check(AlwaysSortFixtureItemID(kListItems, 0) == 1U);
    Check(AlwaysSortFixtureItemID(kListItems, 1) == 2U);

    AlwaysSortFixtureSelect(kListItems, kOrderItemNormal);
    Check(AlwaysSortFixtureItemID(kListItems, 0) == 2U);
    Check(AlwaysSortFixtureItemCount(kListItems, 0) == 4U);
    Check(AlwaysSortFixtureItemID(kListItems, 1) == 1U);
    Check(AlwaysSortFixtureItemCount(kListItems, 1) == 1U);

    AlwaysSortFixtureSelect(kListItems, kOrderItemCombat);
    Check(AlwaysSortFixtureAddItem(kListItems, 3U, 7) == 1);
    Check(AlwaysSortFixtureItemID(kListItems, 0) == 3U);
    Check(AlwaysSortFixtureItemCount(kListItems, 0) == 7U);

    AlwaysSortFixtureSelect(kListArmors, kOrderArmorDefense);
    Check(AlwaysSortFixtureAddItem(kListArmors, 1U, 2) == 1);
    Check(AlwaysSortFixtureAddItem(kListArmors, 2U, 6) == 1);
    Check(AlwaysSortFixtureAddItem(kListArmors, 3U, 4) == 1);
    Check(AlwaysSortFixtureItemID(kListArmors, 0) == 2U);
    Check(AlwaysSortFixtureItemCount(kListArmors, 0) == 6U);
    Check(AlwaysSortFixtureItemID(kListArmors, 1) == 3U);
    Check(AlwaysSortFixtureItemCount(kListArmors, 1) == 4U);

    AlwaysSortFixtureSelect(kListArmors, kOrderKind);
    Check(AlwaysSortFixtureItemID(kListArmors, 0) == 3U);
    Check(AlwaysSortFixtureItemCount(kListArmors, 0) == 4U);
    Check(AlwaysSortFixtureItemID(kListArmors, 1) == 2U);
    Check(AlwaysSortFixtureItemCount(kListArmors, 1) == 6U);
    Check(AlwaysSortFixtureItemID(kListArmors, 2) == 1U);
    Check(AlwaysSortFixtureItemCount(kListArmors, 2) == 2U);

    AlwaysSortFixtureSelect(kListAccessories, kOrderKind);
    Check(AlwaysSortFixtureAddItem(kListAccessories, 1U, 1) == 1);
    Check(AlwaysSortFixtureAddItem(kListAccessories, 2U, 3) == 1);
    Check(AlwaysSortFixtureItemID(kListAccessories, 0) == 2U);
    Check(AlwaysSortFixtureItemCount(kListAccessories, 0) == 3U);
    Check(AlwaysSortFixtureItemID(kListAccessories, 1) == 1U);
    Check(AlwaysSortFixtureItemCount(kListAccessories, 1) == 1U);
}

void CheckSkillsAndStock()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);

    AlwaysSortFixtureSelect(kListAbilitiesAttack, kOrderApDesc);
    Check(AlwaysSortFixtureAddAbility(1, 0, 0) == 1);
    Check(AlwaysSortFixtureAddAbility(2, 0, 0) == 1);
    Check(AlwaysSortFixtureAddAbility(3, 0, 0) == 1);
    Check(AlwaysSortFixtureCharAbility(0, 2, 0) == 2U);
    Check(AlwaysSortFixtureCharAbility(0, 2, 1) == 3U);
    Check(AlwaysSortFixtureCharAbility(0, 2, 2) == 1U);

    AlwaysSortFixtureSelect(kListAbilitiesSkill, kOrderApAsc);
    Check(AlwaysSortFixtureAddAbility(5, 0, 0) == 1);
    Check(AlwaysSortFixtureAddAbility(4, 0, 0) == 1);
    Check(AlwaysSortFixtureAddAbility(6, 0, 0) == 1);
    Check(AlwaysSortFixtureCharAbility(0, 3, 0) == 4U);
    Check(AlwaysSortFixtureCharAbility(0, 3, 1) == 6U);
    Check(AlwaysSortFixtureCharAbility(0, 3, 2) == 5U);

    AlwaysSortFixtureSelect(kListAbilityStock, kOrderApDesc);
    Check(AlwaysSortFixtureAddAbility(4, 0, 1) == 1);
    Check(AlwaysSortFixtureAddAbility(5, 0, 1) == 1);
    Check(AlwaysSortFixtureAddAbility(6, 0, 1) == 1);
    Check(AlwaysSortFixtureStockAbility(0) == 5U);
    Check(AlwaysSortFixtureStockAbility(1) == 6U);
    Check(AlwaysSortFixtureStockAbility(2) == 4U);
}

void CheckPersistenceRoundTrip()
{
    AlwaysSortFixtureReset();
    Configure(true, runtime::kDefaultSortOrders);
    AlwaysSortFixtureSelect(kListWeapons, kOrderWeaponPower);
    AlwaysSortFixtureSelect(kListAbilityStock, kOrderApAsc);

    std::array<int, runtime::kMaxSortLists> polled = runtime::kDefaultSortOrders;
    Check(bof3::GameplayServices().poll_sort_orders(polled));
    Check(polled[kListWeapons] == kOrderWeaponPower);
    Check(polled[kListAbilityStock] == kOrderApAsc);
    Check(!bof3::GameplayServices().poll_sort_orders(polled));

    const std::filesystem::path file =
        std::filesystem::current_path() / "always_sort_settings_test.toml";
    std::error_code ec;
    std::filesystem::remove(file, ec);

    runtime::Settings saved{};
    saved.cheats.always_sort = true;
    saved.sort_orders = polled;
    Check(runtime::SaveSettings(file, saved));

    const runtime::Settings reloaded = runtime::ReadSettings(file);
    std::filesystem::remove(file, ec);
    Check(reloaded.cheats.always_sort);
    Check(reloaded.sort_orders[kListWeapons] == kOrderWeaponPower);
    Check(reloaded.sort_orders[kListAbilityStock] == kOrderApAsc);

    AlwaysSortFixtureReset();
    Configure(reloaded.cheats.always_sort, reloaded.sort_orders);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 1U, 1) == 1);
    Check(AlwaysSortFixtureAddItem(kListWeapons, 2U, 4) == 1);
    Check(AlwaysSortFixtureItemID(kListWeapons, 0) == 2U);
    Check(AlwaysSortFixtureItemCount(kListWeapons, 0) == 4U);
    Check(AlwaysSortFixtureAddAbility(5, 0, 1) == 1);
    Check(AlwaysSortFixtureAddAbility(4, 0, 1) == 1);
    Check(AlwaysSortFixtureStockAbility(0) == 4U);
    Check(AlwaysSortFixtureStockAbility(1) == 5U);
}

}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    CheckRetailOff();
    CheckWeaponsAndManualClear();
    CheckItemsArmorsAccessories();
    CheckSkillsAndStock();
    CheckPersistenceRoundTrip();
    return 0;
}

const test_suite::Entry kEntry{"always_sort_test", RunTest};

} // namespace
