#include "game/ability.h"
#include "game/encoding.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/records.h"
#include "game/state.h"

#include "../cheats/rewards.h"
#include "../formulas/encounter_tiers.h"
#include "audio/se.h"
#include "battle/records.h"
#include "common/util.h"
#include "feedback_queue.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "runtime/scaling_math.h"
#include "sys/sched.h" // NOLINT(misc-include-cleaner)

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <utility>

namespace
{

constexpr int64_t kLowHpDivisor = 4;
constexpr int kPartyMemberCount = 3;
constexpr int kMaxBattlerSlots = 11;
constexpr uint16_t kMaxEnemyHurtHp = 32767U;
constexpr uint16_t kEnemyMissingHp = 0xFFFFU;
constexpr uint32_t kBattleElementFromWeapon = 0xFFFFU;
constexpr uint32_t kElementMask16 = 0xFFFFU;
constexpr uint8_t kNoActorSlot = 0xFFU;
constexpr int kMaxComboStep = 255;
constexpr float kParryBlockIntensity = 0.55F;
constexpr float kMissIntensity = 0.25F;
constexpr float kDragonRevertIntensity = 0.80F;
constexpr float kIncomingMinIntensity = 0.25F;
constexpr float kDamageSqrtSpan = 0.75F;
constexpr float kIncomingSevereRatio = 0.40F;
constexpr float kOutgoingDamageFloorBase = 0.30F;
constexpr float kOutgoingDamageFloorSpan = 0.45F;
constexpr float kOutgoingDamageScale = 200.0F;
constexpr float kOutgoingMinIntensity = 0.30F;
constexpr float kSupportCastIntensity = 0.55F;
constexpr float kOffensiveCastBase = 0.65F;
constexpr float kOffensiveCastSpan = 0.35F;
constexpr float kOffensiveCastAoeBonus = 0.15F;
constexpr float kCastCostScale = 30.0F;
constexpr float kCastPowerScale = 100.0F;
constexpr uint8_t kSevereAbilityPower = 80U;
constexpr float kSuperComboBaseIntensity = 0.45F;
constexpr float kSuperComboStepIntensity = 0.08F;
constexpr float kEnemyHealIntensity = 0.8F;
constexpr float kTurnRegenHealIntensity = 0.6F;

enum BattleOutcome : std::uint8_t
{
    kBattleVictory = 1,
    kBattleDefeat = 2,
    kBattleEscape = 3,
};

int s_preemptive_emitted = 0;
int s_boss_roar_emitted = 0;
int s_last_level_char = -1;
int s_last_level_val = -1;
int s_super_combo_hits = 0;

float ClampIntensity(float value, float min_val)
{
    if (value < min_val)
    {
        return min_val;
    }
    if (value > 1.0F)
    {
        return 1.0F;
    }
    return value;
}

uint8_t BossFlag()
{
    if (g_Battle.boss_flags != 0)
    {
        return static_cast<uint8_t>(FB_FLAG_BOSS);
    }
    const bool has_boss_hook = g_Battle.boss_event_hook != nullptr;
    const int encounter = static_cast<int>(g_Battle.encounter);
    for (const auto& enemy : g_BattleEnemyBattlers)
    {
        if (enemy.type == GAME_NONE)
        {
            continue;
        }
        const auto tier =
            bof3::ClassifyEnemyEncounterTier(encounter, enemy.enemy_id.byte.type, has_boss_hook);
        if (runtime::detail::IsBossEncounterTier(tier))
        {
            return static_cast<uint8_t>(FB_FLAG_BOSS);
        }
    }
    return 0U;
}

uint8_t FlavorFromElementMask(uint32_t mask)
{
    if ((mask & ELEM_EARTH) != 0U)
    {
        return FB_FLAVOR_EARTH;
    }
    if ((mask & ELEM_FIRE) != 0U)
    {
        return FB_FLAVOR_FIRE;
    }
    if ((mask & ELEM_FROST) != 0U)
    {
        return FB_FLAVOR_FROST;
    }
    if ((mask & ELEM_ELECTRIC) != 0U)
    {
        return FB_FLAVOR_ELECTRIC;
    }
    if ((mask & ELEM_WIND) != 0U)
    {
        return FB_FLAVOR_WIND;
    }
    if ((mask & ELEM_HOLY) != 0U)
    {
        return FB_FLAVOR_HOLY;
    }
    if ((mask & (ELEM_PSIONIC | ELEM_STATUS | ELEM_DEATH)) != 0U)
    {
        return FB_FLAVOR_PSIONIC;
    }
    return FB_FLAVOR_DEFAULT;
}

bool IsBreathOrBeamAbility(int ability_id)
{
    if (ability_id >= ABILITY_WHELP_BREATH && ability_id <= ABILITY_SHADOW_BREATH)
    {
        return true;
    }
    if (ability_id >= ABILITY_AURA_BREATH && ability_id <= ABILITY_GAEAS_BREATH)
    {
        return true;
    }
    switch (ability_id)
    {
    case ABILITY_FIREBREATH:
    case ABILITY_ICEBREATH:
    case ABILITY_KAISER_BREATH:
    case ABILITY_DOOM_BREATH:
    case ABILITY_MAIN_CANNON:
    case ABILITY_EYE_BEAM:
        return true;
    default:
        return false;
    }
}

bool IsUltimateVisualAbility(int ability_id)
{
    switch (ability_id)
    {
    case ABILITY_METEOR_STRIKE:
    case ABILITY_METEOR_STRIKE_2:
    case ABILITY_RAGNAROK:
    case ABILITY_RAGNAROK_SKILL:
    case ABILITY_INFERNO:
    case ABILITY_INFERNO_SKILL:
    case ABILITY_BLIZZARD:
    case ABILITY_BLIZZARD_SKILL:
    case ABILITY_MYOLLNIR:
    case ABILITY_MYOLLNIR_SKILL:
    case ABILITY_QUAKE:
    case ABILITY_QUAKE_SKILL:
    case ABILITY_TSUNAMI:
    case ABILITY_HOLOCAUST:
    case ABILITY_LAVABURST:
    case ABILITY_CORONA:
        return true;
    default:
        return false;
    }
}

uint8_t ResolveAbilityFlavor(int ability_id, const volatile Ability& ab)
{
    const uint32_t elem_mask =
        static_cast<uint32_t>(ab.element) |
        ((ab.ability_flags & ABILITY_ELEMENT_DEATH) != 0 ? static_cast<uint32_t>(ELEM_DEATH) : 0U);
    if (const uint8_t elem_flavor = FlavorFromElementMask(elem_mask);
        elem_flavor != FB_FLAVOR_DEFAULT)
    {
        return elem_flavor;
    }
    if (IsBreathOrBeamAbility(ability_id))
    {
        return FB_FLAVOR_BREATH;
    }
    return IsUltimateVisualAbility(ability_id) ? static_cast<uint8_t>(FB_FLAVOR_HEAVY_VISUAL)
                                               : static_cast<uint8_t>(FB_FLAVOR_DEFAULT);
}

float ComputeCastIntensity(const volatile Ability& ab, bool is_support, bool is_aoe_nuke)
{
    if (is_support)
    {
        return kSupportCastIntensity;
    }
    const float cost_term = std::min(1.0F, static_cast<float>(ab.cost) / kCastCostScale);
    const float power_term = std::min(1.0F, static_cast<float>(ab.power) / kCastPowerScale);
    const float aoe_bonus = is_aoe_nuke ? kOffensiveCastAoeBonus : 0.0F;
    return ClampIntensity(kOffensiveCastBase +
                              (kOffensiveCastSpan * std::max(cost_term, power_term)) + aoe_bonus,
                          kOffensiveCastBase);
}

uint8_t ClassifyAbilityStyle(int ability_id, float& out_cast_intensity)
{
    out_cast_intensity = 1.0F;
    if (ability_id < 0 || ability_id >= ABILITY_COUNT)
    {
        return FB_FLAVOR_DEFAULT;
    }
    const volatile Ability& ab = g_Abilities[ability_id];
    const uint8_t flavor = ResolveAbilityFlavor(ability_id, ab);
    const uint8_t type_low = ab.type & 0x03U;
    const bool is_support = (type_low == ABILITY_TYPE_HEAL || type_low == ABILITY_TYPE_ASSIST);
    const bool is_aoe_nuke = ((ab.targeting_flags & ABILITY_TARGET_FLAG_ALL) != 0) && !is_support;
    const uint8_t flags = (is_aoe_nuke || ab.power >= kSevereAbilityPower)
                              ? static_cast<uint8_t>(FB_FLAG_SEVERE)
                              : static_cast<uint8_t>(0U);
    out_cast_intensity = ComputeCastIntensity(ab, is_support, is_aoe_nuke);
    return static_cast<uint8_t>(flavor | flags);
}

uint8_t ResolveHitStyle(uint32_t elem_mask)
{
    uint8_t style = FB_FLAVOR_DEFAULT;
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        float unused_cast = 1.0F;
        style = ClassifyAbilityStyle(g_Battle.action_id, unused_cast);
    }
    else if (elem_mask != 0U)
    {
        style = FlavorFromElementMask(elem_mask);
    }
    return static_cast<uint8_t>(style | BossFlag());
}

