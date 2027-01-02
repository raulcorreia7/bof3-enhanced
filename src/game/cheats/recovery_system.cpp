#include "engine/scaling/formulas.h"
#include "rewards.h"
#include "rewards_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
extern "C"
{
#include "game/character.h"
#include "game/game.h"
#include "game/state.h"

#include "battle/records.h"
#include "slus/exports.h"

#include <platform/native/types.h>
}
#include "match/bss_aliases.h"
#include "menu/save_data.h"

namespace bof3
{

enum class PostBattleRecoveryState : uint8_t
{
    Idle = 0,
    PendingWriteBack,
    PendingFieldClear,
    Defeated,
    Completed,
};

static PostBattleRecoveryState s_recovery_state = PostBattleRecoveryState::Idle;
static uint8_t s_battle_ko_mask = 0U;
static std::array<u8, CHAR_INDEX_COUNT> s_battle_pre_ko_fatigue{};
static uint64_t s_hp_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint64_t s_ap_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static int s_field_regen_sign = 0;
static bool s_forced_auto_run = false;
static u8 s_saved_auto_run = 0U;

static void ClearBattleKoSnapshot() noexcept
{
    s_battle_ko_mask = 0U;
    s_battle_pre_ko_fatigue.fill(0U);
}

void ResetRecoveryRuntime() noexcept
{
    memset(s_hp_regen_acc, 0, sizeof(s_hp_regen_acc));
    memset(s_ap_regen_acc, 0, sizeof(s_ap_regen_acc));
    s_field_regen_sign = 0;
    s_recovery_state = PostBattleRecoveryState::Idle;
    ClearBattleKoSnapshot();
    s_forced_auto_run = false;
    s_saved_auto_run = 0U;
}

void HandleBattleStartRecovery() noexcept
{
    s_recovery_state = PostBattleRecoveryState::Idle;
    ClearBattleKoSnapshot();
}

void SyncAlwaysRunLatch(bool enable) noexcept
{
    if (enable)
    {
        if (!s_forced_auto_run)
        {
            s_saved_auto_run = g_SaveData.auto_run;
            s_forced_auto_run = true;
        }
        g_SaveData.auto_run = 1U;
    }
    else if (s_forced_auto_run)
    {
        g_SaveData.auto_run = s_saved_auto_run;
        s_forced_auto_run = false;
    }
}

static bool ShouldCleanseMode(int mode) noexcept
{
    return mode == kRecoveryModeCleanse || mode == kRecoveryModeReviveCleanse ||
           mode == kRecoveryModeFull;
}

static std::optional<unsigned> ResolveSavedCharacterIndex(u8 character_id) noexcept
{
    for (unsigned i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        const Character& saved = g_SaveData.characters[i];
        if (saved.character_id == character_id && saved.stats.max_hp > 0)
        {
            return i;
        }
    }
    return std::nullopt;
}

static std::optional<unsigned> ResolveSavedCharacterIndexForSlot(unsigned slot,
                                                                 const Character& member) noexcept
{
    const std::optional<unsigned> by_id = ResolveSavedCharacterIndex(member.character_id);
    if (slot < BATTLE_PARTY_CHARACTERS_COUNT)
    {
        const u8 char_idx = g_Game.members[slot].character_index;
        if (char_idx < CHAR_INDEX_COUNT && g_SaveData.characters[char_idx].stats.max_hp > 0)
        {
            const Character& by_idx = g_SaveData.characters[char_idx];
            if (by_idx.character_id == member.character_id || member.character_id == CHAR_ID_WHELP)
            {
                return static_cast<unsigned>(char_idx);
            }
            if (by_id.has_value())
            {
                return by_id;
            }
            return static_cast<unsigned>(char_idx);
        }
    }
    return by_id;
}

static Character* ResolveSavedCharacterForSlot(unsigned slot, const Character& member) noexcept
{
    const std::optional<unsigned> idx = ResolveSavedCharacterIndexForSlot(slot, member);
    return idx.has_value() ? &g_SaveData.characters[*idx] : nullptr;
}

static void ApplyCleanseToCharacter(Character* target, bool rebuild)
{
    target->status &= static_cast<u16>(~static_cast<u16>(kAllNegativeStatusMask));
    target->fatigue = 0U;
    if ((target->status & STATUS_KO) == 0U)
    {
        target->party_flags &= static_cast<u8>(~kPartyFlagKo);
    }
    if (rebuild && s_rebuild_stats_fn != nullptr)
    {
        s_rebuild_stats_fn(target);
    }
    if (target->hp > target->stats.max_hp / kLowHpDivisor)
    {
        target->status &= static_cast<u16>(~STATUS_LOW_HP);
    }
}

static void ApplyReviveToCharacter(Character* target, bool was_battle_ko, u8 pre_ko_fatigue,
                                   bool rebuild)
{
    const bool retail_ko_revived = target->hp == kReviveHp &&
                                   target->willpower <= kRetailKoWillpower &&
                                   target->stats.willpower > kRetailKoWillpower;
    const bool needs_revive = target->hp == 0U || (target->status & STATUS_KO) != 0U ||
                              (target->party_flags & kPartyFlagKo) != 0U || was_battle_ko ||
                              retail_ko_revived;
    if (!needs_revive)
    {
        return;
    }
    if (was_battle_ko && target->fatigue > pre_ko_fatigue)
    {
        target->fatigue = pre_ko_fatigue;
        if (rebuild && s_rebuild_stats_fn != nullptr)
        {
            s_rebuild_stats_fn(target);
        }
    }
    if (target->hp == 0U)
    {
        target->hp = kReviveHp;
    }
    target->status &= static_cast<u16>(~STATUS_KO);
    target->party_flags &= static_cast<u8>(~kPartyFlagKo);
    target->willpower = target->stats.willpower;
}

static void ApplyRecoveryToCharacter(Character* target, int mode, bool was_battle_ko,
                                     u8 pre_ko_fatigue, bool rebuild = true)
{
    if (target == nullptr)
    {
        return;
    }
    if (mode == kRecoveryModeFull)
    {
        target->fatigue = 0U;
        if (rebuild && s_rebuild_stats_fn != nullptr)
        {
            s_rebuild_stats_fn(target);
        }
        target->status = 0U;
        target->party_flags &= static_cast<u8>(~kPartyFlagKo);
        target->willpower = target->stats.willpower;
        target->hp = target->stats.max_hp;
        target->ap = target->stats.max_ap;
        return;
    }
    if (mode == kRecoveryModeCleanse)
    {
        ApplyCleanseToCharacter(target, rebuild);
        return;
    }
    if (mode == kRecoveryModeRevive)
    {
        ApplyReviveToCharacter(target, was_battle_ko, pre_ko_fatigue, rebuild);
        return;
    }
    if (mode == kRecoveryModeReviveCleanse)
    {
        ApplyCleanseToCharacter(target, rebuild);
        ApplyReviveToCharacter(target, was_battle_ko, pre_ko_fatigue, false);
    }
}

static void CaptureBattleKoSnapshot() noexcept
{
    ClearBattleKoSnapshot();
    const unsigned count = std::min<unsigned>(g_Battle.party_count, BATTLE_PARTY_CHARACTERS_COUNT);
    for (unsigned slot = 0; slot < count; ++slot)
    {
        const Character& chr = g_Game.members[slot].chr;
        if (chr.stats.max_hp == 0U)
        {
            continue;
        }
        const bool is_ko = chr.hp == 0U || (chr.status & STATUS_KO) != 0U ||
                           (chr.party_flags & kPartyFlagKo) != 0U;
        if (!is_ko)
        {
            continue;
        }
        const std::optional<unsigned> saved_idx = ResolveSavedCharacterIndexForSlot(slot, chr);
        if (saved_idx.has_value())
        {
            s_battle_ko_mask |= static_cast<uint8_t>(1U << *saved_idx);
            s_battle_pre_ko_fatigue[*saved_idx] = g_SaveData.characters[*saved_idx].fatigue;
        }
    }
}

static void ClearFieldUnionStatusFlags() noexcept
{
    for (PartyMember& pm : g_Game.members)
    {
        pm.u.field.flags = 0U;
        pm.u.field.countdown = 0U;
    }
}

static void ClearBattlePartyStatusVisuals(unsigned slot, bool clear_status_visuals) noexcept
{
    if (!clear_status_visuals || slot >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return;
    }
    PartyMember& pm = g_Game.members[slot];
    pm.status_counter = 0U;
    pm.palette_fade = 0U;
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        pm.u.field.flags = 0U;
        pm.u.field.countdown = 0U;
    }
}

