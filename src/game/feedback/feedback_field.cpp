#include "game/state.h"

#include "feedback_queue.h"
#include "hooks/mods.h"
#include "menu/save_data.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>

namespace
{

constexpr unsigned kDesertAreaID = 189U;
constexpr unsigned kDesertWaterLowThreshold = 60U;
constexpr float kDesertWaterLowIntensity = 0.7F;
constexpr float kFloorDamageMinIntensity = 0.35F;
constexpr float kFloorDamageSevereRatio = 0.20F;
constexpr int64_t kFloorDamageSevereAmount = 50;
constexpr unsigned kFootstepStride = 4U;

int s_desert_water_low_sent = 0;
unsigned s_step_counter = 0U;

uint8_t InferSurfaceType(unsigned area_id)
{
    if (area_id == kDesertAreaID)
    {
        return FB_SURFACE_SAND;
    }
    if (area_id == 0U)
    {
        return FB_SURFACE_GRASS;
    }
    return FB_SURFACE_STONE;
}

void HandleFieldStep()
{
    ++s_step_counter;
    if ((s_step_counter % kFootstepStride) != 0U)
    {
        return;
    }
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_FIELD_FOOTSTEP;
    ev.category = FB_CAT_FIELD;
    ev.intensity = 0.35F;
    ev.actor_slot = 0U;
    ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_SaveData.area_id));
    Bof3FeedbackPushRich(&ev);
}

void HandleDesertWater()
{
    if (g_SaveData.area_id != kDesertAreaID)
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
    s_step_counter = 0U;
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
                max_hp > 0
                    ? std::clamp(static_cast<float>(value) / static_cast<float>(max_hp), 0.0F, 1.0F)
                    : 1.0F;
            const float intensity = std::clamp(ratio, kFloorDamageMinIntensity, 1.0F);
            const uint8_t style =
                (ratio >= kFloorDamageSevereRatio || value >= kFloorDamageSevereAmount)
                    ? static_cast<uint8_t>(FB_FLAG_SEVERE)
                    : 0U;
            Bof3FeedbackEvent ev{};
            ev.cue = FB_CUE_FLOOR_DAMAGE;
            ev.category = FB_CAT_FIELD;
            ev.style = style;
            ev.intensity = intensity;
            ev.actor_slot = 0U;
            ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_SaveData.area_id));
            ev.damage_ratio = ratio;
            Bof3FeedbackPushRich(&ev);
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
    switch (id)
    {
    case HOOK_FIELD_STEP:
        HandleFieldStep();
        break;
    case HOOK_CHEST_OPEN:
    {
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_CHEST_OPEN;
        ev.category = FB_CAT_FIELD;
        ev.intensity = 1.0F;
        ev.actor_slot = 0U;
        ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_SaveData.area_id));
        Bof3FeedbackPushRich(&ev);
        break;
    }
    case HOOK_INTERACT:
        Bof3FeedbackPush(FB_CUE_INTERACT, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_PARTY_REST:
    {
        const int is_inn = va_arg(context, int);
        Bof3FeedbackEvent ev{};
        ev.cue = is_inn != 0 ? FB_CUE_CAMP_INN : FB_CUE_PARTY_REST;
        ev.category = FB_CAT_FIELD;
        ev.intensity = 1.0F;
        ev.actor_slot = 0U;
        ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_SaveData.area_id));
        Bof3FeedbackPushRich(&ev);
        break;
    }
    case HOOK_WARP_REQUEST:
    {
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_DOOR_WARP;
        ev.category = FB_CAT_FIELD;
        ev.intensity = 0.85F;
        ev.actor_slot = 0U;
        ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_SaveData.area_id));
        Bof3FeedbackPushRich(&ev);
        break;
    }
    case HOOK_KEY_ITEM_GAINED:
        Bof3FeedbackPush(FB_CUE_KEY_ITEM, FB_CAT_FIELD, 1.0f);
        break;
    case HOOK_AREA_ENTER:
    case HOOK_WORLD_MAP_ENTER:
        if (g_SaveData.area_id != kDesertAreaID)
        {
            s_desert_water_low_sent = 0;
        }
        {
            Bof3FeedbackEvent ev{};
            ev.cue = FB_CUE_AREA_TRANSITION;
            ev.category = FB_CAT_FIELD;
            ev.intensity = 1.0F;
            ev.actor_slot = 0U;
            ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_SaveData.area_id));
            Bof3FeedbackPushRich(&ev);
        }
        break;
    default:
        break;
    }
}
