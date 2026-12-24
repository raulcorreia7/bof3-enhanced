#include "game/ability.h"
#include "game/encoding.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

extern "C" uint16_t NativeActiveBattleMagicAbilityID(void);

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
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <optional>
#include <span>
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
constexpr uint8_t kAbilityTypeMask = 0x03U;
constexpr uint8_t kBattleActorCastMode = 7U;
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
int s_early_cast_round = -1;
int s_early_cast_actor = -1;
int s_early_cast_action_id = -1;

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

constexpr std::array<int, 16> kUltimateVisualAbilities = {
    ABILITY_METEOR_STRIKE, ABILITY_METEOR_STRIKE_2, ABILITY_RAGNAROK,  ABILITY_RAGNAROK_SKILL,
    ABILITY_INFERNO,       ABILITY_INFERNO_SKILL,   ABILITY_BLIZZARD,  ABILITY_BLIZZARD_SKILL,
    ABILITY_MYOLLNIR,      ABILITY_MYOLLNIR_SKILL,  ABILITY_QUAKE,     ABILITY_QUAKE_SKILL,
    ABILITY_TSUNAMI,       ABILITY_HOLOCAUST,       ABILITY_LAVABURST, ABILITY_CORONA,
};

bool IsUltimateVisualAbility(int ability_id)
{
    const std::span<const int> table{kUltimateVisualAbilities};
    return std::ranges::find(table, ability_id) != table.end();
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

uint8_t ClassifyAbilityStyle(int ability_id, float* out_cast_intensity = nullptr)
{
    if (out_cast_intensity != nullptr)
    {
        *out_cast_intensity = 1.0F;
    }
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
    if (out_cast_intensity != nullptr)
    {
        *out_cast_intensity = ComputeCastIntensity(ab, is_support, is_aoe_nuke);
    }
    return static_cast<uint8_t>(flavor | flags);
}

uint8_t ResolveHitStyle(uint32_t elem_mask)
{
    uint8_t style = FB_FLAVOR_DEFAULT;
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        style = ClassifyAbilityStyle(g_Battle.action_id);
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

constexpr int16_t kValidMinScreenX = -64;
constexpr int16_t kValidMaxScreenX = 384;
constexpr int16_t kValidMaxScreenY = 260;
constexpr int16_t kPartyAnchorOffsetY = 14;
constexpr int16_t kEnemyAnchorOffsetY = 16;

bool IsValidScreenPos(int16_t x, int16_t y) noexcept
{
    return (x != 0 || y != 0) && x > kValidMinScreenX && x < kValidMaxScreenX && y > 0 &&
           y < kValidMaxScreenY;
}

bool AssignBattlerAnchor(int16_t x, int16_t y, int16_t offset_y, int16_t& out_x,
                         int16_t& out_y) noexcept
{
    if (!IsValidScreenPos(x, y))
    {
        return false;
    }
    out_x = x;
    out_y = static_cast<int16_t>(y - offset_y);
    return true;
}

bool IsActiveEnemyForAnchor(const EnemyBattler& eb) noexcept
{
    return (eb.header.flags & ACTOR_FLAG_IN_USE) != 0U && eb.type != GAME_NONE &&
           (eb.status & STATUS_KO) == 0U && IsValidScreenPos(eb.screen_x, eb.screen_y);
}

bool IsActivePartyForAnchor(const PartyMember& pm) noexcept
{
    return (pm.header.flags & PARTY_MEMBER_FLAG_OCCUPIED) != 0U &&
           (pm.chr.status & STATUS_KO) == 0U &&
           IsValidScreenPos(pm.screen_x.signed_value, pm.screen_y.signed_value);
}

struct ScreenPoint
{
    int16_t x = 0;
    int16_t y = 0;
};

struct AnchorAccumulator
{
    int sum_x = 0;
    int sum_y = 0;
    int count = 0;

    void Add(ScreenPoint point, int16_t offset_y) noexcept
    {
        sum_x += point.x;
        sum_y += point.y - offset_y;
        ++count;
    }

    [[nodiscard]] std::optional<ScreenPoint> Centroid() const noexcept
    {
        if (count == 0)
        {
            return std::nullopt;
        }
        return ScreenPoint{static_cast<int16_t>(sum_x / count),
                           static_cast<int16_t>(sum_y / count)};
    }
};

enum class BattleSide : uint8_t
{
    Party,
    Enemies,
};

std::optional<ScreenPoint> SideCentroid(BattleSide side) noexcept
{
    AnchorAccumulator acc{};
    if (side == BattleSide::Enemies)
    {
        for (const EnemyBattler& eb : g_BattleEnemyBattlers)
        {
            if (IsActiveEnemyForAnchor(eb))
            {
                acc.Add({eb.screen_x, eb.screen_y}, kEnemyAnchorOffsetY);
            }
        }
    }
    else
    {
        for (const PartyMember& pm : g_Game.members)
        {
            if (IsActivePartyForAnchor(pm))
            {
                acc.Add({pm.screen_x.signed_value, pm.screen_y.signed_value}, kPartyAnchorOffsetY);
            }
        }
    }
    return acc.Centroid();
}

BattleSide FallbackSideForSlot(int slot, bool is_target) noexcept
{
    if (slot >= 0 && slot < kMaxBattlerSlots)
    {
        return slot >= kPartyMemberCount ? BattleSide::Enemies : BattleSide::Party;
    }
    const bool enemy = is_target ? (g_Battle.active_battler < kPartyMemberCount)
                                 : (g_Battle.active_battler >= kPartyMemberCount);
    return enemy ? BattleSide::Enemies : BattleSide::Party;
}

void FillBattlerPos(int slot, int16_t& out_x, int16_t& out_y, bool is_target) noexcept
{
    if (slot >= 0 && slot < kPartyMemberCount &&
        AssignBattlerAnchor(g_Game.members[slot].screen_x.signed_value,
                            g_Game.members[slot].screen_y.signed_value, kPartyAnchorOffsetY, out_x,
                            out_y))
    {
        return;
    }
    if (slot >= kPartyMemberCount && slot < kMaxBattlerSlots)
    {
        const auto& eb = g_BattleEnemyBattlers[slot - kPartyMemberCount];
        if (AssignBattlerAnchor(eb.screen_x, eb.screen_y, kEnemyAnchorOffsetY, out_x, out_y))
        {
            return;
        }
    }
    const int16_t fx = is_target ? g_Battle.target_screen_x : g_Battle.active_screen_x;
    const int16_t fy = is_target ? g_Battle.target_screen_y : g_Battle.active_screen_y;
    if (AssignBattlerAnchor(fx, fy, kPartyAnchorOffsetY, out_x, out_y))
    {
        return;
    }
    if (const auto centroid = SideCentroid(FallbackSideForSlot(slot, is_target)))
    {
        out_x = centroid->x;
        out_y = centroid->y;
    }
}

void PushSideAnchoredCue(uint16_t cue, uint8_t category, float intensity, uint8_t style,
                         bool enemies) noexcept
{
    Bof3FeedbackEvent ev{};
    ev.cue = cue;
    ev.category = category;
    ev.style = style;
    ev.intensity = intensity;
    ev.actor_slot = kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    ev.screen_x = FB_COORD_UNSET;
    ev.screen_y = FB_COORD_UNSET;
    ev.origin_x = FB_COORD_UNSET;
    ev.origin_y = FB_COORD_UNSET;
    if (const auto centroid = SideCentroid(enemies ? BattleSide::Enemies : BattleSide::Party))
    {
        ev.screen_x = centroid->x;
        ev.screen_y = centroid->y;
        ev.origin_x = centroid->x;
        ev.origin_y = centroid->y;
    }
    Bof3FeedbackPushRich(&ev);
}

void FillEventCoords(Bof3FeedbackEvent& ev, int target_slot, int origin_slot) noexcept
{
    ev.screen_x = FB_COORD_UNSET;
    ev.screen_y = FB_COORD_UNSET;
    ev.origin_x = FB_COORD_UNSET;
    ev.origin_y = FB_COORD_UNSET;
    FillBattlerPos(target_slot, ev.screen_x, ev.screen_y, true);
    FillBattlerPos(origin_slot, ev.origin_x, ev.origin_y, false);
}

int CurrentRetailAbilityId() noexcept
{
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY && g_Battle.action_id >= 0 &&
        g_Battle.action_id < ABILITY_COUNT)
    {
        return g_Battle.action_id;
    }
    const uint16_t bm_ab = NativeActiveBattleMagicAbilityID();
    return (bm_ab > 0U && bm_ab < ABILITY_COUNT) ? static_cast<int>(bm_ab) : -1;
}

void PushPartyHealEvent(int target, int old_hp)
{
    Bof3FeedbackEvent ev{};
    ev.cue = old_hp == 0 ? FB_CUE_REVIVE : FB_CUE_HEAL;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = 1.0F;
    ev.actor_slot = static_cast<uint8_t>(target);
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, target, g_Battle.active_battler);
    if (const int ab_id = CurrentRetailAbilityId(); ab_id >= 0)
    {
        FillAbilityMetadata(ab_id, ev);
    }
    Bof3FeedbackPushRich(&ev);
}

