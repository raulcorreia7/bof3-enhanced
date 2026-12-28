#include "party_swap.h"

#include "game/character.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace bof3
{
namespace
{

// Exact copy of retail g_PartyArchiveMembers[0..18] (PL000..PL018 / PLP / BPLD / BPLU).
// Used for donor retail archive selection; runtime section splicing is deferred.
constexpr std::array<PartyTriple, kRetailPartyArchiveCount> kRetailPartyArchives = {{
    {CHAR_ID_RYU_YOUNG, CHAR_ID_NINA_YOUNG, CHAR_ID_GARR},
    {CHAR_ID_RYU_YOUNG, CHAR_ID_NINA_YOUNG, CHAR_ID_MOMO},
    {CHAR_ID_RYU_YOUNG, CHAR_ID_NINA_YOUNG, CHAR_ID_PECO},
    {CHAR_ID_RYU_YOUNG, CHAR_ID_GARR, CHAR_ID_MOMO},
    {CHAR_ID_RYU_YOUNG, CHAR_ID_GARR, CHAR_ID_PECO},
    {CHAR_ID_RYU_YOUNG, CHAR_ID_TEEPO, CHAR_ID_REI},
    {CHAR_ID_RYU_YOUNG, CHAR_ID_MOMO, CHAR_ID_PECO},
    {CHAR_ID_GARR, CHAR_ID_REI, CHAR_ID_RYU_ADULT},
    {CHAR_ID_GARR, CHAR_ID_MOMO, CHAR_ID_RYU_ADULT},
    {CHAR_ID_GARR, CHAR_ID_PECO, CHAR_ID_RYU_ADULT},
    {CHAR_ID_GARR, CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT},
    {CHAR_ID_GARR, CHAR_ID_RYU_ADULT, CHAR_ID_WHELP},
    {CHAR_ID_TEEPO, CHAR_ID_REI, CHAR_ID_RYU_PAJAMAS},
    {CHAR_ID_REI, CHAR_ID_MOMO, CHAR_ID_RYU_ADULT},
    {CHAR_ID_REI, CHAR_ID_PECO, CHAR_ID_RYU_ADULT},
    {CHAR_ID_REI, CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT},
    {CHAR_ID_MOMO, CHAR_ID_PECO, CHAR_ID_RYU_ADULT},
    {CHAR_ID_MOMO, CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT},
    {CHAR_ID_PECO, CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT},
}};

ComposedPartyArchive s_active_composed{};

[[nodiscard]] bool TripleContains(const PartyTriple& triple, std::uint8_t member) noexcept
{
    return member != kPartyMemberBlank && std::ranges::find(triple, member) != triple.end();
}

[[nodiscard]] int ScoreDonorArchive(const PartyTriple& candidate, const PartyTriple& req,
                                    std::uint8_t lead) noexcept
{
    int overlap = 0;
    for (const std::uint8_t member : req)
    {
        if (TripleContains(candidate, member))
        {
            ++overlap;
        }
    }
    const int lead_bonus = TripleContains(candidate, lead) ? 1 : 0;
    return (overlap * 2) + lead_bonus;
}

} // namespace

PartyTriple SortPartyTriple(std::uint8_t a, std::uint8_t b, std::uint8_t c) noexcept
{
    PartyTriple out{a, b, c};
    std::ranges::sort(out);
    return out;
}

const PartyTriple& RetailPartyArchiveAt(std::size_t index) noexcept
{
    const std::size_t clamped = std::min(index, kRetailPartyArchiveCount - 1U);
    return kRetailPartyArchives[clamped];
}

int FindExactRetailPartyArchive(std::uint8_t a, std::uint8_t b, std::uint8_t c) noexcept
{
    const PartyTriple req = SortPartyTriple(a, b, c);
    for (std::size_t i = 0U; i < kRetailPartyArchives.size(); ++i)
    {
        const PartyTriple sorted = kRetailPartyArchives[i];
        int match_count = 0;
        int req_count = 0;
        for (const std::uint8_t m : req)
        {
            if (m == kPartyMemberBlank)
            {
                continue;
            }
            ++req_count;
            if (TripleContains(sorted, m))
            {
                ++match_count;
            }
        }
        if (req_count > 0 && match_count == req_count)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int FindBestDonorPartyArchive(std::uint8_t a, std::uint8_t b, std::uint8_t c) noexcept
{
    const PartyTriple req = SortPartyTriple(a, b, c);
    if (req[0] == kPartyMemberBlank)
    {
        return -1;
    }
    int best_slot = 0;
    int best_score = -1;
    for (std::size_t i = 0U; i < kRetailPartyArchives.size(); ++i)
    {
        const int score = ScoreDonorArchive(kRetailPartyArchives[i], req, a);
        if (score > best_score)
        {
            best_score = score;
            best_slot = static_cast<int>(i);
        }
    }
    return best_slot;
}

ComposedPartyArchive ComposePartyArchive(int mode, std::uint8_t a, std::uint8_t b,
                                         std::uint8_t c) noexcept
{
    if (mode <= kPartyChangeModeOff)
    {
        return {};
    }
    const PartyTriple sorted = SortPartyTriple(a, b, c);
    if (sorted[0] == kPartyMemberBlank)
    {
        return {};
    }
    const int exact = FindExactRetailPartyArchive(a, b, c);
    if (exact >= 0)
    {
        return ComposedPartyArchive{
            .active = true,
            .requested = sorted,
            .donor_slot = exact,
            .exact_retail_match = true,
        };
    }
    const int donor = FindBestDonorPartyArchive(a, b, c);
    if (donor < 0)
    {
        return {};
    }
    return ComposedPartyArchive{
        .active = true,
        .requested = sorted,
        .donor_slot = donor,
        .exact_retail_match = false,
    };
}

std::uint8_t CharacterIdToRosterSlot(std::uint8_t char_id) noexcept
{
    switch (char_id)
    {
    case CHAR_ID_RYU_YOUNG:
    case CHAR_ID_RYU_ADULT:
    case CHAR_ID_RYU_PAJAMAS:
        return 0U;
    case CHAR_ID_NINA_YOUNG:
    case CHAR_ID_NINA_ADULT:
        return 1U;
    case CHAR_ID_GARR:
        return 2U;
    case CHAR_ID_TEEPO:
        return 3U;
    case CHAR_ID_REI:
        return 4U;
    case CHAR_ID_MOMO:
        return 5U;
    case CHAR_ID_PECO:
        return 6U;
    case CHAR_ID_WHELP:
        return 7U;
    default:
        return kPartyMemberBlank;
    }
}

bool ApplyPartyOrderSwap(PartyTriple& field_order, PartyTriple& battle_order, int slot,
                         std::uint8_t char_id) noexcept
{
    if (slot < 0 || slot >= kPartySlotCount)
    {
        return false;
    }
    const auto idx = static_cast<std::size_t>(slot);
    if (char_id == kPartyMemberBlank)
    {
        if (idx == 0U)
        {
            return false;
        }
        field_order[idx] = kPartyMemberBlank;
        battle_order = field_order;
        return true;
    }
    const std::uint8_t target_roster = CharacterIdToRosterSlot(char_id);
    if (target_roster == kPartyMemberBlank)
    {
        return false;
    }
    for (std::size_t other = 0U; other < field_order.size(); ++other)
    {
        if (other != idx && CharacterIdToRosterSlot(field_order[other]) == target_roster)
        {
            if (other == 0U && field_order[idx] == kPartyMemberBlank)
            {
                const std::size_t remaining = 3U - idx;
                if (field_order[remaining] == kPartyMemberBlank)
                {
                    return false;
                }
                field_order[0] = field_order[remaining];
                field_order[remaining] = kPartyMemberBlank;
                field_order[idx] = char_id;
                battle_order = field_order;
                return true;
            }
            field_order[other] = field_order[idx];
            field_order[idx] = char_id;
            battle_order = field_order;
            return true;
        }
    }
    field_order[idx] = char_id;
    battle_order = field_order;
    return true;
}

void ResetPartySwapState() noexcept
{
    s_active_composed = {};
}

ComposedPartyArchive ActiveComposedPartyArchive() noexcept
{
    return s_active_composed;
}

std::int64_t EvaluateCanChangePartyHook(int mode, std::int64_t retail_allowed, int area_id) noexcept
{
    (void)area_id;
    if (mode > kPartyChangeModeOff)
    {
        return 1;
    }
    return retail_allowed;
}

std::int64_t EvaluatePartyComposeHook(int mode, std::uint8_t a, std::uint8_t b,
                                      std::uint8_t c) noexcept
{
    const ComposedPartyArchive composed = ComposePartyArchive(mode, a, b, c);
    if (!composed.active)
    {
        return -1;
    }
    s_active_composed = composed;
    return static_cast<std::int64_t>(composed.donor_slot);
}

} // namespace bof3
