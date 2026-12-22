#include "feedback_queue.h"
#include "hooks/mods.h"

#include <cstdarg>
#include <cstdint>

namespace
{

constexpr float kDishScoreScale = 100.0F;
constexpr float kDishMinIntensity = 0.35F;
constexpr float kFishingNibbleIntensity = 0.55F;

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
            Bof3FeedbackEvent ev{};
            ev.cue = FB_CUE_FISHING_NIBBLE;
            ev.category = FB_CAT_MINIGAME;
            ev.intensity = kFishingNibbleIntensity;
            ev.actor_slot = 0U;
            ev.surface_type = FB_SURFACE_WATER;
            Bof3FeedbackPushRich(&ev);
        }
        break;
    case HOOK_CASINO_PAYOUT:
        if (value > 0)
        {
            Bof3FeedbackPush(FB_CUE_CASINO_PAYOUT, FB_CAT_MINIGAME, 1.0f);
        }
        break;
    case HOOK_FAIRY_ROOM_NEWS:
        Bof3FeedbackPush(FB_CUE_FAIRY_NEWS, FB_CAT_MINIGAME, 1.0f);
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
        Bof3FeedbackPush(new_record ? FB_CUE_FISHING_RECORD_CATCH : FB_CUE_FISHING_CATCH,
                         FB_CAT_MINIGAME, 1.0f);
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
        Bof3FeedbackPush(FB_CUE_DISH_SCORE, FB_CAT_MINIGAME, intensity);
        break;
    }
    case HOOK_WOODCHOP_RESULT:
    {
        (void)va_arg(context, int); /* score */
        int passed = va_arg(context, int);
        Bof3FeedbackPush(passed ? FB_CUE_WOODCHOP_PASS : FB_CUE_WOODCHOP_FAIL, FB_CAT_MINIGAME,
                         1.0f);
        break;
    }
    default:
        break;
    }
}