uint8_t ResolveAbilityCategory(int ability_id, const volatile Ability& ab)
{
    if (IsBreathOrBeamAbility(ability_id))
    {
        return FB_ABILITY_CAT_BREATH;
    }
    const uint8_t type_low = ab.type & 0x03U;
    if (type_low == ABILITY_TYPE_HEAL)
    {
        return FB_ABILITY_CAT_HEAL;
    }
    if (type_low == ABILITY_TYPE_ASSIST)
    {
        return (ab.element & (ELEM_STATUS | ELEM_PSIONIC)) != 0U ? FB_ABILITY_CAT_STATUS
                                                                 : FB_ABILITY_CAT_SUPPORT;
    }
    if (type_low == ABILITY_TYPE_ATTACK && ab.element == 0U && !IsUltimateVisualAbility(ability_id))
    {
        return FB_ABILITY_CAT_PHYSICAL;
    }
    return FB_ABILITY_CAT_OFFENSIVE;
}

void FillAbilityMetadata(int ability_id, Bof3FeedbackEvent& ev)
{
    if (ability_id < 0 || ability_id >= ABILITY_COUNT)
    {
        return;
    }
    const volatile Ability& ab = g_Abilities[ability_id];
    ev.spell_id = static_cast<uint16_t>(ability_id);
    uint32_t elem_mask =
        static_cast<uint32_t>(ab.element) |
        ((ab.ability_flags & ABILITY_ELEMENT_DEATH) != 0 ? static_cast<uint32_t>(ELEM_DEATH) : 0U);
    ev.element_mask = static_cast<uint16_t>(elem_mask & kElementMask16);
    ev.ability_category = ResolveAbilityCategory(ability_id, ab);
    ev.power = ab.power;
    const uint8_t type_low = ab.type & 0x03U;
    const bool is_support = (type_low == ABILITY_TYPE_HEAL || type_low == ABILITY_TYPE_ASSIST);
    ev.aoe = (((ab.targeting_flags & ABILITY_TARGET_FLAG_ALL) != 0) && !is_support) ? 1U : 0U;
}

