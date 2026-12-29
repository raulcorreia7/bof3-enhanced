#include "game/game.h"
#include "game/state.h"

#include "area/area.h"
#include "engine/input/pad/pad.h"
#include "feedback_queue.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "menu/save_data.h"
#include "sys/actor.h"
#include "sys/sched.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <iterator>
#include <utility>

namespace
{

constexpr unsigned kDesertAreaID = 189U;
constexpr unsigned kDesertWaterLowThreshold = 60U;
constexpr float kDesertWaterLowIntensity = 0.7F;
constexpr float kFootstepIntensity = 0.35F;
constexpr float kDoorWarpIntensity = 0.85F;
constexpr float kFloorDamageMinIntensity = 0.35F;
constexpr float kFloorDamageSevereRatio = 0.20F;
constexpr int64_t kFloorDamageSevereAmount = 50;
constexpr unsigned kFootstepStride = 4U;

int s_desert_water_low_sent = 0;
unsigned s_step_counter = 0U;
uint8_t s_field_task = 0U;
bool s_script_active = false;
bool s_actor_interaction = false;
bool s_warp_pending = false;

// Game_RequestInteract enters this task for an accepted tile examination.
// Actor conversations instead report their target through HOOK_INTERACT.
constexpr uint8_t kExamineTile = 7U;

struct FieldAction
{
    uint8_t task;
    CharacterId character;
    Bof3FeedbackFlavor flavor;
};

constexpr FieldAction kFieldActions[] = {
    {kExamineTile, CHAR_ID_REI, FB_FLAVOR_ELECTRIC},
    {FIELD_TASK_MODE_PERSONAL_ACTION, CHAR_ID_RYU_YOUNG, FB_FLAVOR_WIND},
    {FIELD_TASK_MODE_PERSONAL_ACTION, CHAR_ID_RYU_ADULT, FB_FLAVOR_WIND},
    {FIELD_TASK_MODE_PERSONAL_ACTION, CHAR_ID_MOMO, FB_FLAVOR_FIRE},
    {FIELD_TASK_MODE_PERSONAL_ACTION, CHAR_ID_PECO, FB_FLAVOR_EARTH},
    {FIELD_TASK_MODE_PERSONAL_ACTION, CHAR_ID_TEEPO, FB_FLAVOR_EARTH},
    {FIELD_TASK_MODE_PERSONAL_ACTION, CHAR_ID_GARR, FB_FLAVOR_HEAVY_VISUAL},
};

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

} // namespace

void Bof3FeedbackFillLeaderCoords(Bof3FeedbackEvent& ev) noexcept
{
    constexpr int16_t kValidMinScreenX = FB_VALID_MIN_SCREEN_X;
    constexpr int16_t kValidMaxScreenX = FB_VALID_MAX_SCREEN_X;
    constexpr int16_t kValidMaxScreenY = FB_VALID_MAX_SCREEN_Y;
    constexpr int16_t kLeaderAnchorOffsetY = 10;
    const int16_t lx = g_Game.members[0].screen_x.signed_value;
    const int16_t ly = g_Game.members[0].screen_y.signed_value;
    if ((lx != 0 || ly != 0) && lx > kValidMinScreenX && lx < kValidMaxScreenX && ly > 0 &&
        ly < kValidMaxScreenY)
    {
        ev.screen_x = lx;
        ev.screen_y = static_cast<int16_t>(ly - kLeaderAnchorOffsetY);
        ev.origin_x = lx;
        ev.origin_y = ev.screen_y;
    }
    else
    {
        ev.screen_x = FB_COORD_UNSET;
        ev.screen_y = FB_COORD_UNSET;
        ev.origin_x = FB_COORD_UNSET;
        ev.origin_y = FB_COORD_UNSET;
    }
}

namespace
{

void PushFieldSurfaceCue(uint16_t cue, float intensity, uint8_t flavor = FB_FLAVOR_DEFAULT,
                         int target = -1)
{
    Bof3FeedbackEvent ev{};
    ev.cue = cue;
    ev.category = FB_CAT_FIELD;
    ev.intensity = intensity;
    ev.actor_slot = 0U;
    ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_GameArea.area_id));
    ev.style = flavor;
    Bof3FeedbackFillLeaderCoords(ev);
    if (target >= 0 && target < ACTOR_COUNT)
    {
        const auto& actor = g_Actors[target];
        const auto x = static_cast<int16_t>(actor.screen_x);
        if (x > FB_VALID_MIN_SCREEN_X && x < FB_VALID_MAX_SCREEN_X && actor.screen_y > 0 &&
            actor.screen_y < FB_VALID_MAX_SCREEN_Y)
        {
            ev.screen_x = x;
            ev.screen_y = actor.screen_y;
        }
    }
    Bof3FeedbackPushRich(&ev);
}

