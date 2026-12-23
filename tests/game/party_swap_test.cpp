#include "game/qol/party_swap.h"

#include <cstdint>
#include <doctest.h>

TEST_CASE("party_swap: retail archive matching and sorting")
{
    const bof3::PartyTriple sorted = bof3::SortPartyTriple(7U, 2U, 4U);
    CHECK(sorted[0] == 2U);
    CHECK(sorted[1] == 4U);
    CHECK(sorted[2] == 7U);

    // Exact match regardless of slot order.
    CHECK(bof3::FindExactRetailPartyArchive(7U, 4U, 2U) == 7);
    CHECK(bof3::FindExactRetailPartyArchive(0U, 1U, 2U) == 0);
    CHECK(bof3::FindExactRetailPartyArchive(6U, 7U, 8U) == 18);

    // Non-retail combination (Ryu young + Garr + Nina adult) has no exact retail match.
    CHECK(bof3::FindExactRetailPartyArchive(0U, 2U, 8U) == -1);
}

TEST_CASE("party_swap: donor composition respects mode and overlaps")
{
    bof3::ResetPartySwapState();
    CHECK(bof3::EvaluateCanChangePartyHook(bof3::kPartyChangeModeOff, 0, 12) == 0);
    CHECK(bof3::EvaluateCanChangePartyHook(bof3::kPartyChangeModeOff, 1, 12) == 1);
    CHECK(bof3::EvaluateCanChangePartyHook(bof3::kPartyChangeModeJoined, 0, 12) == 1);
    CHECK(bof3::EvaluateCanChangePartyHook(bof3::kPartyChangeModeAll, 0, 12) == 1);

    // Disabled mode refuses composition.
    CHECK(bof3::EvaluatePartyComposeHook(bof3::kPartyChangeModeOff, 0U, 2U, 8U) == -1);
    CHECK(!bof3::ActiveComposedPartyArchive().active);

    // Enabled mode finds best donor for non-retail triple {0, 2, 8}.
    const std::int64_t donor =
        bof3::EvaluatePartyComposeHook(bof3::kPartyChangeModeJoined, 0U, 2U, 8U);
    CHECK(donor >= 0);
    CHECK(donor < static_cast<std::int64_t>(bof3::kRetailPartyArchiveCount));
    const bof3::ComposedPartyArchive active = bof3::ActiveComposedPartyArchive();
    CHECK(active.active);
    CHECK(!active.exact_retail_match);
    CHECK(active.donor_slot == static_cast<int>(donor));

    // Exact retail triple returns exact match.
    const bof3::ComposedPartyArchive exact =
        bof3::ComposePartyArchive(bof3::kPartyChangeModeAll, 5U, 6U, 7U);
    CHECK(exact.active);
    CHECK(exact.exact_retail_match);
    CHECK(exact.donor_slot == 16);

    bof3::ResetPartySwapState();
    CHECK(!bof3::ActiveComposedPartyArchive().active);
}

TEST_CASE("party_swap: ApplyPartyOrderSwap keeps field and battle order synced")
{
    bof3::PartyTriple field{7U, 4U, 2U};
    bof3::PartyTriple battle{7U, 4U, 2U};

    // Swapping an already-active member swaps the two slots without duplicates.
    CHECK(bof3::ApplyPartyOrderSwap(field, battle, 0, 4U));
    CHECK(field == bof3::PartyTriple{4U, 7U, 2U});
    CHECK(battle == field);

    // Swapping in a reserve member replaces only that slot.
    CHECK(bof3::ApplyPartyOrderSwap(field, battle, 2, 6U));
    CHECK(field == bof3::PartyTriple{4U, 7U, 6U});
    CHECK(battle == field);

    // Invalid slot rejected.
    CHECK(!bof3::ApplyPartyOrderSwap(field, battle, -1, 5U));
    CHECK(!bof3::ApplyPartyOrderSwap(field, battle, 3, 5U));
    CHECK(field == bof3::PartyTriple{4U, 7U, 6U});
}

TEST_CASE("party_swap: blank triples stay inactive and donor index stays in retail bounds")
{
    bof3::ResetPartySwapState();
    CHECK(bof3::EvaluatePartyComposeHook(bof3::kPartyChangeModeAll, bof3::kPartyMemberBlank,
                                         bof3::kPartyMemberBlank, bof3::kPartyMemberBlank) == -1);
    CHECK(!bof3::ActiveComposedPartyArchive().active);

    const std::int64_t donor =
        bof3::EvaluatePartyComposeHook(bof3::kPartyChangeModeAll, 10U, 9U, 0U);
    CHECK(donor >= 0);
    CHECK(donor < static_cast<std::int64_t>(bof3::kRetailPartyArchiveCount));
    CHECK(bof3::ActiveComposedPartyArchive().active);
    CHECK(!bof3::ActiveComposedPartyArchive().exact_retail_match);

    bof3::ResetPartySwapState();
    CHECK(!bof3::ActiveComposedPartyArchive().active);
}