void PushPartyHealEvent(int target, int old_hp)
{
    Bof3FeedbackEvent ev{};
    ev.cue = old_hp == 0 ? FB_CUE_REVIVE : FB_CUE_HEAL;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = 1.0F;
    ev.actor_slot = static_cast<uint8_t>(target);
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        FillAbilityMetadata(g_Battle.action_id, ev);
    }
    Bof3FeedbackPushRich(&ev);
}

void PushPartyOutcomeAfterHit(int target, int old_hp, int max_hp, int64_t value)
{
    if (value >= old_hp)
    {
        Bof3FeedbackEvent ko{};
        ko.cue = FB_CUE_PARTY_KO;
        ko.category = FB_CAT_COMBAT;
        ko.style = BossFlag();
        ko.intensity = 1.0F;
        ko.actor_slot = static_cast<uint8_t>(target);
        ko.boss_flag = BossFlag() != 0U ? 1U : 0U;
        Bof3FeedbackPushRich(&ko);
        return;
    }
    const int64_t remaining_hp = static_cast<int64_t>(old_hp) - value;
    if (remaining_hp > 0 && remaining_hp * kLowHpDivisor <= static_cast<int64_t>(max_hp))
    {
        Bof3FeedbackPush(FB_CUE_HEARTBEAT, FB_CAT_COMBAT, 1.0F);
    }
}

