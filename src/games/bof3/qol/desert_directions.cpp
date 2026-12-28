#include "games/bof3/qol/desert_directions.h"

#include "compat/psx/bus/address_space.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" std::uint16_t ObservedArea(void);

namespace bof3
{
namespace
{
constexpr std::uint16_t kFirstDesertCamp = 191U;
constexpr std::uint16_t kSecondDesertCamp = 192U;
constexpr std::uint32_t kAreaTextAddress = 0x80010000U;
constexpr std::size_t kNotebookSlot = 108U;
constexpr std::size_t kSlotEntryBytes = sizeof(std::uint16_t);
constexpr std::uint16_t kNotebookStart = 0x1792U;
constexpr std::uint16_t kNotebookEnd = 0x18C3U;
constexpr std::uint64_t kRetailNotebookHash = 0x8998681B21F91662ULL;
constexpr std::uint64_t kCorrectedNotebookHash = 0x01AED41C7A97F05AULL;
constexpr std::array<std::uint8_t, 4> kWest{'w', 'e', 's', 't'};
constexpr std::array<std::uint8_t, 4> kEast{'e', 'a', 's', 't'};
// The earlier west describes the star's bearing. Change only the two walking instructions.
constexpr std::array<std::size_t, 2> kWalkingDirectionOffsets{119U, 139U};
}

void ApplyDesertDirections(bool enabled) noexcept
{
    const auto area = ObservedArea();
    if (area != kFirstDesertCamp && area != kSecondDesertCamp)
    {
        return;
    }
    if (!psx::FitsSnapshotRegion(kAreaTextAddress, kNotebookEnd))
    {
        return;
    }
    auto* const table = psx::HostPointer(kAreaTextAddress);
    if (table == nullptr ||
        core::endian::ReadLe16(table + (kNotebookSlot * kSlotEntryBytes)) != kNotebookStart ||
        core::endian::ReadLe16(table + ((kNotebookSlot + 1U) * kSlotEntryBytes)) != kNotebookEnd)
    {
        return;
    }

    const std::span<std::uint8_t> message(table + kNotebookStart, kNotebookEnd - kNotebookStart);
    const auto& original = enabled ? kWest : kEast;
    if (!std::ranges::all_of(
            kWalkingDirectionOffsets, [&](std::size_t offset)
            { return std::equal(original.begin(), original.end(), message.data() + offset); }))
    {
        return;
    }
    if (core::hash::Fnv1a64(message) != (enabled ? kRetailNotebookHash : kCorrectedNotebookHash))
    {
        return;
    }
    const auto& replacement = enabled ? kEast : kWest;
    for (const auto offset : kWalkingDirectionOffsets)
    {
        std::ranges::copy(replacement, message.data() + offset);
    }
}
}
