#include "game/game.h"
#include "game/state.h"

#include "battle/records.h"
#include "feedback_queue.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "sys/sched.h" // NOLINT(misc-include-cleaner)

#include <cstdarg>
#include <cstdint>

namespace
{

constexpr int64_t kLowHpDivisor = 4;
constexpr int kPartyMemberCount = 3;
constexpr float kIncomingMinIntensity = 0.25F;
constexpr float kOutgoingDamageScale = 150.0F;
constexpr float kOutgoingMinIntensity = 0.30F;
constexpr float kEnemyHealIntensity = 0.8F;
constexpr float kTurnRegenHealIntensity = 0.6F;

enum BattleOutcome : std::uint8_t
{
    kBattleVictory = 1,
    kBattleDefeat = 2,
    kBattleEscape = 3,
};

int s_preemptive_emitted = 0;
int s_boss_roar_emitted = 0;
int s_last_level_char = -1;
int s_last_level_val = -1;

float ClampIntensity(float value, float min_val)
{
    if (value < min_val)
    {
        return min_val;
    }
    if (value > 1.0F)
    {
        return 1.0F;
    }
    return value;
}

void HandlePartyHit(int target, int64_t value, bool is_crit)
{
    const int old_hp = g_Game.members[target].chr.hp;
    if (value <= 0)
    {
        Bof3FeedbackPush(old_hp == 0 ? FB_CUE_REVIVE : FB_CUE_HEAL, FB_CAT_COMBAT, 1.0F);
        return;
    }

    const int max_hp = g_Game.members[target].chr.stats.max_hp;
    const float ratio = max_hp > 0 ? static_cast<float>(value) / static_cast<float>(max_hp) : 1.0F;
    Bof3FeedbackPush(is_crit ? FB_CUE_INCOMING_CRIT : FB_CUE_INCOMING_HIT, FB_CAT_COMBAT,
                     ClampIntensity(ratio, kIncomingMinIntensity));
    if (value >= old_hp)
    {
        Bof3FeedbackPush(FB_CUE_PARTY_KO, FB_CAT_COMBAT, 1.0F);
        return;
    }
    const int64_t remaining_hp = static_cast<int64_t>(old_hp) - value;
    if (remaining_hp > 0 && remaining_hp * kLowHpDivisor <= static_cast<int64_t>(max_hp))
    {
        Bof3FeedbackPush(FB_CUE_HEARTBEAT, FB_CAT_COMBAT, 1.0F);
    }
}

void HandleOtherHit(int64_t value, bool is_crit)
{
    if (value > 0)
    {
        const float intensity =
            ClampIntensity(static_cast<float>(value) / kOutgoingDamageScale, kOutgoingMinIntensity);
        Bof3FeedbackPush(is_crit ? FB_CUE_OUTGOING_CRIT : FB_CUE_OUTGOING_HIT, FB_CAT_COMBAT,
                         intensity);
        return;
    }
    Bof3FeedbackPush(FB_CUE_HEAL, FB_CAT_COMBAT, kEnemyHealIntensity);
}

void HandleHitHp(int64_t value, va_list context)
{
    const int target = va_arg(context, int);
    if (value == 0)
    {
        return;
    }
    const bool is_crit = (g_Battle.flags & BATTLE_STATE_CRITICAL) != 0;
    if (target >= 0 && target < kPartyMemberCount)
    {
        HandlePartyHit(target, value, is_crit);
        return;
    }
    HandleOtherHit(value, is_crit);
}

void HandleTurnRegen(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    if (slot < 0 || slot >= kPartyMemberCount)
    {
        return;
    }
    if (value > 0)
    {
        Bof3FeedbackPush(FB_CUE_POISON_TICK, FB_CAT_COMBAT, 1.0F);
    }
    else if (value < 0)
    {
        Bof3FeedbackPush(FB_CUE_HEAL, FB_CAT_COMBAT, kTurnRegenHealIntensity);
    }
}

void HandleLevelUp(va_list context)
{
    const int char_id = va_arg(context, int);
    const int level = va_arg(context, int);
    if (char_id == s_last_level_char && level == s_last_level_val)
    {
        return;
    }
    s_last_level_char = char_id;
    s_last_level_val = level;
    Bof3FeedbackPush(FB_CUE_LEVEL_UP, FB_CAT_COMBAT, 1.0F);
}

void EmitBossRoar()
{
    if (s_boss_roar_emitted != 0)
    {
        return;
    }
    s_boss_roar_emitted = 1;
    Bof3FeedbackPush(FB_CUE_BOSS_ROAR, FB_CAT_COMBAT, 1.0F);
}

void HandleAbilityUse(va_list context)
{
    const int caster = va_arg(context, int);
    if (caster == HOOK_USER_FIELD || g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    Bof3FeedbackPush(FB_CUE_SPELL_CAST, FB_CAT_COMBAT, 1.0F);
}

void HandleEscapeResult(va_list context)
{
    const int escaped = va_arg(context, int);
    Bof3FeedbackPush(escaped != 0 ? FB_CUE_ESCAPE_SUCCESS : FB_CUE_ESCAPE_FAIL, FB_CAT_COMBAT,
                     1.0F);
}

void HandleBattleEnd(va_list context)
{
    const int outcome = va_arg(context, int);
    switch (outcome)
    {
    case kBattleVictory:
        Bof3FeedbackPush(FB_CUE_VICTORY, FB_CAT_COMBAT, 1.0F);
        break;
    case kBattleDefeat:
        Bof3FeedbackPush(FB_CUE_DEFEAT, FB_CAT_COMBAT, 1.0F);
        break;
    case kBattleEscape:
        Bof3FeedbackPush(FB_CUE_ESCAPE_SUCCESS, FB_CAT_COMBAT, 1.0F);
        break;
    default:
        break;
    }
    Bof3FeedbackBattleReset();
}

} // namespace

void Bof3FeedbackBattleReset(void)
{
    s_preemptive_emitted = 0;
    s_boss_roar_emitted = 0;
    s_last_level_char = -1;
    s_last_level_val = -1;
}

void Bof3FeedbackBattleValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_HIT_HP:
        HandleHitHp(value, context);
        break;
    case HOOK_TURN_REGEN_HP:
    case HOOK_TURN_REGEN_AP:
        HandleTurnRegen(value, context);
        break;
    case HOOK_STATUS_HIT:
        if (value == 0)
        {
            Bof3FeedbackPush(FB_CUE_STATUS_INFLICT, FB_CAT_COMBAT, 1.0F);
        }
        break;
    case HOOK_STATUS_RECOVERY:
        if (value != 0)
        {
            Bof3FeedbackPush(FB_CUE_STATUS_RECOVER, FB_CAT_COMBAT, 1.0F);
        }
        break;
    case HOOK_PREEMPTIVE_TURN:
        if (value != 0 && s_preemptive_emitted == 0)
        {
            s_preemptive_emitted = 1;
            Bof3FeedbackPush(FB_CUE_PREEMPTIVE, FB_CAT_COMBAT, 1.0F);
        }
        break;
    case HOOK_LEVEL_UP:
        HandleLevelUp(context);
        break;
    default:
        break;
    }
}