uint8_t ResolveTargetResistanceFlavor(int target, uint32_t elem_mask, bool& out_is_weakness)
{
    constexpr uint8_t kNeutralResistanceIndex = 5U;
    out_is_weakness = false;
    if (elem_mask == 0U || target < 0 || target >= kMaxBattlerSlots)
    {
        return FB_FLAVOR_DEFAULT;
    }
    const auto* resist = (target < kPartyMemberCount) ? g_Game.members[target].chr.stats.resistances
                                                      : ENEMY_COMBATANT(target).stats.resistances;

    struct ElemEntry
    {
        uint32_t bit;
        uint8_t res_index;
        uint8_t flavor;
    };

    constexpr ElemEntry kEntries[] = {
        {ELEM_FIRE, RES_INDEX_FIRE, FB_FLAVOR_FIRE},
        {ELEM_FROST, RES_INDEX_FROST, FB_FLAVOR_FROST},
        {ELEM_ELECTRIC, RES_INDEX_ELECTRIC, FB_FLAVOR_ELECTRIC},
        {ELEM_EARTH, RES_INDEX_EARTH, FB_FLAVOR_EARTH},
        {ELEM_WIND, RES_INDEX_WIND, FB_FLAVOR_WIND},
        {ELEM_HOLY, RES_INDEX_HOLY, FB_FLAVOR_HOLY},
        {ELEM_PSIONIC, RES_INDEX_PSIONIC, FB_FLAVOR_PSIONIC},
    };
    for (const auto& entry : kEntries)
    {
        if ((elem_mask & entry.bit) != 0U && resist[entry.res_index] < kNeutralResistanceIndex)
        {
            out_is_weakness = true;
            return entry.flavor;
        }
    }
    return FB_FLAVOR_DEFAULT;
}

uint32_t ActiveActionElementMask(uint32_t fallback_mask)
{
    if (fallback_mask != 0U)
    {
        return fallback_mask;
    }
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY && g_Battle.action_id >= 0 &&
        g_Battle.action_id < ABILITY_COUNT)
    {
        return static_cast<uint32_t>(g_Abilities[g_Battle.action_id].element);
    }
    return 0U;
}

uint8_t ApplyElementalHitFlavor(int target, uint32_t elem_mask, bool is_crit, uint8_t style)
{
    bool is_weakness = false;
    const uint8_t weak_flavor = ResolveTargetResistanceFlavor(target, elem_mask, is_weakness);
    if (weak_flavor != FB_FLAVOR_DEFAULT)
    {
        style = static_cast<uint8_t>((style & ~FB_STYLE_FLAVOR_MASK) | weak_flavor);
    }
    if (is_weakness || is_crit)
    {
        style |= FB_FLAG_SEVERE;
    }
    return style;
}

