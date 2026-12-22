#include "game/feedback/feedback_observer.h"

#include "game/feedback/feedback_queue.h"
#include "game/hooks.h"
#include "game/listener.h"

#include "api/runtime/feedback.h"

#include <cstdarg>
#include <cstdint>

namespace game
{
namespace
{

static_assert(static_cast<int>(machine::FeedbackCategory::Combat) == FB_CAT_COMBAT);
static_assert(static_cast<int>(machine::FeedbackCategory::Field) == FB_CAT_FIELD);
static_assert(static_cast<int>(machine::FeedbackCategory::Minigame) == FB_CAT_MINIGAME);
static_assert(static_cast<int>(machine::FeedbackCategory::MenuUI) == FB_CAT_MENU_UI);
static_assert(static_cast<int>(machine::FeedbackCategory::Mod) == FB_CAT_MOD);
static_assert(static_cast<int>(machine::FeedbackCueId::Count) == FB_CUE_COUNT);
static_assert(static_cast<int>(machine::FeedbackCueId::UiMasterEnroll) == FB_CUE_UI_MASTER_ENROLL);
static_assert(static_cast<int>(machine::FeedbackFlavor::Default) == FB_FLAVOR_DEFAULT);
static_assert(static_cast<int>(machine::FeedbackFlavor::Fire) == FB_FLAVOR_FIRE);
static_assert(static_cast<int>(machine::FeedbackFlavor::Frost) == FB_FLAVOR_FROST);
static_assert(static_cast<int>(machine::FeedbackFlavor::Electric) == FB_FLAVOR_ELECTRIC);
static_assert(static_cast<int>(machine::FeedbackFlavor::Earth) == FB_FLAVOR_EARTH);
static_assert(static_cast<int>(machine::FeedbackFlavor::Wind) == FB_FLAVOR_WIND);
static_assert(static_cast<int>(machine::FeedbackFlavor::Holy) == FB_FLAVOR_HOLY);
static_assert(static_cast<int>(machine::FeedbackFlavor::Psionic) == FB_FLAVOR_PSIONIC);
static_assert(static_cast<int>(machine::FeedbackFlavor::Breath) == FB_FLAVOR_BREATH);
static_assert(static_cast<int>(machine::FeedbackFlavor::HeavyVisual) == FB_FLAVOR_HEAVY_VISUAL);
static_assert(machine::kFeedbackStyleFlavorMask == FB_STYLE_FLAVOR_MASK);
static_assert(machine::kFeedbackFlagBoss == FB_FLAG_BOSS);
static_assert(machine::kFeedbackFlagSevere == FB_FLAG_SEVERE);
static_assert(machine::kFeedbackEventAbiVersion == FB_EVENT_ABI_VERSION);
static_assert(static_cast<int>(machine::FeedbackCueId::ParryBlock) == FB_CUE_PARRY_BLOCK);
static_assert(static_cast<int>(machine::FeedbackCueId::Miss) == FB_CUE_MISS);
static_assert(static_cast<int>(machine::FeedbackCueId::SpellImpact) == FB_CUE_SPELL_IMPACT);
static_assert(static_cast<int>(machine::FeedbackCueId::DragonRevert) == FB_CUE_DRAGON_REVERT);
static_assert(static_cast<int>(machine::FeedbackCueId::SuperComboStep) == FB_CUE_SUPER_COMBO_STEP);
static_assert(static_cast<int>(machine::FeedbackCueId::FieldFootstep) == FB_CUE_FIELD_FOOTSTEP);
static_assert(static_cast<int>(machine::FeedbackCueId::FieldDash) == FB_CUE_FIELD_DASH);
static_assert(static_cast<int>(machine::FeedbackCueId::DoorWarp) == FB_CUE_DOOR_WARP);
static_assert(static_cast<int>(machine::FeedbackCueId::CampInn) == FB_CUE_CAMP_INN);
static_assert(static_cast<int>(machine::FeedbackCueId::FishingNibble) == FB_CUE_FISHING_NIBBLE);
static_assert(static_cast<int>(machine::FeedbackAbilityCategory::Dragon) == FB_ABILITY_CAT_DRAGON);
static_assert(static_cast<int>(machine::FeedbackSurfaceType::Snow) == FB_SURFACE_SNOW);

class FeedbackListener final : public IListener
{
public:
    std::int64_t OnHookValue(int id, std::int64_t value, std::va_list context) noexcept override
    {
        std::va_list copy;
        va_copy(copy, context);
        Bof3FeedbackBattleValue(id, value, copy);
        va_end(copy);

        va_copy(copy, context);
        Bof3FeedbackFieldValue(id, value, copy);
        va_end(copy);

        va_copy(copy, context);
        Bof3FeedbackMinigameValue(id, value, copy);
        va_end(copy);
        return value;
    }

    int OnHookEvent(int id, std::va_list context) noexcept override
    {
        std::va_list copy;
        va_copy(copy, context);
        Bof3FeedbackBattleEvent(id, copy);
        va_end(copy);

        va_copy(copy, context);
        Bof3FeedbackFieldEvent(id, copy);
        va_end(copy);

        va_copy(copy, context);
        Bof3FeedbackMinigameEvent(id, copy);
        va_end(copy);

        va_copy(copy, context);
        Bof3FeedbackUiEvent(id, copy);
        va_end(copy);
        return 0;
    }
};

FeedbackListener& FeedbackObserver() noexcept
{
    static FeedbackListener s_listener;
    return s_listener;
}

} // namespace

void SetFeedbackEnabled(std::uint32_t mask) noexcept
{
    Bof3FeedbackSetEnabled(mask);
    SetHookListener(HookSlot::Observer, mask != 0U ? &FeedbackObserver() : nullptr);
}

bool PollFeedback(machine::FeedbackEvent& out) noexcept
{
    Bof3FeedbackEvent raw{};
    if (!Bof3FeedbackPoll(&raw))
    {
        return false;
    }
    out = machine::FeedbackEvent{
        .cue = static_cast<machine::FeedbackCueId>(raw.cue),
        .category = static_cast<machine::FeedbackCategory>(raw.category),
        .style = raw.style,
        .intensity = raw.intensity,
        .abi_version = raw.abi_version,
        .spell_id = raw.spell_id,
        .element_mask = raw.element_mask,
        .ability_category = static_cast<machine::FeedbackAbilityCategory>(raw.ability_category),
        .power = raw.power,
        .combo_step = raw.combo_step,
        .actor_slot = raw.actor_slot,
        .surface_type = static_cast<machine::FeedbackSurfaceType>(raw.surface_type),
        .aoe = raw.aoe != 0U,
        .boss_flag = raw.boss_flag != 0U,
        .damage_ratio = raw.damage_ratio,
    };
    return true;
}

void ResetFeedback() noexcept
{
    Bof3FeedbackReset();
}

} // namespace game
