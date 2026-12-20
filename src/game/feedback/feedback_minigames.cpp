#include "feedback_queue.h"
#include "hooks/mods.h"

void Bof3FeedbackMinigameValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_FISHING_TENSION:
    {
        int side = va_arg(context, int);
        if (side == 1)
        {
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_TENSION_TIGHT, BOF3_FB_CAT_MINIGAME, 1.0f);
        }
        else if (side == 0)
        {
            Bof3FeedbackPush(BOF3_FB_CUE_FISHING_TENSION_SLACK, BOF3_FB_CAT_MINIGAME, 1.0f);
        }
        break;
    }
    case HOOK_CASINO_PAYOUT:
        if (value > 0)
        {
            Bof3FeedbackPush(BOF3_FB_CUE_CASINO_PAYOUT, BOF3_FB_CAT_MINIGAME, 1.0f);
        }
        break;
    case HOOK_FAIRY_ROOM_NEWS:
        Bof3FeedbackPush(BOF3_FB_CUE_FAIRY_NEWS, BOF3_FB_CAT_MINIGAME, 1.0f);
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
        Bof3FeedbackPush(new_record ? BOF3_FB_CUE_FISHING_RECORD_CATCH : BOF3_FB_CUE_FISHING_CATCH,
                         BOF3_FB_CAT_MINIGAME, 1.0f);
        break;
    }
    case HOOK_FISHING_TRADE:
        Bof3FeedbackPush(BOF3_FB_CUE_FISHING_TRADE, BOF3_FB_CAT_MINIGAME, 1.0f);
        break;
    case HOOK_DISH_SCORE:
    {
        int score = va_arg(context, int);
        float intensity = (float)score / 100.0f;
        if (intensity < 0.35f)
        {
            intensity = 0.35f;
        }
        else if (intensity > 1.0f)
        {
            intensity = 1.0f;
        }
        Bof3FeedbackPush(BOF3_FB_CUE_DISH_SCORE, BOF3_FB_CAT_MINIGAME, intensity);
        break;
    }
    case HOOK_WOODCHOP_RESULT:
    {
        (void)va_arg(context, int); /* score */
        int passed = va_arg(context, int);
        Bof3FeedbackPush(passed ? BOF3_FB_CUE_WOODCHOP_PASS : BOF3_FB_CUE_WOODCHOP_FAIL,
                         BOF3_FB_CAT_MINIGAME, 1.0f);
        break;
    }
    default:
        break;
    }
}
