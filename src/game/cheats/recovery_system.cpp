#include "rewards_internal.h"

enum class PostBattleRecoveryPhase : uint8_t
{
    Idle = 0,
    PendingWriteBack = 1,
    Completed = 2,
};

static PostBattleRecoveryPhase s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
static bool s_battle_defeated = false;
static bool s_pending_field_flag_clear = false;
static uint64_t s_hp_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint64_t s_ap_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static int s_field_regen_sign = 0;
static bool s_forced_auto_run = false;
static u8 s_saved_auto_run = 0U;

void ResetRecoveryRuntime() noexcept
{
    memset(s_hp_regen_acc, 0, sizeof(s_hp_regen_acc));
    memset(s_ap_regen_acc, 0, sizeof(s_ap_regen_acc));
    s_field_regen_sign = 0;
    s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
    s_battle_defeated = false;
    s_pending_field_flag_clear = false;
    s_forced_auto_run = false;
    s_saved_auto_run = 0U;
}

void HandleBattleStartRecovery() noexcept
{
    s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
    s_battle_defeated = false;
    s_pending_field_flag_clear = false;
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

static Character* FindSavedCharacter(u8 character_id)
{
    unsigned i;
    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* saved = &g_SaveData.characters[i];
        if (saved->character_id == character_id && saved->stats.max_hp > 0)
        {
            return saved;
        }
    }
    return nullptr;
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

static void ApplyRecoveryToCharacter(Character* target, int mode, bool rebuild = true)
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
    ApplyCleanseToCharacter(target, rebuild);
    if (mode == kRecoveryModeRevive && (target->hp == 0U || (target->status & STATUS_KO) != 0U))
    {
        target->hp = 1U;
        target->status &= static_cast<u16>(~STATUS_KO);
        target->party_flags &= static_cast<u8>(~kPartyFlagKo);
        target->willpower = target->stats.willpower;
    }
}

struct RecoveredIdSet
{
    std::array<u8, CHAR_INDEX_COUNT> ids{};
    size_t count = 0U;

    bool MarkSeen(u8 char_id) noexcept
    {
        for (size_t k = 0U; k < count; ++k)
        {
            if (ids[k] == char_id)
            {
                return true;
            }
        }
        if (count < ids.size())
        {
            ids[count++] = char_id;
        }
        return false;
    }
};

static Character* ResolveSavedCharacterForSlot(unsigned slot, const Character& member) noexcept
{
    Character* by_id = FindSavedCharacter(member.character_id);
    if (slot < BATTLE_PARTY_CHARACTERS_COUNT)
    {
        const u8 char_idx = g_Game.members[slot].character_index;
        if (char_idx < CHAR_INDEX_COUNT && g_SaveData.characters[char_idx].stats.max_hp > 0)
        {
            Character* by_idx = &g_SaveData.characters[char_idx];
            if (by_idx->character_id == member.character_id || member.character_id == CHAR_ID_WHELP)
            {
                return by_idx;
            }
            if (by_id != nullptr)
            {
                return by_id;
            }
            return by_idx;
        }
    }
    return by_id;
}

static void ClearFieldUnionStatusFlags() noexcept
{
    for (PartyMember& pm : g_Game.members)
    {
        pm.u.field.flags = 0U;
        pm.u.field.countdown = 0U;
    }
}

static void ClearBattlePartyStatusVisuals(unsigned slot) noexcept
{
    if (slot >= BATTLE_PARTY_CHARACTERS_COUNT)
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

static void RecoverActiveMember(unsigned slot, Character& member, int mode, RecoveredIdSet& seen)
{
    if (member.stats.max_hp == 0)
    {
        return;
    }
    (void)seen.MarkSeen(member.character_id);
    ApplyRecoveryToCharacter(&member, mode, true);
    ClearBattlePartyStatusVisuals(slot);
    if (Character* saved = ResolveSavedCharacterForSlot(slot, member); saved != nullptr)
    {
        (void)seen.MarkSeen(saved->character_id);
        ApplyRecoveryToCharacter(saved, mode, false);
        saved->stats = member.stats;
    }
}

static void ApplyPostBattleRecovery()
{
    const int mode = s_options.second_wind ? kRecoveryModeFull : s_options.post_battle_recovery;
    if (mode <= 0)
    {
        return;
    }
    RecoveredIdSet seen{};
    const unsigned count = g_Battle.party_count > 0 ? g_Battle.party_count : g_Game.party_size;
    for (unsigned i = 0; i < count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        RecoverActiveMember(i, g_Game.members[i].chr, mode, seen);
    }
    for (Character& saved : g_SaveData.characters)
    {
        if ((saved.party_flags & PARTY_FLAG_JOINED) != 0U && saved.stats.max_hp != 0 &&
            !seen.MarkSeen(saved.character_id))
        {
            ApplyRecoveryToCharacter(&saved, mode, true);
        }
    }
    s_pending_field_flag_clear = (g_GameMode == GAME_MODE_BATTLE);
}

static bool IsBattleDefeatOutcome() noexcept
{
    return s_battle_defeated || (g_Battle.outcome.result & BATTLE_RESULT_DEFEAT) != 0U;
}

void MaybeFlushPendingPostBattleRecovery()
{
    if (g_GameMode != GAME_MODE_FIELD)
    {
        return;
    }
    if (s_post_battle_recovery_phase == PostBattleRecoveryPhase::PendingWriteBack)
    {
        if (!IsBattleDefeatOutcome())
        {
            ApplyPostBattleRecovery();
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Completed;
        }
        else
        {
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
        }
    }
    if (s_pending_field_flag_clear)
    {
        ClearFieldUnionStatusFlags();
        s_pending_field_flag_clear = false;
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
        if (s_level_up_fn != nullptr)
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
    if (member->hp == 0 || member->stats.max_hp == 0 || (member->status & STATUS_KO) != 0U)
    {
        s_hp_regen_acc[slot] = 0U;
        s_ap_regen_acc[slot] = 0U;
        return;
    }
    StepFieldPool(member->hp, member->stats.max_hp, s_hp_regen_acc[slot], kFieldRegenBaseHpRate,
                  kFieldRegenBaseHpFlat, mag, healing, 1U);
    StepFieldPool(member->ap, member->stats.max_ap, s_ap_regen_acc[slot], kFieldRegenBaseApRate,
                  kFieldRegenBaseApFlat, mag, healing, 0U);
    const bool clear_low_hp = member->hp > member->stats.max_hp / kLowHpDivisor;
    if (clear_low_hp)
    {
        member->status &= static_cast<u16>(~STATUS_LOW_HP);
    }
    if (Character* saved = ResolveSavedCharacterForSlot(slot, *member); saved != nullptr)
    {
        saved->hp = member->hp;
        saved->ap = member->ap;
        if (clear_low_hp)
        {
            saved->status &= static_cast<u16>(~STATUS_LOW_HP);
        }
    }
}

void ApplyFieldStepRegen()
{
    SyncAlwaysRunLatch(s_options.always_run != 0U);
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
    if (result == kBattleVictory)
    {
        ApplyBenchExpShare();
        s_post_battle_recovery_phase = PostBattleRecoveryPhase::PendingWriteBack;
    }
    else if (result == kBattleDefeat)
    {
        s_battle_defeated = true;
        s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
    }
    else if (result == kBattleEndToArea)
    {
        s_post_battle_recovery_phase = PostBattleRecoveryPhase::PendingWriteBack;
    }
    else if (result == kBattleWriteBackComplete)
    {
        if (!IsBattleDefeatOutcome())
        {
            ApplyPostBattleRecovery();
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Completed;
        }
        else
        {
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
        }
    }
}
