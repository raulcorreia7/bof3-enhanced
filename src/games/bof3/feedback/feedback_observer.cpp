#include "games/bof3/feedback/feedback_observer.h"

#include "games/bof3/feedback/feedback_queue.h"
#include "games/bof3/hooks.h"
#include "games/bof3/listener.h"
#include "sdk/runtime/feedback.h"

#include <cstdarg>
#include <cstdint>

namespace bof3
{
namespace
{

static_assert(static_cast<int>(runtime::FeedbackCategory::Combat) == FB_CAT_COMBAT);
static_assert(static_cast<int>(runtime::FeedbackCategory::Field) == FB_CAT_FIELD);
static_assert(static_cast<int>(runtime::FeedbackCategory::Minigame) == FB_CAT_MINIGAME);
static_assert(static_cast<int>(runtime::FeedbackCategory::MenuUI) == FB_CAT_MENU_UI);
static_assert(static_cast<int>(runtime::FeedbackCategory::Mod) == FB_CAT_MOD);
static_assert(static_cast<int>(runtime::FeedbackCueID::Count) == FB_CUE_COUNT);
static_assert(static_cast<int>(runtime::FeedbackCueID::UIMasterEnroll) == FB_CUE_UI_MASTER_ENROLL);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Default) == FB_FLAVOR_DEFAULT);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Fire) == FB_FLAVOR_FIRE);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Frost) == FB_FLAVOR_FROST);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Electric) == FB_FLAVOR_ELECTRIC);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Earth) == FB_FLAVOR_EARTH);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Wind) == FB_FLAVOR_WIND);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Holy) == FB_FLAVOR_HOLY);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Psionic) == FB_FLAVOR_PSIONIC);
static_assert(static_cast<int>(runtime::FeedbackFlavor::Breath) == FB_FLAVOR_BREATH);
static_assert(static_cast<int>(runtime::FeedbackFlavor::HeavyVisual) == FB_FLAVOR_HEAVY_VISUAL);
static_assert(runtime::kFeedbackStyleFlavorMask == FB_STYLE_FLAVOR_MASK);
static_assert(runtime::kFeedbackFlagBoss == FB_FLAG_BOSS);
static_assert(runtime::kFeedbackFlagSevere == FB_FLAG_SEVERE);
static_assert(runtime::kFeedbackEventABIVersion == FB_EVENT_ABI_VERSION);
static_assert(static_cast<int>(runtime::FeedbackCueID::ParryBlock) == FB_CUE_PARRY_BLOCK);
static_assert(static_cast<int>(runtime::FeedbackCueID::Miss) == FB_CUE_MISS);
static_assert(static_cast<int>(runtime::FeedbackCueID::SpellImpact) == FB_CUE_SPELL_IMPACT);
static_assert(static_cast<int>(runtime::FeedbackCueID::DragonRevert) == FB_CUE_DRAGON_REVERT);
static_assert(static_cast<int>(runtime::FeedbackCueID::SuperComboStep) == FB_CUE_SUPER_COMBO_STEP);
static_assert(static_cast<int>(runtime::FeedbackCueID::FieldFootstep) == FB_CUE_FIELD_FOOTSTEP);
static_assert(static_cast<int>(runtime::FeedbackCueID::FieldDash) == FB_CUE_FIELD_DASH);
static_assert(static_cast<int>(runtime::FeedbackCueID::DoorWarp) == FB_CUE_DOOR_WARP);
static_assert(static_cast<int>(runtime::FeedbackCueID::CampInn) == FB_CUE_CAMP_INN);
static_assert(static_cast<int>(runtime::FeedbackCueID::FishingNibble) == FB_CUE_FISHING_NIBBLE);
static_assert(static_cast<int>(runtime::FeedbackAbilityCategory::Dragon) == FB_ABILITY_CAT_DRAGON);
static_assert(static_cast<int>(runtime::FeedbackSurfaceType::Snow) == FB_SURFACE_SNOW);

class FeedbackListener final : public IListener
{
public:
    std::int64_t OnHookValue(int id, std::int64_t value, std::va_list context) noexcept override
    {
        const std::uint32_t mask = Bof3FeedbackEnabledMask();
        if (mask == 0U)
        {
            return value;
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_COMBAT))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackBattleValue(id, value, copy);
            va_end(copy);
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_FIELD))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackFieldValue(id, value, copy);
            va_end(copy);
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_MINIGAME))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackMinigameValue(id, value, copy);
            va_end(copy);
        }
        return value;
    }

    int OnHookEvent(int id, std::va_list context) noexcept override
    {
        const std::uint32_t mask = Bof3FeedbackEnabledMask();
        if (mask == 0U)
        {
            return 0;
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_COMBAT))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackBattleEvent(id, copy);
            va_end(copy);
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_FIELD))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackFieldEvent(id, copy);
            va_end(copy);
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_MINIGAME))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackMinigameEvent(id, copy);
            va_end(copy);
        }
        if ((mask & (1U << static_cast<unsigned>(FB_CAT_MENU_UI))) != 0U)
        {
            std::va_list copy;
            va_copy(copy, context);
            Bof3FeedbackUIEvent(id, copy);
            va_end(copy);
        }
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
    HookSystem::BindListener(HookSlot::Observer, mask != 0U ? &FeedbackObserver() : nullptr);
}

bool PollFeedback(runtime::FeedbackEvent& out) noexcept
{
    const auto mask = Bof3FeedbackEnabledMask();
    if ((mask & runtime::kFeedbackMaskCombat) != 0U)
    {
        Bof3FeedbackBattlePoll();
    }
    if ((mask & runtime::kFeedbackMaskField) != 0U)
    {
        Bof3FeedbackFieldPoll();
    }
    Bof3FeedbackEvent raw{};
    if (!Bof3FeedbackPoll(&raw))
    {
        return false;
    }
    out = runtime::FeedbackEvent{
        .cue = static_cast<runtime::FeedbackCueID>(raw.cue),
        .category = static_cast<runtime::FeedbackCategory>(raw.category),
        .style = raw.style,
        .intensity = raw.intensity,
        .abi_version = raw.abi_version,
        .spell_id = raw.spell_id,
        .element_mask = raw.element_mask,
        .ability_category = static_cast<runtime::FeedbackAbilityCategory>(raw.ability_category),
        .power = raw.power,
        .combo_step = raw.combo_step,
        .actor_slot = raw.actor_slot,
        .surface_type = static_cast<runtime::FeedbackSurfaceType>(raw.surface_type),
        .aoe = raw.aoe != 0U,
        .boss_flag = raw.boss_flag != 0U,
        .damage_ratio = raw.damage_ratio,
        .screen_x = raw.screen_x,
        .screen_y = raw.screen_y,
        .origin_x = raw.origin_x,
        .origin_y = raw.origin_y,
        .status_mask = raw.status_mask,
        .form_genes = raw.form_genes,
    };
    return true;
}

void ResetFeedback() noexcept
{
    Bof3FeedbackReset();
}

} // namespace bof3