bool SurvivedWithWillpower(int target, int old_hp, int64_t value) noexcept
{
    const auto& member = g_Game.members[target];
    if ((member.u.turn.damage_flags.value & BATTLER_DAMAGE_WILLPOWER_SURVIVED) != 0U)
    {
        return true;
    }
    const uint32_t act_flags = member.u.turn.action_flags.value;
    const bool can_willpower =
        (act_flags & (BATTLER_ACTION_DRAGON_FORM_QUEUED | BATTLER_ACTION_DRAGON_FORM)) == 0U;
    return value >= old_hp && old_hp > 0 && can_willpower &&
           (value - static_cast<int64_t>(old_hp)) < static_cast<int64_t>(member.chr.willpower);
}

void PushPartyOutcomeAfterHit(int target, int old_hp, int max_hp, int64_t value)
{
    const bool willpower = SurvivedWithWillpower(target, old_hp, value);
    if (value >= old_hp && !willpower)
    {
        Bof3FeedbackEvent ko{};
        ko.cue = FB_CUE_PARTY_KO;
        ko.category = FB_CAT_COMBAT;
        ko.style = BossFlag();
        ko.intensity = 1.0F;
        ko.actor_slot = static_cast<uint8_t>(target);
        ko.boss_flag = BossFlag() != 0U ? 1U : 0U;
        FillEventCoords(ko, target, target);
        Bof3FeedbackPushRich(&ko);
        return;
    }
    const int64_t remaining_hp = static_cast<int64_t>(old_hp) - value;
    if (willpower ||
        (remaining_hp > 0 && remaining_hp * kLowHpDivisor <= static_cast<int64_t>(max_hp)))
    {
        Bof3FeedbackEvent hb{};
        hb.cue = FB_CUE_HEARTBEAT;
        hb.category = FB_CAT_COMBAT;
        hb.intensity = 1.0F;
        hb.actor_slot = static_cast<uint8_t>(target);
        hb.status_mask = willpower ? 1U : 0U;
        hb.boss_flag = BossFlag() != 0U ? 1U : 0U;
        FillEventCoords(hb, target, target);
        Bof3FeedbackPushRich(&hb);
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
    if (const int ab_id = CurrentRetailAbilityId(); ab_id >= 0)
    {
        const volatile Ability& ab = g_Abilities[ab_id];
        return static_cast<uint32_t>(ab.element) |
               ((ab.ability_flags & ABILITY_ELEMENT_DEATH) != 0 ? static_cast<uint32_t>(ELEM_DEATH)
                                                                : 0U);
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

struct HitFeedback
{
    int attacker = -1;
    int target = -1;
    int64_t damage = 0;
    uint32_t element_mask = 0;
    bool is_crit = false;
};

void EmitPartyHitFeedback(const HitFeedback& hit)
{
    const int old_hp = g_Game.members[hit.target].chr.hp;
    if (hit.damage <= 0)
    {
        PushPartyHealEvent(hit.target, old_hp);
        return;
    }

    const int max_hp = g_Game.members[hit.target].chr.stats.max_hp;
    const float ratio =
        max_hp > 0
            ? std::clamp(static_cast<float>(hit.damage) / static_cast<float>(max_hp), 0.0F, 1.0F)
            : 1.0F;
    const uint32_t resolved_mask = ActiveActionElementMask(hit.element_mask);
    uint8_t style = ApplyElementalHitFlavor(hit.target, resolved_mask, hit.is_crit,
                                            ResolveHitStyle(resolved_mask));
    if (ratio >= kIncomingSevereRatio || hit.damage >= old_hp)
    {
        style |= FB_FLAG_SEVERE;
    }
    Bof3FeedbackEvent ev{};
    ev.cue = hit.is_crit ? FB_CUE_INCOMING_CRIT : FB_CUE_INCOMING_HIT;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = ClampIntensity(kIncomingMinIntensity + (kDamageSqrtSpan * std::sqrt(ratio)),
                                  kIncomingMinIntensity);
    ev.element_mask = static_cast<uint16_t>(resolved_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.actor_slot = static_cast<uint8_t>(hit.target);
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    ev.damage_ratio = ratio;
    FillEventCoords(ev, hit.target,
                    hit.attacker >= 0 ? hit.attacker : static_cast<int>(g_Battle.active_battler));
    const int party_hit_ab = CurrentRetailAbilityId();
    if (party_hit_ab >= 0)
    {
        FillAbilityMetadata(party_hit_ab, ev);
    }
    Bof3FeedbackPushRich(&ev);
    if (party_hit_ab >= 0)
    {
        Bof3FeedbackEvent impact = ev;
        impact.cue = FB_CUE_SPELL_IMPACT;
        Bof3FeedbackPushRich(&impact);
    }
    PushPartyOutcomeAfterHit(hit.target, old_hp, max_hp, hit.damage);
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

void EmitEnemyHitFeedback(const HitFeedback& hit)
{
    const int origin = hit.attacker >= 0 ? hit.attacker : static_cast<int>(g_Battle.active_battler);
    if (hit.damage <= 0)
    {
        Bof3FeedbackEvent heal{};
        heal.cue = FB_CUE_HEAL;
        heal.category = FB_CAT_COMBAT;
        heal.intensity = kEnemyHealIntensity;
        heal.actor_slot = hit.target >= 0 ? static_cast<uint8_t>(hit.target) : kNoActorSlot;
        heal.boss_flag = BossFlag() != 0U ? 1U : 0U;
        FillEventCoords(heal, hit.target, origin);
        Bof3FeedbackPushRich(&heal);
        return;
    }
    bool lethal = false;
    float ratio = 0.0F;
    const float intensity = ComputeEnemyHitIntensity(hit.target, hit.damage, lethal, ratio);
    const uint32_t resolved_mask = ActiveActionElementMask(hit.element_mask);
    uint8_t style = ApplyElementalHitFlavor(hit.target, resolved_mask, hit.is_crit,
                                            ResolveHitStyle(resolved_mask));
    if (lethal)
    {
        style |= FB_FLAG_SEVERE;
    }
    Bof3FeedbackEvent ev{};
    ev.cue = hit.is_crit ? FB_CUE_OUTGOING_CRIT : FB_CUE_OUTGOING_HIT;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = ClampIntensity(intensity, kOutgoingMinIntensity);
    ev.element_mask = static_cast<uint16_t>(resolved_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.actor_slot = hit.target >= 0 ? static_cast<uint8_t>(hit.target) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    ev.damage_ratio = ratio;
    FillEventCoords(ev, hit.target, origin);
    const int other_hit_ab = CurrentRetailAbilityId();
    if (other_hit_ab >= 0)
    {
        FillAbilityMetadata(other_hit_ab, ev);
    }
    Bof3FeedbackPushRich(&ev);
    if (other_hit_ab >= 0)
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

void EmitZeroDamageFeedback(const HitFeedback& hit)
{
    const bool defending = IsTargetDefending(hit.target);
    Bof3FeedbackEvent ev{};
    ev.cue = defending ? FB_CUE_PARRY_BLOCK : FB_CUE_MISS;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = defending ? kParryBlockIntensity : kMissIntensity;
    ev.element_mask = static_cast<uint16_t>(hit.element_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.actor_slot = hit.target >= 0 ? static_cast<uint8_t>(hit.target) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, hit.target,
                    hit.attacker >= 0 ? hit.attacker : static_cast<int>(g_Battle.active_battler));
    Bof3FeedbackPushRich(&ev);
}

uint32_t ResolveDamageElementMask(int attacker, int raw_element) noexcept
{
    if (raw_element < 0)
    {
        return 0U;
    }
    if (!std::cmp_equal(raw_element, kBattleElementFromWeapon))
    {
        return static_cast<uint32_t>(raw_element);
    }
    if (attacker < 0 || attacker >= kPartyMemberCount)
    {
        return 0U;
    }
    const uint8_t wid = g_Game.members[attacker].chr.equip.weapon;
    return (wid < WEAPON_COUNT) ? static_cast<uint32_t>(g_Weapons[wid].element) : 0U;
}

void HandleDamageHook(int64_t value, va_list context)
{
    if (g_Battle.action_type != BATTLE_ACTION_ATTACK)
    {
        return;
    }
    const int attacker = va_arg(context, int);
    const int target = va_arg(context, int);
    const int raw_element = va_arg(context, int);
    const uint32_t elem_mask = ResolveDamageElementMask(attacker, raw_element);
    value = ResolveHurtReactionDamage(target, value);
    const HitFeedback hit{.attacker = attacker,
                          .target = target,
                          .damage = value,
                          .element_mask = elem_mask,
                          .is_crit = (g_Battle.flags & BATTLE_STATE_CRITICAL) != 0};
    if (value == 0)
    {
        EmitZeroDamageFeedback(hit);
        return;
    }
    if (target >= 0 && target < kPartyMemberCount)
    {
        EmitPartyHitFeedback(hit);
        return;
    }
    EmitEnemyHitFeedback(hit);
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
    const HitFeedback hit{
        .target = target, .damage = value, .element_mask = elem_mask, .is_crit = is_crit};
    if (target >= 0 && target < kPartyMemberCount)
    {
        EmitPartyHitFeedback(hit);
        return;
    }
    EmitEnemyHitFeedback(hit);
}

void HandleTurnRegen(int hook_id, int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    if (slot < 0 || slot >= kPartyMemberCount)
    {
        return;
    }
    if (value > 0)
    {
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_POISON_TICK;
        ev.category = FB_CAT_COMBAT;
        ev.intensity = 1.0F;
        ev.actor_slot = static_cast<uint8_t>(slot);
        ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
        FillEventCoords(ev, slot, slot);
        Bof3FeedbackPushRich(&ev);
    }
    else if (value < 0)
    {
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_HEAL;
        ev.category = FB_CAT_COMBAT;
        ev.intensity = kTurnRegenHealIntensity;
        ev.actor_slot = static_cast<uint8_t>(slot);
        ev.status_mask = (hook_id == HOOK_TURN_REGEN_AP) ? 2U : 0U;
        ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
        FillEventCoords(ev, slot, slot);
        Bof3FeedbackPushRich(&ev);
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
    int match_slot = -1;
    for (int s = 0; s < kPartyMemberCount; ++s)
    {
        if (std::cmp_equal(g_Game.members[s].chr.character_id, char_id))
        {
            match_slot = s;
            break;
        }
    }
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_LEVEL_UP;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = 1.0F;
    ev.actor_slot = match_slot >= 0 ? static_cast<uint8_t>(match_slot) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, match_slot, match_slot);
    Bof3FeedbackPushRich(&ev);
}

void EmitBossRoar()
{
    if (s_boss_roar_emitted != 0)
    {
        return;
    }
    s_boss_roar_emitted = 1;
    PushSideAnchoredCue(FB_CUE_BOSS_ROAR, FB_CAT_COMBAT, 1.0F, 0U, true);
}

uint8_t ResolveSlotOrNone(int slot) noexcept
{
    return (slot >= 0 && slot < kMaxBattlerSlots) ? static_cast<uint8_t>(slot) : kNoActorSlot;
}

void EmitAssistReceiverCue(const Bof3FeedbackEvent& ev, uint16_t cue, int ability_id, int caster,
                           int resolved_target)
{
    const bool is_assist = ability_id >= 0 && ability_id < ABILITY_COUNT &&
                           (g_Abilities[ability_id].type & kAbilityTypeMask) == ABILITY_TYPE_ASSIST;
    if (cue != FB_CUE_SPELL_CAST || !is_assist || resolved_target == caster)
    {
        return;
    }
    Bof3FeedbackEvent recv = ev;
    recv.cue = FB_CUE_SPELL_IMPACT;
    recv.actor_slot = ResolveSlotOrNone(resolved_target);
    Bof3FeedbackPushRich(&recv);
}

void PushAbilityCastFeedback(int caster, int target, int ability_id, uint16_t cue)
{
    float cast_intensity = 1.0F;
    const auto style =
        static_cast<uint8_t>(ClassifyAbilityStyle(ability_id, &cast_intensity) | BossFlag());
    Bof3FeedbackEvent ev{};
    ev.cue = cue;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = cast_intensity;
    ev.actor_slot = caster >= 0 ? static_cast<uint8_t>(caster) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    const int resolved_target =
        (target >= 0 && target < kMaxBattlerSlots) ? target : static_cast<int>(g_Battle.target);
    if (cue == FB_CUE_SPELL_IMPACT)
    {
        ev.actor_slot = ResolveSlotOrNone(resolved_target);
    }
    FillEventCoords(ev, resolved_target, caster);
    FillAbilityMetadata(ability_id, ev);
    Bof3FeedbackPushRich(&ev);
    EmitAssistReceiverCue(ev, cue, ability_id, caster, resolved_target);
}

void HandleAbilityUse(va_list context)
{
    const int caster = va_arg(context, int);
    const int target = va_arg(context, int);
    const int ability_id = va_arg(context, int);
    if (caster == HOOK_USER_FIELD || g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    const bool already_emitted_early =
        (std::cmp_equal(s_early_cast_round, g_Battle.round) && s_early_cast_actor == caster &&
         s_early_cast_action_id == ability_id);
    const bool is_assist = ability_id >= 0 && ability_id < ABILITY_COUNT &&
                           (g_Abilities[ability_id].type & kAbilityTypeMask) == ABILITY_TYPE_ASSIST;
    if (ability_id >= 0 && ability_id < ABILITY_COUNT &&
        (g_AbilityTraits[ability_id].mask & BATTLE_ABILITY_ATTACK_POSE) != 0 && !is_assist)
    {
        return;
    }
    if (already_emitted_early)
    {
        if (is_assist)
        {
            PushAbilityCastFeedback(caster, target, ability_id, FB_CUE_SPELL_IMPACT);
        }
        return;
    }
    PushAbilityCastFeedback(caster, target, ability_id, FB_CUE_SPELL_CAST);
}

void HandleEscapeResult(va_list context)
{
    const int escaped = va_arg(context, int);
    PushSideAnchoredCue(escaped != 0 ? FB_CUE_ESCAPE_SUCCESS : FB_CUE_ESCAPE_FAIL, FB_CAT_COMBAT,
                        1.0F, 0U, false);
}

void HandleBattleEnd(va_list context)
{
    const int outcome = va_arg(context, int);
    switch (outcome)
    {
    case kBattleVictory:
    {
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_VICTORY;
        ev.category = FB_CAT_COMBAT;
        ev.style = BossFlag();
        ev.intensity = 1.0F;
        ev.actor_slot = 0U;
        ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
        FillEventCoords(ev, 0, 0);
        Bof3FeedbackPushRich(&ev);
        break;
    }
    case kBattleDefeat:
        PushSideAnchoredCue(FB_CUE_DEFEAT, FB_CAT_COMBAT, 1.0F, 0U, false);
        break;
    case kBattleEscape:
        PushSideAnchoredCue(FB_CUE_ESCAPE_SUCCESS, FB_CAT_COMBAT, 1.0F, 0U, false);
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
    s_early_cast_round = -1;
    s_early_cast_actor = -1;
    s_early_cast_action_id = -1;
}

void Bof3FeedbackBattlePollEarlyCast(void)
{
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.phase.mode != BATTLE_MODE_TURNS ||
        g_Battle.action_type != BATTLE_ACTION_ABILITY)
    {
        s_early_cast_actor = -1;
        s_early_cast_action_id = -1;
        return;
    }
    const int ability_id = static_cast<int>(g_Battle.action_id);
    if (ability_id <= 0 || ability_id >= ABILITY_COUNT)
    {
        return;
    }
    const int caster = static_cast<int>(g_Battle.active_battler);
    const bool party_casting = (caster >= 0 && caster < kPartyMemberCount &&
                                g_Game.members[caster].header.mode == kBattleActorCastMode);
    if ((g_Battle.flags & BATTLE_STATE_EFFECT_LOADING) == 0U && !party_casting)
    {
        return;
    }
    const int round = static_cast<int>(g_Battle.round);
    if (s_early_cast_round == round && s_early_cast_actor == caster &&
        s_early_cast_action_id == ability_id)
    {
        return;
    }
    const uint8_t type_low = g_Abilities[ability_id].type & kAbilityTypeMask;
    if ((g_AbilityTraits[ability_id].mask & BATTLE_ABILITY_ATTACK_POSE) != 0 &&
        type_low != ABILITY_TYPE_ASSIST)
    {
        return;
    }
    s_early_cast_round = round;
    s_early_cast_actor = caster;
    s_early_cast_action_id = ability_id;
    PushAbilityCastFeedback(caster, static_cast<int>(g_Battle.target), ability_id,
                            FB_CUE_SPELL_CAST);
}

void HandleStatusHit(int64_t value, va_list context)
{
    if (value != 0)
    {
        return;
    }
    const int attacker = va_arg(context, int);
    const int target = va_arg(context, int);
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_STATUS_INFLICT;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = 1.0F;
    ev.actor_slot = target >= 0 ? static_cast<uint8_t>(target) : kNoActorSlot;
    ev.status_mask = g_Battle.pending_status;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, target, attacker);
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY)
    {
        FillAbilityMetadata(g_Battle.action_id, ev);
    }
    Bof3FeedbackPushRich(&ev);
}

void HandleStatusRecovery(int64_t value, va_list context)
{
    if (value == 0)
    {
        return;
    }
    const int slot = va_arg(context, int);
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_STATUS_RECOVER;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = 1.0F;
    ev.actor_slot = slot >= 0 ? static_cast<uint8_t>(slot) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, slot, slot);
    Bof3FeedbackPushRich(&ev);
}

void HandlePreemptiveTurn(int64_t value)
{
    if (value == 0 || s_preemptive_emitted != 0)
    {
        return;
    }
    s_preemptive_emitted = 1;
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_PREEMPTIVE;
    ev.category = FB_CAT_COMBAT;
    ev.intensity = 1.0F;
    ev.actor_slot = 0U;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, 0, 0);
    Bof3FeedbackPushRich(&ev);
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
        HandleTurnRegen(id, value, context);
        break;
    case HOOK_STATUS_HIT:
        HandleStatusHit(value, context);
        break;
    case HOOK_STATUS_RECOVERY:
        HandleStatusRecovery(value, context);
        break;
    case HOOK_PREEMPTIVE_TURN:
        HandlePreemptiveTurn(value);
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
        FillEventCoords(ev, g_Battle.target, g_Battle.active_battler);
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
    ev.status_mask = g_Battle.genes[2];
    constexpr unsigned kGeneCountShift = 8U;
    constexpr unsigned kGene0Shift = 16U;
    constexpr unsigned kGene1Shift = 24U;
    ev.form_genes = static_cast<uint32_t>(g_Battle.dragon_form) |
                    (static_cast<uint32_t>(g_Battle.gene_count) << kGeneCountShift) |
                    (static_cast<uint32_t>(g_Battle.genes[0]) << kGene0Shift) |
                    (static_cast<uint32_t>(g_Battle.genes[1]) << kGene1Shift);
    FillEventCoords(ev, slot, slot);
    Bof3FeedbackPushRich(&ev);
}

void HandleBattleBefore() noexcept
{
    Bof3FeedbackBattleReset();
    Bof3FeedbackEvent ev{};
    ev.cue = FB_CUE_ENCOUNTER;
    ev.category = FB_CAT_FIELD;
    ev.intensity = 1.0F;
    ev.actor_slot = 0U;
    ev.screen_x = FB_COORD_UNSET;
    ev.screen_y = FB_COORD_UNSET;
    ev.origin_x = FB_COORD_UNSET;
    ev.origin_y = FB_COORD_UNSET;
    if (AssignBattlerAnchor(g_Game.members[0].screen_x.signed_value,
                            g_Game.members[0].screen_y.signed_value, kPartyAnchorOffsetY,
                            ev.screen_x, ev.screen_y))
    {
        ev.origin_x = ev.screen_x;
        ev.origin_y = ev.screen_y;
    }
    Bof3FeedbackPushRich(&ev);
}

void Bof3FeedbackBattleEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_BATTLE_BEFORE:
        HandleBattleBefore();
        break;
    case HOOK_ENEMIES_READY:
        HandleEnemiesReady(context);
        break;
    case HOOK_BATTLE_START:
        Bof3FeedbackBattleReset();
        PushSideAnchoredCue(FB_CUE_BATTLE_START, FB_CAT_COMBAT, 1.0F, BossFlag(), false);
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
    {
        const int slot = va_arg(context, int);
        Bof3FeedbackEvent ev{};
        ev.cue = FB_CUE_ENEMY_DEFEAT;
        ev.category = FB_CAT_COMBAT;
        ev.style = g_Battle.boss_flags != 0 ? (FB_FLAG_BOSS | FB_FLAG_SEVERE) : 0U;
        ev.intensity = 1.0F;
        ev.actor_slot = slot >= 0 ? static_cast<uint8_t>(slot) : kNoActorSlot;
        ev.boss_flag = g_Battle.boss_flags != 0 ? 1U : 0U;
        FillEventCoords(ev, slot, g_Battle.active_battler);
        Bof3FeedbackPushRich(&ev);
        break;
    }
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