static void RecoverActiveMember(unsigned slot, Character& member, int mode,
                                std::array<bool, CHAR_INDEX_COUNT>& recovered_saved)
{
    if (member.stats.max_hp == 0)
    {
        return;
    }
    const std::optional<unsigned> saved_idx = ResolveSavedCharacterIndexForSlot(slot, member);
    const bool was_battle_ko =
        saved_idx.has_value() && (s_battle_ko_mask & static_cast<uint8_t>(1U << *saved_idx)) != 0U;
    const u8 pre_ko_fatigue = saved_idx.has_value() ? s_battle_pre_ko_fatigue[*saved_idx] : 0U;
    if (saved_idx.has_value())
    {
        Character* saved = &g_SaveData.characters[*saved_idx];
        recovered_saved[*saved_idx] = true;
        ApplyRecoveryToCharacter(saved, mode, was_battle_ko, pre_ko_fatigue, true);
        member.hp = saved->hp;
        member.ap = saved->ap;
        member.willpower = saved->willpower;
        member.status = saved->status;
        member.fatigue = saved->fatigue;
        member.party_flags = saved->party_flags;
        member.stats = saved->stats;
        const bool clear_visuals =
            ShouldCleanseMode(mode) || (saved->status & kAllNegativeStatusMask) == 0U;
        ClearBattlePartyStatusVisuals(slot, clear_visuals);
        return;
    }
    ApplyRecoveryToCharacter(&member, mode, was_battle_ko, pre_ko_fatigue, true);
    const bool clear_visuals =
        ShouldCleanseMode(mode) || (member.status & kAllNegativeStatusMask) == 0U;
    ClearBattlePartyStatusVisuals(slot, clear_visuals);
}

