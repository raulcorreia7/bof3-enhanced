#include "game/state.h"

#include "feedback_queue.h"
#include "hooks/mods.h"
#include "menu/save_data.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>

namespace
{

constexpr unsigned kDesertAreaId = 189U;
constexpr unsigned kDesertWaterLowThreshold = 60U;
constexpr float kDesertWaterLowIntensity = 0.7F;
constexpr float kFloorDamageMinIntensity = 0.35F;
constexpr float kFloorDamageSevereRatio = 0.20F;
constexpr int64_t kFloorDamageSevereAmount = 50;

int s_desert_water_low_sent = 0;

void HandleDesertWater()
{
    if (g_SaveData.area_id != kDesertAreaId)
    {
        return;
    }
    const auto reserve = static_cast<unsigned>(g_SaveData.desert.reserve);
    if (reserve > 0U && reserve < kDesertWaterLowThreshold)
    {
        if (!s_desert_water_low_sent)
        {
            s_desert_water_low_sent = 1;
            Bof3FeedbackPush(FB_CUE_DESERT_WATER_LOW, FB_CAT_FIELD, kDesertWaterLowIntensity);
        }
    }
    else if (reserve >= kDesertWaterLowThreshold)
    {
        s_desert_water_low_sent = 0;
    }
}

} // namespace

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
            const int max_hp = g_Game.members[0].chr.stats.max_hp;
            const float ratio =
                max_hp > 0 ? static_cast<float>(value) / static_cast<float>(max_hp) : 1.0F;
            const float intensity = std::clamp(ratio, kFloorDamageMinIntensity, 1.0F);
            const uint8_t style =
                (ratio >= kFloorDamageSevereRatio || value >= kFloorDamageSevereAmount)
                    ? static_cast<uint8_t>(FB_FLAG_SEVERE)
                    : 0U;
            Bof3FeedbackPushStyled(FB_CUE_FLOOR_DAMAGE, FB_CAT_FIELD, intensity, style);
        }
        break;
    case HOOK_DESERT_WATER:
        HandleDesertWater();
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
        if (g_SaveData.area_id != kDesertAreaId)
        {
            s_desert_water_low_sent = 0;
        }
        Bof3FeedbackPush(FB_CUE_AREA_TRANSITION, FB_CAT_FIELD, 1.0f);
        break;
    default:
        break;
    }
}
