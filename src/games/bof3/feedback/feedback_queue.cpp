#include "feedback_queue.h"

#include <cstdint>

constexpr uint32_t kFbQueueCap = 64U;
constexpr uint8_t kNoActorSlot = 0xFFU;

static Bof3FeedbackEvent s_queue[kFbQueueCap];
static uint32_t s_head = 0u;
static uint32_t s_tail = 0u;
static uint32_t s_count = 0u;
static uint32_t s_enabled_mask = 0u;
static uint32_t s_suppress_depth = 0u;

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

void Bof3FeedbackPushSuppress(void)
{
    if (s_suppress_depth == 0u)
    {
        Bof3FeedbackReset();
    }
    ++s_suppress_depth;
}

void Bof3FeedbackPopSuppress(void)
{
    if (s_suppress_depth == 0u)
    {
        return;
    }
    --s_suppress_depth;
    if (s_suppress_depth == 0u)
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
    Bof3FeedbackEvent ev{};
    ev.cue = cue;
    ev.category = category;
    ev.style = style;
    ev.intensity = intensity;
    ev.abi_version = FB_EVENT_ABI_VERSION;
    ev.actor_slot = kNoActorSlot;
    ev.boss_flag = (style & FB_FLAG_BOSS) != 0U ? 1U : 0U;
    ev.screen_x = FB_COORD_UNSET;
    ev.screen_y = FB_COORD_UNSET;
    ev.origin_x = FB_COORD_UNSET;
    ev.origin_y = FB_COORD_UNSET;
    Bof3FeedbackPushRich(&ev);
}

void Bof3FeedbackPushRich(const Bof3FeedbackEvent* ev)
{
    if (ev == nullptr || ev->category > static_cast<uint8_t>(FB_CAT_MOD))
    {
        return;
    }
    const uint32_t bit = 1U << static_cast<uint32_t>(ev->category);
    if (s_suppress_depth != 0u || (s_enabled_mask & bit) == 0U)
    {
        return;
    }
    Bof3FeedbackEvent copy = *ev;
    copy.abi_version = FB_EVENT_ABI_VERSION;
    if (copy.intensity < 0.0F)
    {
        copy.intensity = 0.0F;
    }
    else if (copy.intensity > 1.0F)
    {
        copy.intensity = 1.0F;
    }
    if (copy.damage_ratio < 0.0F)
    {
        copy.damage_ratio = 0.0F;
    }
    else if (copy.damage_ratio > 1.0F)
    {
        copy.damage_ratio = 1.0F;
    }
    if ((copy.style & FB_FLAG_BOSS) != 0U)
    {
        copy.boss_flag = 1U;
    }

    if (s_count == kFbQueueCap)
    {
        if (copy.category == FB_CAT_MENU_UI)
        {
            return;
        }
        s_head = (s_head + 1U) % kFbQueueCap;
        s_count--;
    }

    s_queue[s_tail] = copy;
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