void HandlePartyHit(int target, int64_t value, bool is_crit, uint32_t elem_mask)
{
    const int old_hp = g_Game.members[target].chr.hp;
    if (value <= 0)
    {
        PushPartyHealEvent(target, old_hp);
        return;
    }

    const int max_hp = g_Game.members[target].chr.stats.max_hp;
    const float ratio =
        max_hp > 0 ? std::clamp(static_cast<float>(value) / static_cast<float>(max_hp), 0.0F, 1.0F)
                   : 1.0F;
    const uint32_t resolved_mask = ActiveActionElementMask(elem_mask);
    uint8_t style =
        ApplyElementalHitFlavor(target, resolved_mask, is_crit, ResolveHitStyle(resolved_mask));
    if (ratio >= kIncomingSevereRatio || value >= old_hp)
    {
        style |= FB_FLAG_SEVERE;
    }
    Bof3FeedbackEvent ev{};
    ev.cue = is_crit ? FB_CUE_INCOMING_CRIT : FB_CUE_INCOMING_HIT;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = ClampIntensity(kIncomingMinIntensity + (kDamageSqrtSpan * std::sqrt(ratio)),
                                  kIncomingMinIntensity);
    ev.element_mask = static_cast<uint16_t>(resolved_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.actor_slot = static_cast<uint8_t>(target);
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    ev.damage_ratio = ratio;
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        FillAbilityMetadata(g_Battle.action_id, ev);
    }
    Bof3FeedbackPushRich(&ev);
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        Bof3FeedbackEvent impact = ev;
        impact.cue = FB_CUE_SPELL_IMPACT;
        Bof3FeedbackPushRich(&impact);
    }
    PushPartyOutcomeAfterHit(target, old_hp, max_hp, value);
}

float ComputeEnemyHitIntensity(int target, int64_t value, bool& out_lethal, float& out_ratio)
{
    float intensity = kOutgoingDamageFloorBase +
                      (kOutgoingDamageFloorSpan *
                       std::min(1.0F, static_cast<float>(value) / kOutgoingDamageScale));
    out_lethal = false;
    out_ratio = 0.0F;
    if (target < kPartyMemberCount || target >= kMaxBattlerSlots)
    {
        return intensity;
    }
    const auto& enemy = ENEMY_COMBATANT(target);
    if (enemy.stats.max_hp > 0 && enemy.stats.max_hp != kEnemyMissingHp)
    {
        const float ratio = std::clamp(
            static_cast<float>(value) / static_cast<float>(enemy.stats.max_hp), 0.0F, 1.0F);
        out_ratio = ratio;
        intensity =
            std::max(intensity, kIncomingMinIntensity + (kDamageSqrtSpan * std::sqrt(ratio)));
    }
    out_lethal =
        enemy.hp > 0 && enemy.hp != kEnemyMissingHp && std::cmp_greater_equal(value, enemy.hp);
    return intensity;
}

void HandleOtherHit(int target, int64_t value, bool is_crit, uint32_t elem_mask)
{
    if (value <= 0)
    {
        Bof3FeedbackPush(FB_CUE_HEAL, FB_CAT_COMBAT, kEnemyHealIntensity);
        return;
    }
    bool lethal = false;
    float ratio = 0.0F;
    const float intensity = ComputeEnemyHitIntensity(target, value, lethal, ratio);
    const uint32_t resolved_mask = ActiveActionElementMask(elem_mask);
    uint8_t style =
        ApplyElementalHitFlavor(target, resolved_mask, is_crit, ResolveHitStyle(resolved_mask));
    if (lethal)
    {
        style |= FB_FLAG_SEVERE;
    }
    Bof3FeedbackEvent ev{};
    ev.cue = is_crit ? FB_CUE_OUTGOING_CRIT : FB_CUE_OUTGOING_HIT;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = ClampIntensity(intensity, kOutgoingMinIntensity);
    ev.element_mask = static_cast<uint16_t>(resolved_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.actor_slot = target >= 0 ? static_cast<uint8_t>(target) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    ev.damage_ratio = ratio;
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        FillAbilityMetadata(g_Battle.action_id, ev);
    }
    Bof3FeedbackPushRich(&ev);
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        Bof3FeedbackEvent impact = ev;
        impact.cue = FB_CUE_SPELL_IMPACT;
        Bof3FeedbackPushRich(&impact);
    }
}

