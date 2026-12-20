#include "engine/slus/slus.h"
#include "feedback_queue.h"
#include "hooks/mods.h"

#define DESERT_AREA_ID 189u
#define DESERT_WATER_LOW_THRESHOLD 60u

static int s_desert_water_low_sent = 0;

void Bof3FeedbackFieldReset(void)
{
    s_desert_water_low_sent = 0;
}

void Bof3FeedbackFieldValue(int id, int64_t value, va_list context)
{
    (void)context;
    switch (id)
    {
    case HOOK_FLOOR_DAMAGE:
        if (value > 0)
        {
            Bof3FeedbackPush(FB_CUE_FLOOR_DAMAGE, FB_CAT_FIELD, 1.0f);
        }
        break;
    case HOOK_DESERT_WATER:
        if (g_SaveData.area_id == DESERT_AREA_ID)
        {
            unsigned reserve = (unsigned)g_SaveData.desert.reserve;
            if (reserve > 0u && reserve < DESERT_WATER_LOW_THRESHOLD)
            {
                if (!s_desert_water_low_sent)
                {
                    s_desert_water_low_sent = 1;
                    Bof3FeedbackPush(FB_CUE_DESERT_WATER_LOW, FB_CAT_FIELD, 0.7f);
                }
            }
            else if (reserve >= DESERT_WATER_LOW_THRESHOLD)
            {
                s_desert_water_low_sent = 0;
            }
        }
        break;
    default:
        break;
    }
}

void Bof3FeedbackFieldEvent(int id, va_list context)
{
    (void)context;
    switch (id)
    {
    case HOOK_CHEST_OPEN:
        Bof3FeedbackPush(FB_CUE_CHEST_OPEN, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_INTERACT:
        Bof3FeedbackPush(FB_CUE_INTERACT, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_PARTY_REST:
        Bof3FeedbackPush(FB_CUE_PARTY_REST, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_KEY_ITEM_GAINED:
        Bof3FeedbackPush(FB_CUE_KEY_ITEM, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_AREA_ENTER:
    case HOOK_WORLD_MAP_ENTER:
        if (g_SaveData.area_id != DESERT_AREA_ID)
        {
            s_desert_water_low_sent = 0;
        }
        Bof3FeedbackPush(FB_CUE_AREA_TRANSITION, FB_CAT_FIELD, 1.0f);
        break;
    default:
        break;
    }
}
