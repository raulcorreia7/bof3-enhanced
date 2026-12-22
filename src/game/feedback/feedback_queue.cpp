#include "feedback_queue.h"

#include <cstdint>

constexpr uint32_t kFbQueueCap = 64U;

static Bof3FeedbackEvent s_queue[kFbQueueCap];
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

void Bof3FeedbackPush(uint16_t cue, uint8_t category, float intensity)
{
    Bof3FeedbackPushStyled(cue, category, intensity, 0U);
}

void Bof3FeedbackPushStyled(uint16_t cue, uint8_t category, float intensity, uint8_t style)
{
    if (category > static_cast<uint8_t>(FB_CAT_MOD))
    {
        return;
    }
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

    if (s_count == kFbQueueCap)
    {
        if (category == FB_CAT_MENU_UI)
        {
            return;
        }
        s_head = (s_head + 1U) % kFbQueueCap;
        s_count--;
    }

    s_queue[s_tail].cue = cue;
    s_queue[s_tail].category = category;
    s_queue[s_tail].style = style;
    s_queue[s_tail].intensity = intensity;
    s_tail = (s_tail + 1U) % kFbQueueCap;
    s_count++;
}

int Bof3FeedbackPoll(Bof3FeedbackEvent* out)
{
    if (out == nullptr || s_count == 0U)
    {
        return 0;
    }
    *out = s_queue[s_head];
    s_head = (s_head + 1U) % kFbQueueCap;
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