int64_t ResolveHurtReactionDamage(int target, int64_t value)
{
    if (target >= 0 && target < kPartyMemberCount)
    {
        return (g_Game.members[target].u.turn.damage_flags.value & BATTLER_DAMAGE_HURT_REACTION) !=
                       0
                   ? g_Game.members[target].chr.hp
                   : value;
    }
    if (target >= kPartyMemberCount && target < kMaxBattlerSlots)
    {
        const auto& enemy = ENEMY_COMBATANT(target);
        if ((enemy.turn.damage_flags.value & BATTLER_DAMAGE_HURT_REACTION) != 0 &&
            enemy.hp <= kMaxEnemyHurtHp && enemy.hp != kEnemyMissingHp)
        {
            return enemy.hp;
        }
    }
    return value;
}

bool IsTargetDefending(int target)
{
    constexpr auto kDefendMask =
        BATTLER_DAMAGE_DEFENDING | BATTLER_DAMAGE_IMMUNE | BATTLER_DAMAGE_REPRISAL;
    if (target >= 0 && target < kPartyMemberCount)
    {
        return (g_Game.members[target].u.turn.damage_flags.value & kDefendMask) != 0;
    }
    if (target >= kPartyMemberCount && target < kMaxBattlerSlots)
    {
        return (ENEMY_COMBATANT(target).turn.damage_flags.value & kDefendMask) != 0;
    }
    return false;
}

void PushZeroDamageCue(int target, uint32_t elem_mask)
{
    const bool defending = IsTargetDefending(target);
    Bof3FeedbackEvent ev{};
    ev.cue = defending ? FB_CUE_PARRY_BLOCK : FB_CUE_MISS;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = defending ? kParryBlockIntensity : kMissIntensity;
    ev.element_mask = static_cast<uint16_t>(elem_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.actor_slot = target >= 0 ? static_cast<uint8_t>(target) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    Bof3FeedbackPushRich(&ev);
}

void HandleDamageHook(int64_t value, va_list context)
{
    if (g_Battle.action_type != BATTLE_ACTION_ATTACK)
    {
        return;
    }
    const int attacker = va_arg(context, int);
    (void)attacker;
    const int target = va_arg(context, int);
    const int raw_element = va_arg(context, int);
    const uint32_t elem_mask =
        (raw_element >= 0 && std::cmp_not_equal(raw_element, kBattleElementFromWeapon))
            ? static_cast<uint32_t>(raw_element)
            : 0U;
    value = ResolveHurtReactionDamage(target, value);
    if (value == 0)
    {
        PushZeroDamageCue(target, elem_mask);
        return;
    }
    const bool is_crit = (g_Battle.flags & BATTLE_STATE_CRITICAL) != 0;
    if (target >= 0 && target < kPartyMemberCount)
    {
        HandlePartyHit(target, value, is_crit, elem_mask);
        return;
    }
    HandleOtherHit(target, value, is_crit, elem_mask);
}

void HandleHitHp(int64_t value, va_list context)
{
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY && g_Battle.action_id == ABILITY_SUPER_COMBO)
    {
        s_super_combo_hits = 0;
    }
    const int target = va_arg(context, int);
    if (value == 0)
    {
        return;
    }
    const bool is_crit =
        ((g_Battle.flags & BATTLE_STATE_CRITICAL) != 0) || Rewards_ConsumeLastSpellCrit();
    const uint32_t elem_mask = ActiveActionElementMask(0U);
    if (target >= 0 && target < kPartyMemberCount)
    {
        HandlePartyHit(target, value, is_crit, elem_mask);
        return;
    }
    HandleOtherHit(target, value, is_crit, elem_mask);
}

void HandleTurnRegen(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    if (slot < 0 || slot >= kPartyMemberCount)
    {
        return;
    }
    if (value > 0)
    {
        Bof3FeedbackPush(FB_CUE_POISON_TICK, FB_CAT_COMBAT, 1.0F);
    }
    else if (value < 0)
    {
        Bof3FeedbackPush(FB_CUE_HEAL, FB_CAT_COMBAT, kTurnRegenHealIntensity);
    }
}