void Bof3FeedbackBattleEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_BATTLE_BEFORE:
        Bof3FeedbackBattleReset();
        Bof3FeedbackPush(FB_CUE_ENCOUNTER, FB_CAT_FIELD, 1.0F);
        break;
    case HOOK_ENEMIES_READY:
    {
        const int encounter = va_arg(context, int);
        if (encounter != 0 || g_Battle.boss_flags != 0)
        {
            EmitBossRoar();
        }
        break;
    }
    case HOOK_BATTLE_START:
        Bof3FeedbackBattleReset();
        Bof3FeedbackPush(FB_CUE_BATTLE_START, FB_CAT_COMBAT, 1.0F);
        if (g_Battle.boss_flags != 0)
        {
            EmitBossRoar();
        }
        break;
    case HOOK_ABILITY_USE:
        HandleAbilityUse(context);
        break;
    case HOOK_FORM_CHANGE:
        Bof3FeedbackPush(FB_CUE_DRAGON_SHIFT, FB_CAT_COMBAT, 1.0F);
        break;
    case HOOK_ENEMY_DEFEATED:
        Bof3FeedbackPush(FB_CUE_ENEMY_DEFEAT, FB_CAT_COMBAT, 1.0F);
        break;
    case HOOK_ESCAPE_RESULT:
        HandleEscapeResult(context);
        break;
    case HOOK_BATTLE_END:
        HandleBattleEnd(context);
        break;
    default:
        break;
    }
}
