#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace bof3
{

inline constexpr int kPartySlotCount = 3;
inline constexpr std::size_t kRetailPartyArchiveCount = 19U;
inline constexpr std::uint8_t kPartyMemberBlank = 0xFFU;

inline constexpr int kPartyChangeModeOff = 0;
inline constexpr int kPartyChangeModeJoined = 1;
inline constexpr int kPartyChangeModeAll = 2;

using PartyTriple = std::array<std::uint8_t, kPartySlotCount>;

struct ComposedPartyArchive
{
    bool active = false;
    PartyTriple requested{kPartyMemberBlank, kPartyMemberBlank, kPartyMemberBlank};
    int donor_slot = -1;
    bool exact_retail_match = false;
};

/// Sort non-blank party member IDs ascending while pushing blanks (0xFF) to the tail.
[[nodiscard]] PartyTriple SortPartyTriple(std::uint8_t a, std::uint8_t b, std::uint8_t c) noexcept;

/// Return the retail PL/PLP/BPLD/BPLU archive table entry (0..18).
[[nodiscard]] const PartyTriple& RetailPartyArchiveAt(std::size_t index) noexcept;

/// Return the exact retail archive index (0..18) for a triple, or -1 if no retail match exists.
[[nodiscard]] int FindExactRetailPartyArchive(std::uint8_t a, std::uint8_t b,
                                              std::uint8_t c) noexcept;

/// Find the best donor retail archive index (0..18) maximizing overlap with `(a, b, c)`,
/// preferring matches on the lead member `a`.
[[nodiscard]] int FindBestDonorPartyArchive(std::uint8_t a, std::uint8_t b,
                                            std::uint8_t c) noexcept;

/// Resolve a party archive slot for HOOK_PARTY_COMPOSE_ARCHIVE. Returns -1 when disabled or blank.
[[nodiscard]] ComposedPartyArchive ComposePartyArchive(int mode, std::uint8_t a, std::uint8_t b,
                                                       std::uint8_t c) noexcept;

/// Pure swap operation on a 3-slot field/battle order array, keeping arrays synchronized and
/// preventing duplicate entries (swapping positions if `char_id` is already active).
[[nodiscard]] bool ApplyPartyOrderSwap(PartyTriple& field_order, PartyTriple& battle_order,
                                       int slot, std::uint8_t char_id) noexcept;

/// Reset any cached composed party archive state.
void ResetPartySwapState() noexcept;

/// Return the most recently composed party archive descriptor.
[[nodiscard]] ComposedPartyArchive ActiveComposedPartyArchive() noexcept;

/// Handle HOOK_CAN_CHANGE_PARTY value filter.
[[nodiscard]] std::int64_t EvaluateCanChangePartyHook(int mode, std::int64_t retail_allowed,
                                                      int area_id) noexcept;

/// Handle HOOK_PARTY_COMPOSE_ARCHIVE value filter.
[[nodiscard]] std::int64_t EvaluatePartyComposeHook(int mode, std::uint8_t a, std::uint8_t b,
                                                    std::uint8_t c) noexcept;

} // namespace bof3
