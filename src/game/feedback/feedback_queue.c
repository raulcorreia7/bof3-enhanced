#include "feedback_queue.h"

#define BOF3_FB_QUEUE_CAP 64u

static Bof3FeedbackEvent s_queue[BOF3_FB_QUEUE_CAP];
static uint32_t s_head = 0u;
static uint32_t s_tail = 0u;
static uint32_t s_count = 0u;
static uint32_t s_enabled_mask = 0u;

void Bof3FeedbackSetEnabled(uint32_t mask)
{
    s_enabled_mask = mask;
    if (mask == 0u)
    {
        Bof3FeedbackReset();
    }
}

uint32_t Bof3FeedbackEnabledMask(void)
{
    return s_enabled_mask;
}

void Bof3FeedbackPush(uint16_t cue, uint8_t category, float intensity)
{
    uint32_t bit = 1u << (uint32_t)category;
    if ((s_enabled_mask & bit) == 0u)
    {
        return;
    }
    if (intensity < 0.0f)
    {
        intensity = 0.0f;
    }
    else if (intensity > 1.0f)
    {
        intensity = 1.0f;
    }

    if (s_count == BOF3_FB_QUEUE_CAP)
    {
        if (category == BOF3_FB_CAT_MENU_UI)
        {
            return;
        }
        s_head = (s_head + 1u) % BOF3_FB_QUEUE_CAP;
        s_count--;
    }

    s_queue[s_tail].cue = cue;
    s_queue[s_tail].category = category;
    s_queue[s_tail].reserved = 0u;
    s_queue[s_tail].intensity = intensity;
    s_tail = (s_tail + 1u) % BOF3_FB_QUEUE_CAP;
    s_count++;
}

int Bof3FeedbackPoll(Bof3FeedbackEvent* out)
{
    if (out == 0 || s_count == 0u)
    {
        return 0;
    }
    *out = s_queue[s_head];
    s_head = (s_head + 1u) % BOF3_FB_QUEUE_CAP;
    s_count--;
    return 1;
}

void Bof3FeedbackReset(void)
{
    s_head = 0u;
    s_tail = 0u;
    s_count = 0u;
    Bof3FeedbackBattleReset();
    Bof3FeedbackFieldReset();
}
