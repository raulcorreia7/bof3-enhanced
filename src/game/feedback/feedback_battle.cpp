#include "game/game.h"

#include "battle/records.h"
#include "engine/slus/slus.h"
#include "feedback_queue.h"
#include "hooks/mods.h"

static constexpr int64_t kLowHpDivisor = 4;

static int s_preemptive_emitted = 0;
static int s_boss_roar_emitted = 0;
static int s_last_level_char = -1;
static int s_last_level_val = -1;

static float ClampIntensity(float value, float min_val)
{
    if (value < min_val)
    {
        return min_val;
    }
    if (value > 1.0f)
    {
        return 1.0f;
    }
    return value;
}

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
    {
        int target = va_arg(context, int);
        if (value == 0)
        {
            break;
        }
        int is_crit = (g_Battle.flags & BATTLE_STATE_CRITICAL) != 0;
        if (target >= 0 && target < 3)
        {
            int old_hp = g_Game.members[target].chr.hp;
            if (value > 0)
            {
                int max_hp = g_Game.members[target].chr.stats.max_hp;
                float ratio = max_hp > 0 ? (float)value / (float)max_hp : 1.0f;
                float intensity = ClampIntensity(ratio, 0.25f);
                Bof3FeedbackPush(is_crit ? FB_CUE_INCOMING_CRIT : FB_CUE_INCOMING_HIT,
                                 FB_CAT_COMBAT, intensity);
                if (value >= old_hp)
                {
                    Bof3FeedbackPush(FB_CUE_PARTY_KO, FB_CAT_COMBAT, 1.0f);
                }
                else
                {
                    int64_t remaining_hp = (int64_t)old_hp - value;
                    if (remaining_hp > 0 && remaining_hp * kLowHpDivisor <= (int64_t)max_hp)
                    {
                        Bof3FeedbackPush(FB_CUE_HEARTBEAT, FB_CAT_COMBAT, 1.0f);
                    }
                }
            }
            else
            {
                Bof3FeedbackPush(old_hp == 0 ? FB_CUE_REVIVE : FB_CUE_HEAL, FB_CAT_COMBAT, 1.0f);
            }
        }
        else
        {
            if (value > 0)
            {
                float intensity = ClampIntensity((float)value / 150.0f, 0.30f);
                Bof3FeedbackPush(is_crit ? FB_CUE_OUTGOING_CRIT : FB_CUE_OUTGOING_HIT,
                                 FB_CAT_COMBAT, intensity);
            }
            else
            {
                Bof3FeedbackPush(FB_CUE_HEAL, FB_CAT_COMBAT, 0.8f);
            }
        }
        break;
    }
    case HOOK_TURN_REGEN_HP:
    {
        int slot = va_arg(context, int);
        if (slot >= 0 && slot < 3)
        {
            if (value > 0)
            {
                Bof3FeedbackPush(FB_CUE_POISON_TICK, FB_CAT_COMBAT, 1.0f);
            }
            else if (value < 0)
            {
                Bof3FeedbackPush(FB_CUE_HEAL, FB_CAT_COMBAT, 0.6f);
            }
        }
        break;
    }
    case HOOK_STATUS_HIT:
        if (value == 0)
        {
            Bof3FeedbackPush(FB_CUE_STATUS_INFLICT, FB_CAT_COMBAT, 1.0f);
        }
        break;
    case HOOK_STATUS_RECOVERY:
        if (value != 0)
        {
            Bof3FeedbackPush(FB_CUE_STATUS_RECOVER, FB_CAT_COMBAT, 1.0f);
        }
        break;
    case HOOK_PREEMPTIVE_TURN:
        if (value != 0 && !s_preemptive_emitted)
        {
            s_preemptive_emitted = 1;
            Bof3FeedbackPush(FB_CUE_PREEMPTIVE, FB_CAT_COMBAT, 1.0f);
        }
        break;
    case HOOK_LEVEL_UP:
    {
        int char_id = va_arg(context, int);
        int level = va_arg(context, int);
        if (char_id != s_last_level_char || level != s_last_level_val)
        {
            s_last_level_char = char_id;
            s_last_level_val = level;
            Bof3FeedbackPush(FB_CUE_LEVEL_UP, FB_CAT_COMBAT, 1.0f);
        }
        break;
    }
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
        Bof3FeedbackPush(FB_CUE_ENCOUNTER, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_ENEMIES_READY:
    {
        int encounter = va_arg(context, int);
        if ((encounter != 0 || g_Battle.boss_flags != 0) && !s_boss_roar_emitted)
        {
            s_boss_roar_emitted = 1;
            Bof3FeedbackPush(FB_CUE_BOSS_ROAR, FB_CAT_COMBAT, 1.0f);
        }
        break;
    }
    case HOOK_BATTLE_START:
        Bof3FeedbackBattleReset();
        Bof3FeedbackPush(FB_CUE_BATTLE_START, FB_CAT_COMBAT, 1.0f);
        if (g_Battle.boss_flags != 0 && !s_boss_roar_emitted)
        {
            s_boss_roar_emitted = 1;
            Bof3FeedbackPush(FB_CUE_BOSS_ROAR, FB_CAT_COMBAT, 1.0f);
        }
        break;
    case HOOK_ABILITY_USE:
    {
        int caster = va_arg(context, int);
        if (caster != HOOK_USER_FIELD && g_GameMode == GAME_MODE_BATTLE)
        {
            Bof3FeedbackPush(FB_CUE_SPELL_CAST, FB_CAT_COMBAT, 1.0f);
        }
        break;
    }
    case HOOK_FORM_CHANGE:
        Bof3FeedbackPush(FB_CUE_DRAGON_SHIFT, FB_CAT_COMBAT, 1.0f);
        break;
    case HOOK_ENEMY_DEFEATED:
        Bof3FeedbackPush(FB_CUE_ENEMY_DEFEAT, FB_CAT_COMBAT, 1.0f);
        break;
    case HOOK_ESCAPE_RESULT:
    {
        int escaped = va_arg(context, int);
        Bof3FeedbackPush(escaped ? FB_CUE_ESCAPE_SUCCESS : FB_CUE_ESCAPE_FAIL, FB_CAT_COMBAT, 1.0f);
        break;
    }
    case HOOK_BATTLE_END:
    {
        int outcome = va_arg(context, int);
        if (outcome == 1)
        {
            Bof3FeedbackPush(FB_CUE_VICTORY, FB_CAT_COMBAT, 1.0f);
        }
        else if (outcome == 2)
        {
            Bof3FeedbackPush(FB_CUE_DEFEAT, FB_CAT_COMBAT, 1.0f);
        }
        else if (outcome == 3)
        {
            Bof3FeedbackPush(FB_CUE_ESCAPE_SUCCESS, FB_CAT_COMBAT, 1.0f);
        }
        Bof3FeedbackBattleReset();
        break;
    }
    default:
        break;
    }
}
