#include "game/state.h"

#include "feedback_queue.h"
#include "hooks/mods.h"

#include <cstdarg>
#include <cstdint>

namespace
{

constexpr float kDishScoreScale = 100.0F;
constexpr float kDishMinIntensity = 0.35F;
constexpr float kFishingNibbleIntensity = 0.55F;
constexpr int16_t kLeaderHeadOffsetY = 10;

void PushMinigameLeaderCue(uint16_t cue, float intensity, uint8_t surface_type = 0U)
{
    Bof3FeedbackEvent ev{};
    ev.cue = cue;
    ev.category = FB_CAT_MINIGAME;
    ev.intensity = intensity;
    ev.actor_slot = 0U;
    ev.surface_type = surface_type;
    const int16_t lx = g_Game.members[0].screen_x.signed_value;
    const int16_t ly = g_Game.members[0].screen_y.signed_value;
    if (lx != 0 || ly != 0)
    {
        ev.screen_x = lx;
        ev.screen_y = static_cast<int16_t>(ly - kLeaderHeadOffsetY);
        ev.origin_x = ev.screen_x;
        ev.origin_y = ev.screen_y;
    }
    else
    {
        ev.screen_x = FB_COORD_UNSET;
        ev.screen_y = FB_COORD_UNSET;
        ev.origin_x = FB_COORD_UNSET;
        ev.origin_y = FB_COORD_UNSET;
    }
    Bof3FeedbackPushRich(&ev);
}

} // namespace

void Bof3FeedbackMinigameValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_FISHING_TENSION:
    {
        switch (va_arg(context, int))
        {
        case 1:
            Bof3FeedbackPush(FB_CUE_FISHING_TENSION_TIGHT, FB_CAT_MINIGAME, 1.0f);
            break;
        case 0:
            Bof3FeedbackPush(FB_CUE_FISHING_TENSION_SLACK, FB_CAT_MINIGAME, 1.0f);
            break;
        default:
            break;
        }
        break;
    }
    case HOOK_FISHING_BITE_CHANCE:
        if (value > 0)
        {
            PushMinigameLeaderCue(FB_CUE_FISHING_NIBBLE, kFishingNibbleIntensity, FB_SURFACE_WATER);
        }
        break;
    case HOOK_CASINO_PAYOUT:
        if (value > 0)
        {
            PushMinigameLeaderCue(FB_CUE_CASINO_PAYOUT, 1.0F);
        }
        break;
    case HOOK_FAIRY_ROOM_NEWS:
        PushMinigameLeaderCue(FB_CUE_FAIRY_NEWS, 1.0F);
        break;
    default:
        break;
    }
}

void Bof3FeedbackMinigameEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_FISHING_CATCH:
    {
        (void)va_arg(context, int); /* fish_type */
        (void)va_arg(context, int); /* limit */
        int new_record = va_arg(context, int);
        PushMinigameLeaderCue(new_record ? FB_CUE_FISHING_RECORD_CATCH : FB_CUE_FISHING_CATCH, 1.0F,
                              FB_SURFACE_WATER);
        break;
    }
    case HOOK_FISHING_TRADE:
        Bof3FeedbackPush(FB_CUE_FISHING_TRADE, FB_CAT_MINIGAME, 1.0f);
        break;
    case HOOK_DISH_SCORE:
    {
        int score = va_arg(context, int);
        float intensity = static_cast<float>(score) / kDishScoreScale;
        if (intensity < kDishMinIntensity)
        {
            intensity = kDishMinIntensity;
        }
        else if (intensity > 1.0f)
        {
            intensity = 1.0f;
        }
        PushMinigameLeaderCue(FB_CUE_DISH_SCORE, intensity);
        break;
    }
    case HOOK_WOODCHOP_RESULT:
    {
        (void)va_arg(context, int); /* score */
        int passed = va_arg(context, int);
        if (passed != 0)
        {
            PushMinigameLeaderCue(FB_CUE_WOODCHOP_PASS, 1.0F);
        }
        else
        {
            Bof3FeedbackPush(FB_CUE_WOODCHOP_FAIL, FB_CAT_MINIGAME, 1.0f);
        }
        break;
    }
    default:
        break;
    }
}
