#include "game/party_lineup_sync.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

extern "C"
{
#include "game/character.h"
#include "game/state.h"

// area/map.h defines WorldMapPoint consumed while parsing engine data.h.
// NOLINTNEXTLINE(misc-include-cleaner)
#include "area/map.h"
#include "common/util.h"
#include "menu/save_data.h"
#include "slus/data.h"

#include <platform/native/types.h>
}

namespace bof3
{

namespace
{

constexpr u8 kBlankCharId = CHAR_ID_BLANK;
constexpr u8 kPartyMemberOccupied = PARTY_MEMBER_FLAG_OCCUPIED;

u8 ResolveRosterSlot(u8 cid) noexcept
{
    if (cid == kBlankCharId || cid >= CHAR_ID_SLOT_COUNT)
    {
        return GAME_NONE;
    }
    const u8 roster_slot = g_CharSlot[cid];
    return roster_slot < CHAR_INDEX_COUNT ? roster_slot : GAME_NONE;
}

void MarkJoinedIfValid(u8 cid) noexcept
{
    const u8 roster_slot = ResolveRosterSlot(cid);
    if (roster_slot < CHAR_INDEX_COUNT)
    {
        g_SaveData.characters[roster_slot].party_flags |= PARTY_FLAG_JOINED;
    }
}

void FlushLiveMembersToSave() noexcept
{
    for (int j = 0; j < PartyLineupSync::kSlotCount && std::cmp_less(j, g_Game.party_size); ++j)
    {
        const u8 prev_idx = g_Game.members[j].character_index;
        if (prev_idx < CHAR_INDEX_COUNT)
        {
            g_SaveData.characters[prev_idx] = g_Game.members[j].chr;
        }
    }
}

void PopulateMemberSlot(int slot, u8 cid, int& active_count) noexcept
{
    const u8 roster_slot = ResolveRosterSlot(cid);
    if (roster_slot < CHAR_INDEX_COUNT)
    {
        g_Game.members[slot].character_index = roster_slot;
        g_Game.members[slot].chr = g_SaveData.characters[roster_slot];
        g_Game.members[slot].chr.character_id = cid;
        g_Game.members[slot].header.flags = kPartyMemberOccupied;
        ++active_count;
        return;
    }
    g_Game.members[slot].character_index = GAME_NONE;
    g_Game.members[slot].chr.character_id = GAME_NONE;
    g_Game.members[slot].header.flags = 0U;
}

int RebuildSlotsFromOrders(const std::array<std::uint8_t, PartyLineupSync::kSlotCount>& field_order,
                           bool in_battle, bool ensure_joined) noexcept
{
    int active_count = 0;
    for (int i = 0; i < PartyLineupSync::kSlotCount; ++i)
    {
        const u8 cid = field_order[static_cast<std::size_t>(i)];
        if (ensure_joined)
        {
            MarkJoinedIfValid(cid);
        }
        if (in_battle)
        {
            active_count += ResolveRosterSlot(cid) < CHAR_INDEX_COUNT ? 1 : 0;
            continue;
        }
        PopulateMemberSlot(i, cid, active_count);
    }
    if (!in_battle)
    {
        g_Game.party_size = static_cast<u8>(std::max(1, active_count));
    }
    return std::max(1, active_count);
}

} // namespace

int PartyLineupSync::FlushAndRebuild(const std::array<std::uint8_t, kSlotCount>& field_order,
                                     const std::array<std::uint8_t, kSlotCount>& battle_order,
                                     bool in_battle, bool ensure_joined) noexcept
{
    if (!in_battle)
    {
        FlushLiveMembersToSave();
    }
    for (int i = 0; i < kSlotCount; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        g_SaveData.party.order[PARTY_ORDER_FIELD][i] = field_order[idx];
        g_SaveData.party.order[PARTY_ORDER_BATTLE][i] = battle_order[idx];
    }
    return RebuildSlotsFromOrders(field_order, in_battle, ensure_joined);
}

int PartyLineupSync::RebuildFromSaveParty(bool in_battle) noexcept
{
    std::array<std::uint8_t, kSlotCount> field_order{};
    for (int i = 0; i < kSlotCount; ++i)
    {
        field_order[static_cast<std::size_t>(i)] = g_SaveData.party.order[PARTY_ORDER_FIELD][i];
    }
    return RebuildSlotsFromOrders(field_order, in_battle, false);
}

void PartyLineupSync::SyncMemberPreservingId(int roster_index) noexcept
{
    if (roster_index < 0 || roster_index >= CHAR_INDEX_COUNT)
    {
        return;
    }
    const Character* src = &g_SaveData.characters[roster_index];
    for (int slot = 0; slot < kSlotCount; ++slot)
    {
        if (std::cmp_less(slot, g_Game.party_size) &&
            g_Game.members[slot].character_index == static_cast<u8>(roster_index))
        {
            const u8 live_id = g_Game.members[slot].chr.character_id;
            g_Game.members[slot].chr = *src;
            if (live_id != kBlankCharId && live_id < CHAR_ID_SLOT_COUNT &&
                g_CharSlot[live_id] == static_cast<u8>(roster_index))
            {
                g_Game.members[slot].chr.character_id = live_id;
            }
        }
    }
}

} // namespace bof3