static void ApplyPostBattleRecovery()
{
    const int mode = s_options.second_wind ? kRecoveryModeFull : s_options.post_battle_recovery;
    if (mode <= kRecoveryModeOff)
    {
        ClearBattleKoSnapshot();
        return;
    }
    std::array<bool, CHAR_INDEX_COUNT> recovered_saved{};
    const unsigned active_count = std::min<unsigned>(
        std::max<unsigned>(g_Battle.party_count, g_Game.party_size), BATTLE_PARTY_CHARACTERS_COUNT);
    for (unsigned i = 0; i < active_count; ++i)
    {
        RecoverActiveMember(i, g_Game.members[i].chr, mode, recovered_saved);
    }
    for (unsigned idx = 0; idx < CHAR_INDEX_COUNT; ++idx)
    {
        Character& saved = g_SaveData.characters[idx];
        if (recovered_saved[idx] ||
            (saved.party_flags & (PARTY_FLAG_JOINED | kPartyFlagActive)) == 0U ||
            saved.stats.max_hp == 0U)
        {
            continue;
        }
        const bool was_ko = (s_battle_ko_mask & static_cast<uint8_t>(1U << idx)) != 0U;
        ApplyRecoveryToCharacter(&saved, mode, was_ko, s_battle_pre_ko_fatigue[idx], true);
        recovered_saved[idx] = true;
    }
    ClearBattleKoSnapshot();
    s_recovery_state = (g_GameMode == GAME_MODE_BATTLE && ShouldCleanseMode(mode))
                           ? PostBattleRecoveryState::PendingFieldClear
                           : PostBattleRecoveryState::Completed;
}