void HandleLevelUp(va_list context)
{
    const int char_id = va_arg(context, int);
    const int level = va_arg(context, int);
    if (char_id == s_last_level_char && level == s_last_level_val)
    {
        return;
    }
    s_last_level_char = char_id;
    s_last_level_val = level;
    Bof3FeedbackPush(FB_CUE_LEVEL_UP, FB_CAT_COMBAT, 1.0F);
}

void EmitBossRoar()
{
    if (s_boss_roar_emitted != 0)
    {
        return;
    }
    s_boss_roar_emitted = 1;
    Bof3FeedbackPush(FB_CUE_BOSS_ROAR, FB_CAT_COMBAT, 1.0F);
}

void HandleAbilityUse(va_list context)
{
    const int caster = va_arg(context, int);
    const int target = va_arg(context, int);
    (void)target;
    const int ability_id = va_arg(context, int);
    if (caster == HOOK_USER_FIELD || g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    if (ability_id >= 0 && ability_id < ABILITY_COUNT &&
        (g_AbilityTraits[ability_id].mask & BATTLE_ABILITY_ATTACK_POSE) != 0)
    {
        return;
    }
    float cast_intensity = 1.0F;
    const auto style =
        static_cast<uint8_t>(ClassifyAbilityStyle(ability_id, cast_intensity) | BossFlag());
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_SPELL_CAST;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = cast_intensity;
    ev.actor_slot = caster >= 0 ? static_cast<uint8_t>(caster) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillAbilityMetadata(ability_id, ev);
    Bof3FeedbackPushRich(&ev);
}

void HandleEscapeResult(va_list context)
{
    const int escaped = va_arg(context, int);
    Bof3FeedbackPush(escaped != 0 ? FB_CUE_ESCAPE_SUCCESS : FB_CUE_ESCAPE_FAIL, FB_CAT_COMBAT,
                     1.0F);
}

void HandleBattleEnd(va_list context)
{
    const int outcome = va_arg(context, int);
    switch (outcome)
    {
    case kBattleVictory:
        Bof3FeedbackPushStyled(FB_CUE_VICTORY, FB_CAT_COMBAT, 1.0F, BossFlag());
        break;
    case kBattleDefeat:
        Bof3FeedbackPush(FB_CUE_DEFEAT, FB_CAT_COMBAT, 1.0F);
        break;
    case kBattleEscape:
        Bof3FeedbackPush(FB_CUE_ESCAPE_SUCCESS, FB_CAT_COMBAT, 1.0F);
        break;
    default:
        break;
    }
    Bof3FeedbackBattleReset();
}

} // namespace

void Bof3FeedbackBattleReset(void)
{
    s_preemptive_emitted = 0;
    s_boss_roar_emitted = 0;
    s_last_level_char = -1;
    s_last_level_val = -1;
    s_super_combo_hits = 0;
}

void Bof3FeedbackBattleValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_DAMAGE:
        HandleDamageHook(value, context);
        break;
    case HOOK_HIT_HP:
        HandleHitHp(value, context);
        break;
    case HOOK_TURN_REGEN_HP:
    case HOOK_TURN_REGEN_AP:
        HandleTurnRegen(value, context);
        break;
    case HOOK_STATUS_HIT:
        if (value == 0)
        {
            Bof3FeedbackPush(FB_CUE_STATUS_INFLICT, FB_CAT_COMBAT, 1.0F);
        }
        break;
    case HOOK_STATUS_RECOVERY:
        if (value != 0)
        {
            Bof3FeedbackPush(FB_CUE_STATUS_RECOVER, FB_CAT_COMBAT, 1.0F);
        }
        break;
    case HOOK_PREEMPTIVE_TURN:
        if (value != 0 && s_preemptive_emitted == 0)
        {
            s_preemptive_emitted = 1;
            Bof3FeedbackPush(FB_CUE_PREEMPTIVE, FB_CAT_COMBAT, 1.0F);
        }
        break;
    case HOOK_LEVEL_UP:
        HandleLevelUp(context);
        break;
    default:
        break;
    }
}

