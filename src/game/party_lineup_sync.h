#pragma once

#include <array>
#include <cstdint>

namespace bof3
{

struct PartyLineupSync final
{
    static constexpr int kSlotCount = 3;

    // Flushes live g_Game.members into g_SaveData.characters (outside battle), updates both
    // field and battle party orders, and rebuilds active member slots with occupied flags and
    // preserved form-specific character_id values. Returns the number of active slots (>= 1).
    static int FlushAndRebuild(const std::array<std::uint8_t, kSlotCount>& field_order,
                               const std::array<std::uint8_t, kSlotCount>& battle_order,
                               bool in_battle, bool ensure_joined = false) noexcept;

    // Rebuilds g_Game.members from the current g_SaveData.party.order arrays without overwriting
    // live character stats first (used after restoring a full party snapshot).
    static int RebuildFromSaveParty(bool in_battle) noexcept;

    // Mirrors g_SaveData.characters[roster_index] into any matching active g_Game.members slot
    // while preserving the slot's form-specific character_id.
    static void SyncMemberPreservingId(int roster_index) noexcept;
};

} // namespace bof3