void HandleFieldStep()
{
    ++s_step_counter;
    if ((s_step_counter % kFootstepStride) != 0U)
    {
        return;
    }
    PushFieldSurfaceCue(FB_CUE_FIELD_FOOTSTEP, kFootstepIntensity);
}

void HandleDesertWater()
{
    if (g_GameArea.area_id != kDesertAreaID)
    {
        return;
    }
    const auto reserve = static_cast<unsigned>(g_SaveData.desert.reserve);
    if (reserve > 0U && reserve < kDesertWaterLowThreshold)
    {
        if (!s_desert_water_low_sent)
        {
            s_desert_water_low_sent = 1;
            PushFieldSurfaceCue(FB_CUE_DESERT_WATER_LOW, kDesertWaterLowIntensity);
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
    s_field_task = 0U;
    s_script_active = false;
    s_actor_interaction = false;
    s_warp_pending = false;
}

void Bof3FeedbackFieldPoll(void)
{
    // A tile can start a scenario directly. Require a fresh interaction
    // and let an actor's more precise contact point take precedence.
    const bool scripted = GAME_SCRIPT_ACTIVE() != 0;
    const bool started = !std::exchange(s_script_active, scripted) && scripted;
    const bool actor = std::exchange(s_actor_interaction, false);
    const bool examine =
        started && !actor && (g_PadStates[0].pressed & g_InputMasks[FIELD_INPUT_INTERACT]) != 0;
    // Task changes also catch automatic kicks and pushes without replaying
    // the opening beat on each queue drain.
    const auto& leader = g_Game.members[0];
    const uint8_t task =
        g_GameMode == GAME_MODE_FIELD ? (examine ? kExamineTile : leader.header.mode) : 0U;
    if (std::exchange(s_field_task, task) == task || task == 0U)
    {
        return;
    }
    const auto* rule = std::ranges::find_if(
        kFieldActions, [&](const FieldAction& entry)
        { return entry.task == task && entry.character == leader.chr.character_id; });
    if (rule != std::end(kFieldActions))
    {
        PushFieldSurfaceCue(FB_CUE_INTERACT, 1.0F, rule->flavor);
    }
    else if (task == kExamineTile)
    {
        PushFieldSurfaceCue(FB_CUE_INTERACT, 1.0F);
    }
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
            ev.surface_type = InferSurfaceType(static_cast<unsigned>(g_GameArea.area_id));
            ev.damage_ratio = ratio;
            Bof3FeedbackFillLeaderCoords(ev);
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
        PushFieldSurfaceCue(FB_CUE_CHEST_OPEN, 1.0F);
        break;
    case HOOK_INTERACT:
        s_actor_interaction = true;
        PushFieldSurfaceCue(FB_CUE_INTERACT, 1.0F, FB_FLAVOR_DEFAULT, va_arg(context, int));
        break;
    case HOOK_PARTY_REST:
    {
        const int is_inn = va_arg(context, int);
        PushFieldSurfaceCue(is_inn != 0 ? FB_CUE_CAMP_INN : FB_CUE_PARTY_REST, 1.0F);
        break;
    }
    case HOOK_WARP_REQUEST:
        // A held exit repeats its request throughout the outgoing fade.
        if (g_GameMode == GAME_MODE_FIELD && !std::exchange(s_warp_pending, true))
        {
            PushFieldSurfaceCue(FB_CUE_DOOR_WARP, kDoorWarpIntensity);
        }
        break;
    case HOOK_KEY_ITEM_GAINED:
        PushFieldSurfaceCue(FB_CUE_KEY_ITEM, 1.0F);
        break;
    case HOOK_AREA_ENTER:
    case HOOK_WORLD_MAP_ENTER:
        s_warp_pending = false;
        if (g_GameArea.area_id != kDesertAreaID)
        {
            s_desert_water_low_sent = 0;
        }
        PushFieldSurfaceCue(FB_CUE_AREA_TRANSITION, 1.0F);
        break;
    default:
        break;
    }
}
