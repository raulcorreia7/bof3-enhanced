#include "compat/psx/bus/address_space.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/core/math/endian.h"
#include "engine/platform/os/os.h"
#include "games/bof3/emi.h"
#include "games/bof3/qol/desert_directions.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace
{
constexpr std::uint32_t kAreaTextAddress = 0x80010000U;
constexpr std::size_t kCampTableSize = 8938U;
constexpr std::size_t kTextEntry = 11U;
constexpr std::uint16_t kFirstDesertCamp = 191U;
constexpr std::uint16_t kSecondDesertCamp = 192U;
constexpr std::uint16_t kDesertEntrance = 193U;
constexpr std::array<std::uint8_t, 4> kWest{'w', 'e', 's', 't'};
constexpr std::array<std::uint8_t, 4> kEast{'e', 'a', 's', 't'};
constexpr std::array<std::size_t, 2> kActions{6153U, 6173U};
constexpr std::size_t kStarBearing = 6140U;

std::uint16_t g_area = 0U;

void CheckUnloadedAndUnrecognizedText(std::span<std::uint8_t> table)
{
    g_area = kFirstDesertCamp;
    std::ranges::fill(table, 0U);
    bof3::ApplyDesertDirections(true);
    bof3::ApplyDesertDirections(false);
    CHECK(std::ranges::all_of(table, [](std::uint8_t value) { return value == 0U; }));

    // The slot and action words alone are insufficient to identify the US record.
    core::endian::WriteLe16(table.data() + 216U, 6034U);
    core::endian::WriteLe16(table.data() + 218U, 6339U);
    for (const auto offset : kActions)
    {
        std::ranges::copy(kWest, table.data() + offset);
    }
    const std::vector<std::uint8_t> unrecognized(table.begin(), table.end());
    bof3::ApplyDesertDirections(true);
    CHECK(std::ranges::equal(table, unrecognized));
}

void CheckCampText(psx::IDiscSource& disc, std::string_view path, std::uint16_t area,
                   std::span<std::uint8_t> table)
{
    const auto archive = disc.ReadFile(path);
    std::vector<bof3::EmiTocEntry> entries;
    if (!archive || !bof3::ParseEmiToc(*archive, entries) || entries.size() <= kTextEntry)
    {
        CHECK(false);
        return;
    }
    const auto& text = entries[kTextEntry];
    if (text.load_arg != kAreaTextAddress || text.type != 0U || text.size != table.size())
    {
        CHECK(false);
        return;
    }
    const auto original = std::span(*archive).subspan(text.data_offset, text.size);
    CHECK(std::ranges::equal(original.subspan(kStarBearing, kWest.size()), kWest));
    std::vector<std::uint8_t> corrected(original.begin(), original.end());
    for (const auto offset : kActions)
    {
        CHECK(std::ranges::equal(original.subspan(offset, kWest.size()), kWest));
        std::ranges::copy(kEast, corrected.data() + offset);
    }

    std::ranges::copy(original, table.begin());
    g_area = kDesertEntrance;
    bof3::ApplyDesertDirections(true);
    CHECK(std::ranges::equal(table, original));

    g_area = area;
    bof3::ApplyDesertDirections(true);
    CHECK(std::ranges::equal(table, corrected));
    bof3::ApplyDesertDirections(true);
    CHECK(std::ranges::equal(table, corrected));
    bof3::ApplyDesertDirections(false);
    CHECK(std::ranges::equal(table, original));

    bof3::ApplyDesertDirections(true);
    CHECK(std::ranges::equal(table, corrected));
    std::ranges::copy(original, table.begin());
    bof3::ApplyDesertDirections(true);
    CHECK(std::ranges::equal(table, corrected));
    bof3::ApplyDesertDirections(false);
    CHECK(std::ranges::equal(table, original));
}
}

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" std::uint16_t ObservedArea(void)
{
    return g_area;
}

TEST_CASE("desert_directions_test: unloaded, unrecognized, and retail camp text")
{
    auto* const guest_text = psx::HostPointer(kAreaTextAddress);
    CHECK(guest_text != nullptr);
    if (guest_text == nullptr)
    {
        return;
    }
    const std::span<std::uint8_t> table(guest_text, kCampTableSize);
    CheckUnloadedAndUnrecognizedText(table);

    const char* const cue = core::os::GetEnv("BOF3_DISC");
    if (cue == nullptr || *cue == '\0')
    {
        MESSAGE("Retail camps skipped (BOF3_DISC is unset)");
        return;
    }
    const std::array paths{std::filesystem::path(cue)};
    auto disc = psx::LocateDisc(paths, "SLUS_004.22");
    CHECK(disc);
    if (!disc)
    {
        return;
    }
    const bool verified = psx::VerifyDisc(*disc, "SLUS-00422", "SLUS_004.22").ok;
    CHECK(verified);
    if (!verified)
    {
        return;
    }
    CheckCampText(*disc, "BIN/WORLD04/AREA191.EMI", kFirstDesertCamp, table);
    CheckCampText(*disc, "BIN/WORLD04/AREA192.EMI", kSecondDesertCamp, table);
}