static bool IsBattleDefeatOutcome() noexcept
{
    if (s_recovery_state == PostBattleRecoveryState::Defeated ||
        (g_Battle.outcome.result & BATTLE_RESULT_DEFEAT) != 0U)
    {
        return true;
    }
    if (s_recovery_state == PostBattleRecoveryState::PendingWriteBack)
    {
        return false;
    }
    const unsigned count = std::min<unsigned>(g_Battle.party_count, BATTLE_PARTY_CHARACTERS_COUNT);
    if (count == 0U)
    {
        return false;
    }
    bool saw_active = false;
    for (unsigned slot = 0U; slot < count; ++slot)
    {
        const Character& chr = g_Game.members[slot].chr;
        if (chr.stats.max_hp == 0U)
        {
            continue;
        }
        saw_active = true;
        const bool dragon_active =
            (g_Game.members[slot].u.turn.action_flags.value & BATTLER_ACTION_DRAGON_FORM) != 0U;
        if (dragon_active || (chr.hp > 0U && (chr.status & STATUS_KO) == 0U))
        {
            return false;
        }
    }
    return saw_active;
}

void MaybeFlushPendingPostBattleRecovery()
{
    if (g_GameMode != GAME_MODE_FIELD)
    {
        return;
    }
    if (s_recovery_state == PostBattleRecoveryState::PendingWriteBack)
    {
        if (!IsBattleDefeatOutcome())
        {
            ApplyPostBattleRecovery();
            ClearFieldUnionStatusFlags();
            s_recovery_state = PostBattleRecoveryState::Completed;
        }
        else
        {
            s_recovery_state = PostBattleRecoveryState::Idle;
        }
        return;
    }
    if (s_recovery_state == PostBattleRecoveryState::PendingFieldClear)
    {
        ClearFieldUnionStatusFlags();
        s_recovery_state = PostBattleRecoveryState::Completed;
    }
}

static bool IsCharacterInBattle(u8 character_id)
{
    for (unsigned slot = 0; slot < g_Battle.party_count && slot < BATTLE_PARTY_CHARACTERS_COUNT;
         ++slot)
    {
        if (g_Game.members[slot].chr.character_id == character_id)
        {
            return true;
        }
    }
    return false;
}

static int64_t ComputeBenchExpGain(int64_t last_exp, int32_t bench_pct) noexcept
{
    if (bench_pct <= 0 || last_exp <= 0)
    {
        return 0;
    }
    if (last_exp > std::numeric_limits<int64_t>::max() / bench_pct)
    {
        return sc::kSafeRewardCeiling;
    }
    return (last_exp * bench_pct) / sc::kPercent;
}

static void ApplyBenchExpShare()
{
    const int64_t gain = ComputeBenchExpGain(s_last_battle_exp, s_options.bench_exp_percent);
    if (gain <= 0)
    {
        return;
    }
    for (unsigned i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* saved = &g_SaveData.characters[i];
        if (saved->level == 0 || saved->stats.max_hp == 0 || saved->name[0] == 0 ||
            Rewards_LevelLocked(static_cast<int>(i)) || IsCharacterInBattle(saved->character_id))
        {
            continue;
        }
        if (static_cast<int64_t>(saved->exp) + gain >= sc::kSafeRewardCeiling)
        {
            saved->exp = static_cast<u32>(sc::kSafeRewardCeiling);
        }
        else
        {
            saved->exp += static_cast<u32>(gain);
        }
        if (s_options.max_level > sc::kMaxLevelRetail && s_extended_level_up_fn != nullptr)
        {
            s_extended_level_up_fn(static_cast<int>(i), s_options.max_level,
                                   s_options.scaling_curve);
        }
        else if (s_level_up_fn != nullptr)
        {
            s_level_up_fn(static_cast<int>(i));
        }
    }
}

