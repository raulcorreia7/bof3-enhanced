#include "../test_util.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/pad/pad_bits.h"
#include "engine/diagnostics/observe.h"
#include "engine/input/keybindings.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "engine/settings/cli_options.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/save_codec.h"
#include "sdk/runtime/overlay_registry.h"
#include "shop_purchase_fixture.h"
#include <content/retail/emi.hpp>
#include <content/retail/records.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <game/item.h>
#include <game/records.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// The native GAME table and the SHOP overlay's row and cursor selection.
// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern ShopStock g_GameShopStock[SHOP_COUNT];
    extern std::uint8_t* g_ShopActiveStock;
    extern std::uint8_t g_ShopStockParam;
    extern std::int8_t g_ShopStockIndex;
    extern std::uint8_t g_ShopItemCategory;
    extern std::uint8_t g_ShopItemId;
    extern std::uint8_t g_ShopItemCount;
    extern std::int32_t g_ShopItemPrice;
}

// NOLINTEND(readability-identifier-naming)

namespace
{
using content::retail::ShopTable;
constexpr auto kShop = SHOP_MCNEIL_GENERAL;
constexpr int kRouteBudget = 70000;
constexpr int kSkipExitCode = 77;
// mcneil-shop waits 90 VBlanks, then enters Buy for 66 VBlanks.
constexpr int kBuyOffset = 140;
constexpr std::uint8_t kSelectItem = 1;
constexpr std::uint8_t kSelectQuantity = 2;
constexpr std::uint8_t kConfirmPurchase = 3;
constexpr std::uint32_t kFixtureZenny = 100;
constexpr std::uint32_t kInsufficientZenny = 9;
constexpr std::int32_t kHerbPrice = 10;

bool MatchesStock(const ShopTable& definitions)
{
    static_assert(ShopTable::Rows{}.size() == SHOP_COUNT);
    static_assert(content::retail::ShopDefinition{}.slots.size() == SHOP_STOCK_MAX);
    for (std::size_t id = 0; id < definitions.rows().size(); ++id)
    {
        const auto& row = definitions.rows()[id];
        const auto& live = g_GameShopStock[id];
        if (row.count != live.item_count)
        {
            std::fprintf(stderr, "shop %zu count differs\n", id);
            return false;
        }
        // Inactive pairs are part of the retail record too.
        for (std::size_t i = 0; i < row.slots.size(); ++i)
        {
            if (static_cast<std::uint8_t>(row.slots[i].category) != live.slots[i].item_type ||
                row.slots[i].index != live.slots[i].item_index)
            {
                std::fprintf(stderr, "shop %zu slot %zu differs\n", id, i);
                return false;
            }
        }
    }
    return true;
}

bool VerifyMcNeilEdit(std::span<const std::byte> bytes, content::retail::EmiArchive& archive,
                      const ShopTable& definitions)
{
    auto& payload = archive.entries.front().payload;
    auto rows = definitions.rows();
    auto& row = rows[kShop];
    if (row.count < 2 || row.slots[0].category != row.slots[1].category ||
        row.slots[0].index == row.slots[1].index)
    {
        return false;
    }
    row.slots[0] = row.slots[1];
    content::retail::encode_shops(ShopTable(rows), payload);
    auto edited = content::retail::encode_emi(archive);
    // Independent of the codec's offset, check the change against the Decomp layout.
    constexpr std::size_t kTableOffset = 0x3528c;
    constexpr auto kIndex = kTableOffset + (kShop * sizeof(ShopStock)) +
                            offsetof(ShopStock, slots) + offsetof(ShopStockItem, item_index);
    if (edited.size() <= kIndex || edited[kIndex] != std::byte{row.slots[0].index})
    {
        return false;
    }
    edited[kIndex] = std::byte{definitions.rows()[kShop].slots[0].index};
    content::retail::encode_shops(definitions, payload);
    return std::ranges::equal(bytes, edited) &&
           std::ranges::equal(bytes, content::retail::encode_emi(archive));
}

std::optional<ShopTable> ReadDefinitions(psx::IDiscSource& disc)
{
    const auto file = disc.ReadFile("BIN/ETC/GAME.EMI");
    if (!file)
    {
        return std::nullopt;
    }
    const auto bytes = std::as_bytes(std::span(*file));
    auto archive = content::retail::parse_emi(bytes);
    if (archive.entries.empty())
    {
        return std::nullopt;
    }
    auto& payload = archive.entries.front().payload;
    const auto definitions = content::retail::parse_shops(payload);
    content::retail::encode_shops(definitions, payload);
    if (!std::ranges::equal(bytes, content::retail::encode_emi(archive)) ||
        !VerifyMcNeilEdit(bytes, archive, definitions))
    {
        std::fprintf(stderr, "GAME.EMI round trip or McNeil edit failed\n");
        return std::nullopt;
    }
    return definitions;
}

std::optional<std::int64_t> Event(std::string_view event, const void* user)
{
    return static_cast<const runtime::SessionObserver*>(user)->EventVBlank(event);
}

bool CheckBuyMenu(const ShopTable& definitions)
{
    const auto& first = definitions.rows()[kShop].slots.front();
    std::printf("shop %u, slot %d, category %u, item %u\n", g_ShopStockParam, g_ShopStockIndex,
                g_ShopItemCategory, g_ShopItemId);
    return g_ShopStockParam == kShop &&
           g_ShopActiveStock == static_cast<void*>(&g_GameShopStock[kShop]) &&
           MatchesStock(definitions) && g_ShopStockIndex == 0 &&
           g_ShopItemCategory == static_cast<std::uint8_t>(first.category) &&
           g_ShopItemId == first.index;
}

bool SamePurchase(const ShopPurchaseState& actual, const ShopPurchaseState& expected)
{
    return actual.zenny == expected.zenny && actual.herbs == expected.herbs;
}

bool PressShopButton(runtime::Machine& machine, std::uint16_t button)
{
    // Match the route's button hold, then release long enough for a new press edge.
    constexpr int kHoldVBlanks = 6;
    for (const std::uint16_t pad : {button, std::uint16_t{0}})
    {
        for (int tick = 0; tick < kHoldVBlanks; ++tick)
        {
            if (!machine.RunVBlank({pad}).running)
            {
                return false;
            }
            platform::gfx::DefaultVideo().Present();
        }
    }
    return true;
}

bool AtHealingHerbRow()
{
    return ShopFixtureBuyPhase() == kSelectItem && g_ShopStockIndex == 0 &&
           g_ShopItemCategory == ITEM_CATEGORY_ITEM && g_ShopItemId == ITEM_HEALING_HERB;
}

bool CheckInsufficientFunds(runtime::Machine& machine)
{
    // Try this first, so the price set by item selection proves Confirm reached the game.
    if (!AtHealingHerbRow() || g_ShopItemPrice == kHerbPrice)
    {
        std::fputs("insufficient-funds fixture did not start at an unquoted Healing Herb row\n",
                   stderr);
        return false;
    }
    ShopFixtureSetZenny(kInsufficientZenny);
    const ShopPurchaseState before = ShopFixtureReadPurchase();
    if (!PressShopButton(machine, psx::detail::kCross))
    {
        return false;
    }
    const ShopPurchaseState after = ShopFixtureReadPurchase();
    std::printf("Insufficient funds: price %d, phase %u, zenny %u -> %u, herbs %u -> %u\n",
                g_ShopItemPrice, ShopFixtureBuyPhase(), before.zenny, after.zenny, before.herbs,
                after.herbs);
    return g_ShopItemPrice == kHerbPrice && AtHealingHerbRow() && SamePurchase(after, before);
}

bool OpenHerbConfirmation(runtime::Machine& machine, const ShopPurchaseState& before)
{
    if (!AtHealingHerbRow())
    {
        std::fputs("purchase fixture did not start at the Healing Herb row\n", stderr);
        return false;
    }
    if (!PressShopButton(machine, psx::detail::kCross) ||
        ShopFixtureBuyPhase() != kSelectQuantity || g_ShopItemCount != 1 ||
        g_ShopItemPrice != kHerbPrice)
    {
        std::fputs("purchase fixture did not select one Healing Herb at its retail price\n",
                   stderr);
        return false;
    }
    if (!PressShopButton(machine, psx::detail::kCross) ||
        ShopFixtureBuyPhase() != kConfirmPurchase ||
        !SamePurchase(ShopFixtureReadPurchase(), before))
    {
        std::fputs("purchase fixture did not reach confirmation with holdings unchanged\n", stderr);
        return false;
    }
    return true;
}

bool CheckCancelledPurchase(runtime::Machine& machine)
{
    ShopFixtureSetZenny(kFixtureZenny);
    const ShopPurchaseState before = ShopFixtureReadPurchase();
    // The retail US route uses Cross to confirm and Triangle to cancel.
    if (!OpenHerbConfirmation(machine, before) || !PressShopButton(machine, psx::detail::kTriangle))
    {
        return false;
    }
    const ShopPurchaseState after = ShopFixtureReadPurchase();
    std::printf("Cancelled purchase: phase %u, zenny %u -> %u, herbs %u -> %u\n",
                ShopFixtureBuyPhase(), before.zenny, after.zenny, before.herbs, after.herbs);
    return AtHealingHerbRow() && SamePurchase(after, before);
}

bool BuyOneHerb(runtime::Machine& machine, ShopPurchaseState& expected)
{
    ShopFixtureSetZenny(kFixtureZenny);
    const ShopPurchaseState before = ShopFixtureReadPurchase();
    if (!OpenHerbConfirmation(machine, before) || !PressShopButton(machine, psx::detail::kCross))
    {
        return false;
    }
    expected = {before.zenny - kHerbPrice, before.herbs + 1};
    const ShopPurchaseState after = ShopFixtureReadPurchase();
    std::printf("Healing Herb purchase fixture: zenny %u -> %u, herbs %u -> %u\n", before.zenny,
                after.zenny, before.herbs, after.herbs);
    return SamePurchase(after, expected) && AtHealingHerbRow();
}

bool TransferSaveFile(std::span<const std::uint8_t> image, std::span<std::uint8_t> loaded)
{
    constexpr char kCardFile[] = "bu00:BASLUS-00422BOF300";
    constexpr int kCreateOneBlock = (1 << 16) | 0x0200;
    const auto temp = test_util::MakeTempDir("bof3-shop-card");
    auto card = test_util::MakeOnHeap<psx::MemoryCards>();
    card->Configure(temp);
    const int slot = card->Open(kCardFile, kCreateOneBlock);
    const auto written = card->Write(slot, image.data(), image.size());
    const int closed = card->Close(slot);

    card->ReloadCard(0);
    const int reopened = card->Open(kCardFile, 1);
    const auto read = card->Read(reopened, loaded.data(), loaded.size());
    const int closed_again = card->Close(reopened);
    std::error_code cleanup;
    std::filesystem::remove_all(temp, cleanup);
    return std::cmp_equal(written, image.size()) && closed == 0 &&
           std::cmp_equal(read, loaded.size()) && closed_again == 0 && !cleanup;
}

bool CheckPurchasedSave(const ShopPurchaseState& expected)
{
    // Run the native slot builder directly, then exercise the raw card file's disk round trip.
    // The test fixture does not navigate the camp save or Continue menus.
    std::array<std::uint8_t, psx::kMemCardBlockSize> frame{};
    std::array<std::uint8_t, psx::kMemCardBlockSize> loaded{};
    const std::size_t size = ShopFixtureBuildSave(frame.data(), frame.size());
    const auto saved_file = std::span(frame).first(size);
    const auto reopened_file = std::span(loaded).first(size);
    ShopPurchaseState persisted{};
    if (size == 0 || !TransferSaveFile(saved_file, reopened_file) ||
        !std::ranges::equal(saved_file, reopened_file) ||
        !bof3::VerifySaveChecksum(reopened_file) ||
        !ShopFixtureReadSavedPurchase(reopened_file.data(), size, &persisted))
    {
        std::fputs("purchase fixture card file did not round-trip with a valid checksum\n", stderr);
        return false;
    }
    std::printf("Reopened card fixture: zenny %u, herbs %u\n", persisted.zenny, persisted.herbs);
    return SamePurchase(persisted, expected);
}

bool VisitShop(psx::IDiscSource& disc, const runtime::InputScript& route,
               const ShopTable& definitions)
{
    const runtime::Options options{};
    runtime::SessionObserver observer;
    observer.Start(options, bof3::GameDescriptor().overlays);
    auto machine =
        runtime::Machine::Create(disc, bof3::GameDescriptor(), platform::gfx::DefaultVideo());
    if (!machine || !MatchesStock(definitions))
    {
        return false;
    }
    psx::SetFastCdLoad(true);
    psx::SetDeterministicMode(true);
    machine->SetOnImagesChanged(
        [](const runtime::OverlayRegistry& images, void* user)
        { static_cast<runtime::SessionObserver*>(user)->OnImagesChanged(images); }, &observer);

    const auto party_pos = bof3::GameplayServices().read_party_pos;
    const auto* shop = machine->Images().Named("emi/etc/shop/00");
    if (shop == nullptr)
    {
        return false;
    }
    for (int tick = 0; tick < kRouteBudget; ++tick)
    {
        const auto now = static_cast<std::int64_t>(machine->VSync());
        const auto input = runtime::SampleInputScript(route, now, Event, &observer, party_pos);
        if (route.failed || !machine->RunVBlank({input}).running)
        {
            std::fprintf(stderr, "McNeil route failed at %d\n", tick);
            return false;
        }
        platform::gfx::DefaultVideo().Present();
        const auto vsync = static_cast<std::int64_t>(machine->VSync());
        observer.OnVBlank(vsync, machine->Frame().display_on);
        const auto opened = observer.EventVBlank("image:emi/etc/shop/00");
        if (opened && vsync == *opened + kBuyOffset)
        {
            std::printf("Buy at VBlank %lld\n", static_cast<long long>(vsync));
            ShopPurchaseState expected{};
            return machine->Images().IsInstalled(*shop) && CheckBuyMenu(definitions) &&
                   CheckInsufficientFunds(*machine) && CheckCancelledPurchase(*machine) &&
                   BuyOneHerb(*machine, expected) && CheckPurchasedSave(expected);
        }
    }
    std::fprintf(stderr, "SHOP never opened\n");
    return false;
}
} // namespace

int main(int argc, char** argv)
{
    const char* path = core::GetEnv("BOF3_DISC");
    if (path == nullptr || *path == '\0' || !std::filesystem::exists(path))
    {
        std::puts("shop_stock_test skipped (BOF3_DISC unavailable)");
        return kSkipExitCode;
    }
    runtime::InputScript route;
    std::string error;
    if (argc != 2 || !runtime::ParseInputScript(argv[1], route, error))
    {
        std::fprintf(stderr, "expected flattened McNeil route: %s\n", error.c_str());
        return 1;
    }
    const auto& game = bof3::GameDescriptor();
    const std::array<std::filesystem::path, 1> candidates{path};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe, game.catalog);
    if (!disc)
    {
        return 1;
    }
    const auto definitions = ReadDefinitions(*disc);
    platform::SetHeadlessMode(true);
    const bool success = definitions && VisitShop(*disc, route, *definitions);
    platform::ShutdownPlatform();
    return success ? 0 : 1;
}