void HandleEnemiesReady(va_list context)
{
    const int encounter = va_arg(context, int);
    if (encounter != 0 || g_Battle.boss_flags != 0)
    {
        EmitBossRoar();
    }
}

void HandleSuperComboSe(va_list context)
{
    const int se_id = va_arg(context, int);
    if (g_GameMode == GAME_MODE_BATTLE && g_Battle.action_type == BATTLE_ACTION_ABILITY &&
        g_Battle.action_id == ABILITY_SUPER_COMBO &&
        static_cast<unsigned>(se_id) == EMI_SE_ID(SND_BANK_COMMON, 1))
    {
        ++s_super_combo_hits;
        const float intensity =
            ClampIntensity(kSuperComboBaseIntensity + (kSuperComboStepIntensity *
                                                       static_cast<float>(s_super_combo_hits - 1)),
                           kSuperComboBaseIntensity);
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_OUTGOING_HIT;
        ev.category = FB_CAT_COMBAT;
        ev.style = BossFlag();
        ev.intensity = intensity;
        ev.spell_id = static_cast<uint16_t>(ABILITY_SUPER_COMBO);
        ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
        ev.combo_step = static_cast<uint8_t>(std::min(s_super_combo_hits, kMaxComboStep));
        ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
        Bof3FeedbackPushRich(&ev);
        Bof3FeedbackEvent step_ev = ev;
        step_ev.cue = FB_CUE_SUPER_COMBO_STEP;
        Bof3FeedbackPushRich(&step_ev);
    }
}

void HandleFormChange(va_list context)
{
    const int slot = va_arg(context, int);
    const bool reverting =
        slot >= 0 && slot < kPartyMemberCount &&
        (g_Game.members[slot].u.turn.action_flags.value & BATTLER_ACTION_DRAGON_FORM) != 0;
    Bof3FeedbackEvent ev{};
    ev.cue = reverting ? FB_CUE_DRAGON_REVERT : FB_CUE_DRAGON_SHIFT;
    ev.category = FB_CAT_COMBAT;
    ev.style = static_cast<uint8_t>(static_cast<uint8_t>(FB_FLAVOR_BREATH) |
                                    static_cast<uint8_t>(FB_FLAG_SEVERE) | BossFlag());
    ev.intensity = reverting ? kDragonRevertIntensity : 1.0F;
    ev.ability_category = FB_ABILITY_CAT_DRAGON;
    ev.actor_slot = slot >= 0 ? static_cast<uint8_t>(slot) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    Bof3FeedbackPushRich(&ev);
}

void Bof3FeedbackBattleEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_BATTLE_BEFORE:
        Bof3FeedbackBattleReset();
        Bof3FeedbackPush(FB_CUE_ENCOUNTER, FB_CAT_FIELD, 1.0F);
        break;
    case HOOK_ENEMIES_READY:
        HandleEnemiesReady(context);
        break;
    case HOOK_BATTLE_START:
        Bof3FeedbackBattleReset();
        Bof3FeedbackPushStyled(FB_CUE_BATTLE_START, FB_CAT_COMBAT, 1.0F, BossFlag());
        if (g_Battle.boss_flags != 0)
        {
            EmitBossRoar();
        }
        break;
    case HOOK_ABILITY_USE:
        HandleAbilityUse(context);
        break;
    case HOOK_FORM_CHANGE:
        HandleFormChange(context);
        break;
    case HOOK_ENEMY_DEFEATED:
        Bof3FeedbackPushStyled(FB_CUE_ENEMY_DEFEAT, FB_CAT_COMBAT, 1.0F,
                               g_Battle.boss_flags != 0 ? (FB_FLAG_BOSS | FB_FLAG_SEVERE) : 0U);
        break;
    case HOOK_ESCAPE_RESULT:
        HandleEscapeResult(context);
        break;
    case HOOK_BATTLE_END:
        HandleBattleEnd(context);
        break;
    case HOOK_SE_PLAY:
        HandleSuperComboSe(context);
        break;
    default:
        break;
    }
}