static void StepFieldPool(u16& value, u16 max_val, uint64_t& acc, uint64_t base_rate,
                          uint64_t base_flat, uint64_t mag, bool healing, uint64_t drain_floor)
{
    const uint64_t base_fp = (static_cast<uint64_t>(max_val) * base_rate) + base_flat;
    const uint64_t step_fp = (mag > 0U && base_fp > std::numeric_limits<uint64_t>::max() / mag)
                                 ? (std::numeric_limits<uint64_t>::max() / sc::kPercent)
                                 : ((base_fp * mag) / sc::kPercent);
    const uint64_t delta = sc::StepFixedPointPool(acc, step_fp, sc::kFixedPointScale, value,
                                                  max_val, healing, drain_floor);
    if (delta > 0U)
    {
        value = static_cast<u16>(healing ? (value + delta) : (value - delta));
    }
}

static void StepFieldRegenMember(unsigned slot, uint64_t mag, bool healing)
{
    Character* member = &g_Game.members[slot].chr;
    Character* saved = ResolveSavedCharacterForSlot(slot, *member);
    Character* source = saved != nullptr ? saved : member;
    if (source->hp == 0 || source->stats.max_hp == 0 || (source->status & STATUS_KO) != 0U)
    {
        s_hp_regen_acc[slot] = 0U;
        s_ap_regen_acc[slot] = 0U;
        if (saved != nullptr)
        {
            member->hp = saved->hp;
            member->ap = saved->ap;
            member->status = saved->status;
            member->stats = saved->stats;
        }
        return;
    }
    StepFieldPool(source->hp, source->stats.max_hp, s_hp_regen_acc[slot], kFieldRegenBaseHpRate,
                  kFieldRegenBaseHpFlat, mag, healing, 1U);
    StepFieldPool(source->ap, source->stats.max_ap, s_ap_regen_acc[slot], kFieldRegenBaseApRate,
                  kFieldRegenBaseApFlat, mag, healing, 0U);
    const bool clear_low_hp = source->hp > source->stats.max_hp / kLowHpDivisor;
    if (clear_low_hp)
    {
        source->status &= static_cast<u16>(~STATUS_LOW_HP);
    }
    if (saved != nullptr)
    {
        member->hp = saved->hp;
        member->ap = saved->ap;
        member->status = saved->status;
        member->stats = saved->stats;
    }
}

void ApplyFieldStepRegen()
{
    const int32_t effective_pct = sc::EffectiveFieldRegenPercent(
        s_options.field_step_regen, s_options.field_step_regen_percent);
    if (effective_pct == 0)
    {
        return;
    }
    const bool healing = effective_pct > 0;
    const int sign = healing ? 1 : -1;
    if (sign != s_field_regen_sign)
    {
        memset(s_hp_regen_acc, 0, sizeof(s_hp_regen_acc));
        memset(s_ap_regen_acc, 0, sizeof(s_ap_regen_acc));
        s_field_regen_sign = sign;
    }
    const auto mag = static_cast<uint64_t>(std::abs(static_cast<int64_t>(effective_pct)));
    for (unsigned i = 0; i < g_Game.party_size && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        StepFieldRegenMember(i, mag, healing);
    }
}

void HandleBattleEndRecovery(int result)
{
    switch (result)
    {
    case kBattleVictory:
    case kBattleEndToArea:
        if (s_recovery_state == PostBattleRecoveryState::Defeated ||
            (g_Battle.outcome.result & BATTLE_RESULT_DEFEAT) != 0U)
        {
            ClearBattleKoSnapshot();
            s_recovery_state = PostBattleRecoveryState::Defeated;
            return;
        }
        if (result == kBattleVictory)
        {
            ApplyBenchExpShare();
        }
        CaptureBattleKoSnapshot();
        s_recovery_state = PostBattleRecoveryState::PendingWriteBack;
        break;
    case kBattleDefeat:
        ClearBattleKoSnapshot();
        s_recovery_state = PostBattleRecoveryState::Defeated;
        break;
    case kBattleWriteBackComplete:
        if (!IsBattleDefeatOutcome())
        {
            ApplyPostBattleRecovery();
        }
        else
        {
            ClearBattleKoSnapshot();
            s_recovery_state = PostBattleRecoveryState::Idle;
        }
        break;
    default:
        break;
    }
}

} // namespace bof3
