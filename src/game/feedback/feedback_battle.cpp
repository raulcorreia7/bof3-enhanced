#include "game/ability.h"
#include "game/encoding.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

extern "C" uint16_t NativeActiveBattleMagicAbilityID(void);

#include "../cheats/rewards.h"
#include "../formulas/data_encounter_tiers.h"
#include "../qol/auto_battle.h"
#include "audio/se.h"
#include "battle/records.h"
#include "common/util.h"
#include "engine/scaling/constants.h"
#include "feedback_queue.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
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

struct EarlyCastKey
{
    int round = -1;
    int actor = -1;
    int action_id = -1;

    [[nodiscard]] bool Matches(int r, int a, int id) const noexcept
    {
        return round == r && actor == a && action_id == id;
    }
};

struct PendingAbilityHit
{
    int caster = -1;
    int target = -1;
    int ability_id = -1;
    uint16_t pre_pending_status = 0U;
    uint16_t status_checked_mask = 0U;
    uint16_t hp_handled_mask = 0U;
    bool is_aoe = false;
};

struct PendingItemHit
{
    int caster = -1;
    int target = -1;
    int category = -1;
    int item_id = -1;
    int effect_id = -1;
    uint16_t pre_pending_status = 0U;
    uint16_t pre_target_status[kMaxBattlerSlots] = {};
    uint16_t hp_emitted_mask = 0U;
    uint16_t status_checked_mask = 0U;
    bool is_aoe = false;
};

struct CastSerialKey
{
    int round = -1;
    int actor = -1;
    int action_type = -1;
    int action_id = -1;
    uint8_t serial = 0U;

    uint8_t Resolve(int r, int a, int type, int id) noexcept
    {
        if (round == r && actor == a && action_type == type && action_id == id && serial != 0U)
        {
            return serial;
        }
        round = r;
        actor = a;
        action_type = type;
        action_id = id;
        serial = (serial == 255U) ? 1U : static_cast<uint8_t>(serial + 1U);
        return serial;
    }
};

struct BattleFeedbackState
{
    int preemptive_round = -1;
    uint16_t preemptive_slots = 0U;
    bool victory_emitted = false;
    bool boss_roar_emitted = false;
    int last_level_char = -1;
    int last_level_val = -1;
    int super_combo_hits = 0;
    EarlyCastKey early_cast{};
    PendingAbilityHit pending_ability{};
    PendingItemHit pending_item{};
    CastSerialKey cast_serial{};
};

BattleFeedbackState s_state{};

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
        if (scaling::IsBossEncounterTier(tier))
        {
            return static_cast<uint8_t>(FB_FLAG_BOSS);
        }
    }
    return 0U;
}

struct ElemFlavorEntry
{
    uint32_t mask;
    uint8_t flavor;
};

constexpr std::array<ElemFlavorEntry, 7> kElemFlavors = {{
    {ELEM_EARTH, FB_FLAVOR_EARTH},
    {ELEM_FIRE, FB_FLAVOR_FIRE},
    {ELEM_FROST, FB_FLAVOR_FROST},
    {ELEM_ELECTRIC, FB_FLAVOR_ELECTRIC},
    {ELEM_WIND, FB_FLAVOR_WIND},
    {ELEM_HOLY, FB_FLAVOR_HOLY},
    {ELEM_PSIONIC | ELEM_STATUS | ELEM_DEATH, FB_FLAVOR_PSIONIC},
}};

uint8_t FlavorFromElementMask(uint32_t mask)
{
    for (const auto& entry : kElemFlavors)
    {
        if ((mask & entry.mask) != 0U)
        {
            return entry.flavor;
        }
    }
    return FB_FLAVOR_DEFAULT;
}

constexpr std::array<int, 9> kNamedBreathOrBeamAbilities = {
    ABILITY_DREAM_BREATH, ABILITY_VENOM_BREATH, ABILITY_ROTTEN_BREATH,
    ABILITY_FIREBREATH,   ABILITY_ICEBREATH,    ABILITY_KAISER_BREATH,
    ABILITY_DOOM_BREATH,  ABILITY_MAIN_CANNON,  ABILITY_EYE_BEAM,
};

bool IsBreathOrBeamAbility(int ability_id)
{
    if ((ability_id >= ABILITY_WHELP_BREATH && ability_id <= ABILITY_SHADOW_BREATH) ||
        (ability_id >= ABILITY_AURA_BREATH && ability_id <= ABILITY_GAEAS_BREATH))
    {
        return true;
    }
    return std::ranges::find(kNamedBreathOrBeamAbilities, ability_id) !=
           kNamedBreathOrBeamAbilities.end();
}

constexpr std::array<int, 15> kUltimateVisualAbilities = {
    ABILITY_METEOR_STRIKE, ABILITY_METEOR_STRIKE_2, ABILITY_RAGNAROK, ABILITY_RAGNAROK_SKILL,
    ABILITY_INFERNO,       ABILITY_INFERNO_SKILL,   ABILITY_BLIZZARD, ABILITY_BLIZZARD_SKILL,
    ABILITY_MYOLLNIR,      ABILITY_MYOLLNIR_SKILL,  ABILITY_QUAKE,    ABILITY_QUAKE_SKILL,
    ABILITY_TSUNAMI,       ABILITY_HOLOCAUST,       ABILITY_CORONA,
};

bool IsUltimateVisualAbility(int ability_id)
{
    const std::span<const int> table{kUltimateVisualAbilities};
    return std::ranges::find(table, ability_id) != table.end();
}

uint32_t AbilityElementMask(const volatile Ability& ab) noexcept
{
    return static_cast<uint32_t>(ab.element) |
           ((ab.ability_flags & ABILITY_ELEMENT_DEATH) != 0 ? static_cast<uint32_t>(ELEM_DEATH)
                                                            : 0U);
}

uint8_t ResolveAbilityFlavor(int ability_id, const volatile Ability& ab)
{
    if (const uint8_t elem_flavor = FlavorFromElementMask(AbilityElementMask(ab));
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
    return std::clamp(kOffensiveCastBase + (kOffensiveCastSpan * std::max(cost_term, power_term)) +
                          aoe_bonus,
                      kOffensiveCastBase, 1.0F);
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
    ev.element_mask = static_cast<uint16_t>(AbilityElementMask(ab) & kElementMask16);
    ev.ability_category = ResolveAbilityCategory(ability_id, ab);
    ev.power = ab.power;
    const uint8_t type_low = ab.type & 0x03U;
    const bool is_support = (type_low == ABILITY_TYPE_HEAL || type_low == ABILITY_TYPE_ASSIST);
    ev.aoe = (((ab.targeting_flags & ABILITY_TARGET_FLAG_ALL) != 0) && !is_support) ? 1U : 0U;
}

constexpr int16_t kValidMinScreenX = FB_VALID_MIN_SCREEN_X;
constexpr int16_t kValidMaxScreenX = FB_VALID_MAX_SCREEN_X;
constexpr int16_t kValidMaxScreenY = FB_VALID_MAX_SCREEN_Y;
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

std::optional<ScreenPoint> SideCentroid(BattleTargetFlags side) noexcept
{
    AnchorAccumulator acc{};
    if ((side & BATTLE_TARGET_ENEMY_SIDE) != 0)
    {
        for (const EnemyBattler& eb : g_BattleEnemyBattlers)
        {
            if (IsActiveEnemyForAnchor(eb))
            {
                acc.Add({eb.screen_x, eb.screen_y}, kEnemyAnchorOffsetY);
            }
        }
    }
    if ((side & BATTLE_TARGET_PARTY_SIDE) != 0)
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

BattleTargetFlags FallbackSideForSlot(int slot, bool is_target) noexcept
{
    if (slot >= 0 && slot < kMaxBattlerSlots)
    {
        return slot >= kPartyMemberCount ? BATTLE_TARGET_ENEMY_SIDE : BATTLE_TARGET_PARTY_SIDE;
    }
    const bool enemy = is_target ? (g_Battle.active_battler < kPartyMemberCount)
                                 : (g_Battle.active_battler >= kPartyMemberCount);
    return enemy ? BATTLE_TARGET_ENEMY_SIDE : BATTLE_TARGET_PARTY_SIDE;
}

void FillBattlerPos(int slot, int16_t& out_x, int16_t& out_y, bool is_target) noexcept
{
    if (slot == BATTLE_TARGET_PARTY_SIDE || slot == BATTLE_TARGET_ENEMY_SIDE ||
        slot == BATTLE_TARGET_BOTH_SIDES)
    {
        if (const auto center = SideCentroid(static_cast<BattleTargetFlags>(slot)))
        {
            out_x = center->x;
            out_y = center->y;
        }
        return;
    }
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
    if (const auto centroid =
            SideCentroid(enemies ? BATTLE_TARGET_ENEMY_SIDE : BATTLE_TARGET_PARTY_SIDE))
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

Bof3FeedbackEvent MakeCombatEvent(uint16_t cue, int actor_slot, int target_slot, int origin_slot,
                                  float intensity = 1.0F, uint8_t style = 0U) noexcept
{
    Bof3FeedbackEvent ev{};
    ev.cue = cue;
    ev.category = FB_CAT_COMBAT;
    ev.style = style;
    ev.intensity = intensity;
    ev.actor_slot = actor_slot >= 0 ? static_cast<uint8_t>(actor_slot) : kNoActorSlot;
    ev.boss_flag = BossFlag() != 0U ? 1U : 0U;
    FillEventCoords(ev, target_slot, origin_slot);
    return ev;
}

int ResolveBattleItemEffectAbilityId(int effect_id) noexcept
{
    switch (effect_id)
    {
    case 0x08:
    case 0x09:
    case 0x0A:
    case 0x3B:
    case 0x4D:
    case 0x4E:
    case 0x55:
        return ABILITY_HEAL;
    case 0x0B:
    case 0x4F:
    case 0x54:
    case 0x76:
        return ABILITY_RESTORE;
    case 0x0C:
    case 0x0D:
    case 0x0E:
    case 0x0F:
    case 0x10:
        return ABILITY_PURIFY;
    case 0x11:
    case 0x1C:
    case 0x1D:
        return ABILITY_RAISE_DEAD;
    case 0x17:
        return ABILITY_LEECH_POWER;
    case 0x2C:
    case 0x52:
        return ABILITY_QUAKE;
    case 0x2D:
        return ABILITY_TYPHOON;
    case 0x2E:
        return ABILITY_LIGHTNING;
    case 0x31:
        return ABILITY_INFERNO;
    case 0x32:
        return ABILITY_BLIZZARD;
    case 0x33:
        return ABILITY_SIROCCO;
    case 0x34:
        return ABILITY_FLARE;
    case 0x36:
        return ABILITY_WEAKEN;
    case 0x37:
        return ABILITY_FIREBLAST;
    case 0x38:
        return ABILITY_CYCLONE;
    case 0x39:
        return ABILITY_SILENCE;
    case 0x3A:
        return ABILITY_JOLT;
    case 0x3C:
        return ABILITY_SIMOON;
    case 0x3D:
        return ABILITY_BARRIER;
    case 0x53:
        return ABILITY_MYOLLNIR;
    case 0x5F:
        return ABILITY_CHARM;
    case 0x61:
        return ABILITY_SLOW;
    case 0x7B:
        return ABILITY_DEATH;
    case 0x7D:
        return ABILITY_BLIND;
    default:
        return -1;
    }
}

bool IsPureApRestoreEffect(int effect_id) noexcept
{
    return effect_id == 0x14 || effect_id == 0x15 || effect_id == 0x50 || effect_id == 0x51;
}

bool IsZeroHpItemEffect(int effect_id) noexcept
{
    return (effect_id >= 0x0C && effect_id <= 0x10) || effect_id == 0x36 || effect_id == 0x39 ||
           effect_id == 0x3D || effect_id == 0x5F || effect_id == 0x61;
}

bool IsPlaceholderOverlayAbility(uint16_t id) noexcept
{
    return id == 111U || id == 145U || id == 146U || id == 213U;
}

int CurrentRetailAbilityId() noexcept
{
    // Retain action ID first for abilities (24 slots alias different native overlays).
    const auto action = g_Battle.action_type;
    if (action == BATTLE_ACTION_ABILITY && g_Battle.action_id < ABILITY_COUNT)
    {
        return g_Battle.action_id;
    }
    if (action == BATTLE_ACTION_ITEM)
    {
        if (const int mapped = ResolveBattleItemEffectAbilityId(s_state.pending_item.effect_id);
            mapped >= 0)
        {
            return mapped;
        }
        if ((g_Battle.flags & BATTLE_STATE_EFFECT_LOADING) != 0U)
        {
            const uint16_t bm_ab = NativeActiveBattleMagicAbilityID();
            if (bm_ab > 0U && bm_ab < ABILITY_COUNT && !IsPlaceholderOverlayAbility(bm_ab))
            {
                return static_cast<int>(bm_ab);
            }
        }
    }
    return -1;
}

uint8_t CurrentActionSerial(int caster, int action_type, int action_id) noexcept
{
    return s_state.cast_serial.Resolve(static_cast<int>(g_Battle.round), caster, action_type,
                                       action_id);
}

void PushPartyHealEvent(int target, int old_hp)
{
    Bof3FeedbackEvent ev = MakeCombatEvent(old_hp == 0 ? FB_CUE_REVIVE : FB_CUE_HEAL, target,
                                           target, g_Battle.active_battler);
    if (const int ab_id = CurrentRetailAbilityId(); ab_id >= 0)
    {
        FillAbilityMetadata(ab_id, ev);
        ev.combo_step = CurrentActionSerial(static_cast<int>(g_Battle.active_battler),
                                            static_cast<int>(g_Battle.action_type), ab_id);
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
        Bof3FeedbackEvent ko =
            MakeCombatEvent(FB_CUE_PARTY_KO, target, target, target, 1.0F, BossFlag());
        Bof3FeedbackPushRich(&ko);
        return;
    }
    const int64_t remaining_hp = static_cast<int64_t>(old_hp) - value;
    if (willpower ||
        (remaining_hp > 0 && remaining_hp * kLowHpDivisor <= static_cast<int64_t>(max_hp)))
    {
        Bof3FeedbackEvent hb = MakeCombatEvent(FB_CUE_HEARTBEAT, target, target, target);
        hb.status_mask = willpower ? 1U : 0U;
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
        return AbilityElementMask(g_Abilities[ab_id]);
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

void PushHitWithAbilityMetadata(Bof3FeedbackEvent& ev, uint32_t resolved_mask, float ratio)
{
    ev.element_mask = static_cast<uint16_t>(resolved_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    ev.damage_ratio = ratio;
    const int hit_ab = CurrentRetailAbilityId();
    if (hit_ab >= 0)
    {
        FillAbilityMetadata(hit_ab, ev);
    }
    Bof3FeedbackPushRich(&ev);
    if (hit_ab >= 0)
    {
        Bof3FeedbackEvent impact = ev;
        impact.cue = FB_CUE_SPELL_IMPACT;
        impact.combo_step = CurrentActionSerial(static_cast<int>(g_Battle.active_battler),
                                                static_cast<int>(g_Battle.action_type), hit_ab);
        Bof3FeedbackPushRich(&impact);
    }
}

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
    const int origin = hit.attacker >= 0 ? hit.attacker : static_cast<int>(g_Battle.active_battler);
    Bof3FeedbackEvent ev = MakeCombatEvent(
        hit.is_crit ? FB_CUE_INCOMING_CRIT : FB_CUE_INCOMING_HIT, hit.target, hit.target, origin,
        std::clamp(kIncomingMinIntensity + (kDamageSqrtSpan * std::sqrt(ratio)),
                   kIncomingMinIntensity, 1.0F),
        style);
    PushHitWithAbilityMetadata(ev, resolved_mask, ratio);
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
        Bof3FeedbackEvent heal =
            MakeCombatEvent(FB_CUE_HEAL, hit.target, hit.target, origin, kEnemyHealIntensity);
        if (const int ab_id = CurrentRetailAbilityId(); ab_id >= 0)
        {
            FillAbilityMetadata(ab_id, heal);
            heal.combo_step =
                CurrentActionSerial(origin, static_cast<int>(g_Battle.action_type), ab_id);
        }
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
    Bof3FeedbackEvent ev = MakeCombatEvent(
        hit.is_crit ? FB_CUE_OUTGOING_CRIT : FB_CUE_OUTGOING_HIT, hit.target, hit.target, origin,
        std::clamp(intensity, kOutgoingMinIntensity, 1.0F), style);
    PushHitWithAbilityMetadata(ev, resolved_mask, ratio);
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

uint16_t ResolveDefenseStatusMask(int target) noexcept
{
    uint32_t flags = 0U;
    if (target >= 0 && target < kPartyMemberCount)
    {
        flags = g_Game.members[target].u.turn.damage_flags.value;
    }
    else if (target >= kPartyMemberCount && target < kMaxBattlerSlots)
    {
        flags = ENEMY_COMBATANT(target).turn.damage_flags.value;
    }
    if ((flags & BATTLER_DAMAGE_REPRISAL) != 0U)
    {
        return 2U; // Counter tacton (L->R)
    }
    if ((flags & BATTLER_DAMAGE_IMMUNE) != 0U)
    {
        return 0U; // Metallic high-motor parry
    }
    return 1U; // Dull low-motor block
}

void EmitZeroDamageFeedback(const HitFeedback& hit)
{
    const bool defending = IsTargetDefending(hit.target);
    const int origin = hit.attacker >= 0 ? hit.attacker : static_cast<int>(g_Battle.active_battler);
    Bof3FeedbackEvent ev =
        MakeCombatEvent(defending ? FB_CUE_PARRY_BLOCK : FB_CUE_MISS, hit.target, hit.target,
                        origin, defending ? kParryBlockIntensity : kMissIntensity);
    ev.element_mask = static_cast<uint16_t>(hit.element_mask & kElementMask16);
    ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
    if (defending)
    {
        ev.status_mask = ResolveDefenseStatusMask(hit.target);
    }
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

bool IsTargetImmune(int target) noexcept
{
    if (target >= 0 && target < kPartyMemberCount)
    {
        return (g_Game.members[target].u.turn.damage_flags.value & BATTLER_DAMAGE_IMMUNE) != 0;
    }
    if (target >= kPartyMemberCount && target < kMaxBattlerSlots)
    {
        return (ENEMY_COMBATANT(target).turn.damage_flags.value & BATTLER_DAMAGE_IMMUNE) != 0;
    }
    return false;
}

uint16_t TargetStatusWord(int target) noexcept
{
    if (target >= 0 && target < kPartyMemberCount)
    {
        return g_Game.members[target].chr.status;
    }
    if (target >= kPartyMemberCount && target < kMaxBattlerSlots)
    {
        return ENEMY_COMBATANT(target).status;
    }
    return 0U;
}

void PushAbilityCastFeedback(int caster, int target, int ability_id, uint16_t cue);

uint16_t BattlerTargetBit(int target) noexcept
{
    return (target >= 0 && target < kMaxBattlerSlots)
               ? static_cast<uint16_t>(1U << static_cast<unsigned>(target))
               : 0U;
}

void TryEmitZeroHpAbilityImpact(const PendingAbilityHit& pending, int target, uint16_t target_bit)
{
    if ((pending.status_checked_mask & target_bit) != 0U || IsTargetImmune(target))
    {
        return;
    }
    const volatile Ability& ab = g_Abilities[pending.ability_id];
    const uint8_t type_low = ab.type & kAbilityTypeMask;
    const uint16_t fresh_status =
        static_cast<uint16_t>(g_Battle.pending_status & ~pending.pre_pending_status);
    const bool has_ap_change =
        g_Battle.target_record != nullptr && g_Battle.target_record->ap_change != 0;
    const bool emits_zero_hp_receiver =
        (type_low == ABILITY_TYPE_ASSIST) || (type_low == ABILITY_TYPE_HEAL) ||
        (type_low == ABILITY_TYPE_SKILL && (ab.ability_flags & ABILITY_PHYSICAL) == 0U) ||
        fresh_status != 0U || has_ap_change;
    if (emits_zero_hp_receiver)
    {
        PushAbilityCastFeedback(pending.caster, target, pending.ability_id, FB_CUE_SPELL_IMPACT);
    }
}

void TryEmitZeroHpItemImpact(int target, uint16_t target_bit)
{
    auto& item = s_state.pending_item;
    if ((item.status_checked_mask & target_bit) != 0U || IsTargetImmune(target))
    {
        return;
    }
    const uint16_t pre_target_status =
        (target >= 0 && target < kMaxBattlerSlots) ? item.pre_target_status[target] : 0U;
    if (item.effect_id == 0x7D)
    {
        const bool fresh_blind = ((g_Battle.pending_status & STATUS_BLIND) != 0U) &&
                                 ((item.pre_pending_status & STATUS_BLIND) == 0U) &&
                                 ((pre_target_status & STATUS_BLIND) == 0U);
        if (fresh_blind)
        {
            Bof3FeedbackEvent ev =
                MakeCombatEvent(FB_CUE_STATUS_INFLICT, target, target, item.caster);
            ev.status_mask = STATUS_BLIND;
            FillAbilityMetadata(ABILITY_BLIND, ev);
            ev.combo_step = CurrentActionSerial(item.caster, static_cast<int>(g_Battle.action_type),
                                                ABILITY_BLIND);
            Bof3FeedbackPushRich(&ev);
            item.hp_emitted_mask |= target_bit;
        }
        return;
    }
    if (!IsPureApRestoreEffect(item.effect_id) && IsZeroHpItemEffect(item.effect_id))
    {
        if (const int item_ab = ResolveBattleItemEffectAbilityId(item.effect_id); item_ab >= 0)
        {
            PushAbilityCastFeedback(item.caster, target, item_ab, FB_CUE_SPELL_IMPACT);
            item.hp_emitted_mask |= target_bit;
        }
    }
}

void HandleHitHp(int64_t value, va_list context)
{
    if (g_Battle.action_type == BATTLE_ACTION_ABILITY && g_Battle.action_id == ABILITY_SUPER_COMBO)
    {
        s_state.super_combo_hits = 0;
    }
    const int target = va_arg(context, int);
    const uint16_t target_bit = BattlerTargetBit(target);
    const int active_caster = static_cast<int>(g_Battle.active_battler);
    auto& pending = s_state.pending_ability;
    const bool matching_ability =
        pending.ability_id > 0 && pending.ability_id < ABILITY_COUNT &&
        (pending.is_aoe ? (pending.caster == active_caster) : (pending.target == target)) &&
        (pending.hp_handled_mask & target_bit) == 0U;
    if (matching_ability)
    {
        pending.hp_handled_mask |= target_bit;
        if (!pending.is_aoe)
        {
            const PendingAbilityHit single = pending;
            s_state.pending_ability = {};
            if (value == 0)
            {
                TryEmitZeroHpAbilityImpact(single, target, target_bit);
                return;
            }
        }
    }
    const bool matching_item =
        s_state.pending_item.caster >= 0 &&
        (s_state.pending_item.is_aoe ? (s_state.pending_item.caster == active_caster)
                                     : (s_state.pending_item.target == target));
    if (value == 0)
    {
        if (matching_ability && pending.is_aoe)
        {
            TryEmitZeroHpAbilityImpact(pending, target, target_bit);
        }
        else if (matching_item)
        {
            TryEmitZeroHpItemImpact(target, target_bit);
        }
        return;
    }
    if (matching_item)
    {
        s_state.pending_item.hp_emitted_mask |= target_bit;
    }
    const bool is_crit =
        ((g_Battle.flags & BATTLE_STATE_CRITICAL) != 0) || Rewards_ConsumeLastSpellCrit();
    const uint32_t elem_mask = ActiveActionElementMask(0U);
    const HitFeedback hit{.attacker = static_cast<int>(g_Battle.active_battler),
                          .target = target,
                          .damage = value,
                          .element_mask = elem_mask,
                          .is_crit = is_crit};
    if (target >= 0 && target < kPartyMemberCount)
    {
        EmitPartyHitFeedback(hit);
        return;
    }
    EmitEnemyHitFeedback(hit);
}

void HandleHitAp(int64_t value, va_list context)
{
    const int target = va_arg(context, int);
    const uint16_t target_bit = BattlerTargetBit(target);
    auto& item = s_state.pending_item;
    const bool matching_item =
        item.caster >= 0 &&
        (item.is_aoe ? (item.caster == static_cast<int>(g_Battle.active_battler))
                     : (item.target == target));
    if (!matching_item)
    {
        return;
    }
    const bool already_emitted = (item.hp_emitted_mask & target_bit) != 0U;
    const bool status_checked = (item.status_checked_mask & target_bit) != 0U;
    item.hp_emitted_mask |= target_bit;
    const int caster = item.caster;
    if (!item.is_aoe)
    {
        s_state.pending_item = {};
    }
    if (value == 0 || already_emitted || status_checked || IsTargetImmune(target))
    {
        return;
    }
    if (value < 0)
    {
        constexpr float kApItemHealIntensity = 0.85F;
        constexpr uint16_t kApRestoreStatusMask = 2U;
        Bof3FeedbackEvent ev =
            MakeCombatEvent(FB_CUE_HEAL, target, target, caster, kApItemHealIntensity);
        ev.status_mask = kApRestoreStatusMask;
        Bof3FeedbackPushRich(&ev);
        return;
    }
    PushAbilityCastFeedback(caster, target, ABILITY_LEECH_POWER, FB_CUE_SPELL_IMPACT);
}

void HandleTurnRegen(int hook_id, int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    if (slot < 0 || slot >= kMaxBattlerSlots)
    {
        return;
    }
    if (value > 0)
    {
        Bof3FeedbackEvent ev = MakeCombatEvent(FB_CUE_POISON_TICK, slot, slot, slot);
        ev.status_mask = (hook_id == HOOK_TURN_REGEN_AP) ? 2U : 0U;
        Bof3FeedbackPushRich(&ev);
    }
    else if (value < 0)
    {
        Bof3FeedbackEvent ev =
            MakeCombatEvent(FB_CUE_HEAL, slot, slot, slot, kTurnRegenHealIntensity);
        ev.status_mask = (hook_id == HOOK_TURN_REGEN_AP) ? 2U : 0U;
        Bof3FeedbackPushRich(&ev);
    }
}

void HandleLevelUp(va_list context)
{
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    const int char_id = va_arg(context, int);
    const int level = va_arg(context, int);
    if (char_id == s_state.last_level_char && level == s_state.last_level_val)
    {
        return;
    }
    s_state.last_level_char = char_id;
    s_state.last_level_val = level;
    int match_slot = -1;
    for (int s = 0; s < kPartyMemberCount; ++s)
    {
        if (std::cmp_equal(g_Game.members[s].chr.character_id, char_id))
        {
            match_slot = s;
            break;
        }
    }
    Bof3FeedbackEvent ev = MakeCombatEvent(FB_CUE_LEVEL_UP, match_slot, match_slot, match_slot);
    Bof3FeedbackPushRich(&ev);
}

void EmitBossRoar()
{
    if (s_state.boss_roar_emitted)
    {
        return;
    }
    s_state.boss_roar_emitted = true;
    PushSideAnchoredCue(FB_CUE_BOSS_ROAR, FB_CAT_COMBAT, 1.0F, 0U, true);
}

void PushAbilityCastFeedback(int caster, int target, int ability_id, uint16_t cue)
{
    float cast_intensity = 1.0F;
    const auto style =
        static_cast<uint8_t>(ClassifyAbilityStyle(ability_id, &cast_intensity) | BossFlag());
    // A cast precedes damage resolution. Only impacts belong to the current hit.
    if (cue == FB_CUE_SPELL_IMPACT && (target < 0 || target >= kMaxBattlerSlots))
    {
        target = g_Battle.target;
    }
    Bof3FeedbackEvent ev = MakeCombatEvent(cue, cue == FB_CUE_SPELL_IMPACT ? target : caster,
                                           target, caster, cast_intensity, style);
    FillAbilityMetadata(ability_id, ev);
    if (cue == FB_CUE_SPELL_IMPACT)
    {
        ev.combo_step =
            CurrentActionSerial(caster, static_cast<int>(g_Battle.action_type), ability_id);
    }
    Bof3FeedbackPushRich(&ev);
}

void HandleItemUse(va_list context)
{
    const int caster = va_arg(context, int);
    const int target = va_arg(context, int);
    const int category = va_arg(context, int);
    const int item_id = va_arg(context, int);
    if (caster == HOOK_USER_FIELD || g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    const int resolved_target =
        (target >= 0 && target < kMaxBattlerSlots) ? target : static_cast<int>(g_Battle.target);
    const bool item_is_aoe =
        (target < 0 || target >= kMaxBattlerSlots || g_Battle.target >= kMaxBattlerSlots);
    s_state.pending_ability = {};
    s_state.pending_item = {
        .caster = caster,
        .target = resolved_target,
        .category = category,
        .item_id = item_id,
        .effect_id = -1,
        .pre_pending_status = g_Battle.pending_status,
        .hp_emitted_mask = 0U,
        .status_checked_mask = 0U,
        .is_aoe = item_is_aoe,
    };
    for (int slot = 0; slot < kMaxBattlerSlots; ++slot)
    {
        s_state.pending_item.pre_target_status[slot] = TargetStatusWord(slot);
    }
}

void HandleAbilityEffect(va_list context)
{
    const int effect = va_arg(context, int);
    const int action_type = va_arg(context, int);
    (void)va_arg(context, int);
    if (g_GameMode == GAME_MODE_BATTLE && action_type == BATTLE_ACTION_ITEM &&
        s_state.pending_item.caster >= 0)
    {
        s_state.pending_item.effect_id = effect;
        const int item_ab = ResolveBattleItemEffectAbilityId(effect);
        if (item_ab > 0 && item_ab < ABILITY_COUNT &&
            (g_Abilities[item_ab].targeting_flags & ABILITY_TARGET_FLAG_ALL) != 0)
        {
            s_state.pending_item.is_aoe = true;
        }
    }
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
    const int resolved_target =
        (target >= 0 && target < kMaxBattlerSlots) ? target : static_cast<int>(g_Battle.target);
    const bool ability_is_aoe =
        (target < 0 || target >= kMaxBattlerSlots) ||
        (ability_id > 0 && ability_id < ABILITY_COUNT &&
         (g_Abilities[ability_id].targeting_flags & ABILITY_TARGET_FLAG_ALL) != 0);
    s_state.pending_item = {};
    s_state.pending_ability = {
        .caster = caster,
        .target = resolved_target,
        .ability_id = ability_id,
        .pre_pending_status = g_Battle.pending_status,
        .status_checked_mask = 0U,
        .hp_handled_mask = 0U,
        .is_aoe = ability_is_aoe,
    };
    const bool already_emitted_early =
        s_state.early_cast.Matches(static_cast<int>(g_Battle.round), caster, ability_id);
    if (!already_emitted_early)
    {
        PushAbilityCastFeedback(caster, g_Battle.target_selector, ability_id, FB_CUE_SPELL_CAST);
    }
}

void HandleEscapeResult(va_list context)
{
    const int escaped = va_arg(context, int);
    PushSideAnchoredCue(escaped != 0 ? FB_CUE_ESCAPE_SUCCESS : FB_CUE_ESCAPE_FAIL, FB_CAT_COMBAT,
                        1.0F, 0U, false);
}

void EmitVictory()
{
    if (!s_state.victory_emitted)
    {
        s_state.victory_emitted = true;
        PushSideAnchoredCue(FB_CUE_VICTORY, FB_CAT_COMBAT, 1.0F, BossFlag(), false);
    }
}

void HandleBattleEnd(va_list context)
{
    const int outcome = va_arg(context, int);
    switch (outcome)
    {
    case kBattleVictory:
        EmitVictory();
        return;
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

void HandleStatusHit(int64_t value, va_list context)
{
    const int attacker = va_arg(context, int);
    const int target = va_arg(context, int);
    const uint16_t target_bit = BattlerTargetBit(target);
    s_state.pending_ability.status_checked_mask |= target_bit;
    s_state.pending_item.status_checked_mask |= target_bit;
    if (value != 0)
    {
        return;
    }
    Bof3FeedbackEvent ev = MakeCombatEvent(FB_CUE_STATUS_INFLICT, target, target, attacker);
    ev.status_mask = g_Battle.pending_status;
    if (const int ab_id = CurrentRetailAbilityId(); ab_id >= 0)
    {
        FillAbilityMetadata(ab_id, ev);
        ev.combo_step =
            CurrentActionSerial(attacker, static_cast<int>(g_Battle.action_type), ab_id);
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
    Bof3FeedbackEvent ev = MakeCombatEvent(FB_CUE_STATUS_RECOVER, slot, slot, slot);
    Bof3FeedbackPushRich(&ev);
}

void HandlePreemptiveTurn(int64_t value, int slot)
{
    // Agility is tested for each battler every round, including enemy EX turns.
    if (s_state.preemptive_round != g_Battle.round)
    {
        s_state.preemptive_round = g_Battle.round;
        s_state.preemptive_slots = 0U;
    }
    const auto bit = BattlerTargetBit(slot);
    if (value == 0 || bit == 0U || (s_state.preemptive_slots & bit) != 0U)
    {
        return;
    }
    s_state.preemptive_slots |= bit;
    Bof3FeedbackEvent ev = MakeCombatEvent(FB_CUE_PREEMPTIVE, slot, slot, slot);
    Bof3FeedbackPushRich(&ev);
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
        ++s_state.super_combo_hits;
        const float intensity = std::clamp(
            kSuperComboBaseIntensity +
                (kSuperComboStepIntensity * static_cast<float>(s_state.super_combo_hits - 1)),
            kSuperComboBaseIntensity, 1.0F);
        Bof3FeedbackEvent ev = MakeCombatEvent(FB_CUE_OUTGOING_HIT, -1, g_Battle.target,
                                               g_Battle.active_battler, intensity, BossFlag());
        ev.actor_slot = 0U;
        ev.spell_id = static_cast<uint16_t>(ABILITY_SUPER_COMBO);
        ev.ability_category = FB_ABILITY_CAT_PHYSICAL;
        ev.combo_step = static_cast<uint8_t>(std::min(s_state.super_combo_hits, kMaxComboStep));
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
    const auto style = static_cast<uint8_t>(static_cast<uint8_t>(FB_FLAVOR_BREATH) |
                                            static_cast<uint8_t>(FB_FLAG_SEVERE) | BossFlag());
    Bof3FeedbackEvent ev =
        MakeCombatEvent(reverting ? FB_CUE_DRAGON_REVERT : FB_CUE_DRAGON_SHIFT, slot, slot, slot,
                        reverting ? kDragonRevertIntensity : 1.0F, style);
    ev.ability_category = FB_ABILITY_CAT_DRAGON;
    ev.status_mask = g_Battle.genes[2];
    constexpr unsigned kGeneCountShift = 8U;
    constexpr unsigned kGene0Shift = 16U;
    constexpr unsigned kGene1Shift = 24U;
    ev.form_genes = static_cast<uint32_t>(g_Battle.dragon_form) |
                    (static_cast<uint32_t>(g_Battle.gene_count) << kGeneCountShift) |
                    (static_cast<uint32_t>(g_Battle.genes[0]) << kGene0Shift) |
                    (static_cast<uint32_t>(g_Battle.genes[1]) << kGene1Shift);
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

} // namespace

void Bof3FeedbackBattleReset(void)
{
    s_state = {};
}

void Bof3FeedbackBattlePoll(void)
{
    // Random encounters enter the victory step directly, bypassing Battle_EndVictory.
    if (g_GameMode == GAME_MODE_BATTLE && g_GameEntrySubstate == kBattleUpdateStep &&
        g_Battle.phase.mode == BATTLE_MODE_RESULT && g_Battle.phase.step == kBattleVictory)
    {
        EmitVictory();
    }
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.phase.mode != BATTLE_MODE_TURNS ||
        g_Battle.action_type != BATTLE_ACTION_ABILITY)
    {
        s_state.early_cast.actor = -1;
        s_state.early_cast.action_id = -1;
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
    if (s_state.early_cast.Matches(round, caster, ability_id))
    {
        return;
    }
    s_state.early_cast = {.round = round, .actor = caster, .action_id = ability_id};
    PushAbilityCastFeedback(caster, g_Battle.target_selector, ability_id, FB_CUE_SPELL_CAST);
}

void HandleHitChance(int64_t value, va_list context)
{
    const int attacker = va_arg(context, int);
    const int target = va_arg(context, int);
    const int kind = va_arg(context, int);
    constexpr int kStatChangeDeltaKind = 4;
    if (g_Battle.action_type != BATTLE_ACTION_ABILITY)
    {
        s_state.pending_ability = {};
    }
    if (kind != kStatChangeDeltaKind || value <= 0 || g_GameMode != GAME_MODE_BATTLE ||
        g_Battle.action_type != BATTLE_ACTION_ITEM || g_Battle.action == nullptr ||
        s_state.pending_item.caster >= 0 || IsTargetImmune(target))
    {
        return;
    }
    const int ability_id = static_cast<int>(g_Battle.action_id);
    const uint16_t packed_item = g_Battle.action->ability_id;
    constexpr uint16_t kItemGinseng = 0x0014U;
    constexpr uint16_t kItemRoyalDagger = 0x010BU;
    constexpr uint16_t kItemHolyAvenger = 0x0117U;
    constexpr uint16_t kItemRufadsSpear = 0x0136U;
    constexpr uint16_t kItemRobeOfWind = 0x0211U;
    const bool matches_overlay_buff =
        ((packed_item == kItemGinseng || packed_item == kItemHolyAvenger) &&
         ability_id == ABILITY_MIGHT) ||
        (packed_item == kItemRoyalDagger && ability_id == ABILITY_PROTECT) ||
        (packed_item == kItemRufadsSpear && ability_id == ABILITY_SHIELD) ||
        (packed_item == kItemRobeOfWind && ability_id == ABILITY_SPEED);
    if (!matches_overlay_buff)
    {
        return;
    }
    const int caster = (attacker >= 0 && attacker < kMaxBattlerSlots)
                           ? attacker
                           : static_cast<int>(g_Battle.active_battler);
    PushAbilityCastFeedback(caster, target, ability_id, FB_CUE_SPELL_IMPACT);
}

void Bof3FeedbackBattleValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_DAMAGE:
        HandleDamageHook(value, context);
        break;
    case HOOK_HIT_CHANCE:
        HandleHitChance(value, context);
        break;
    case HOOK_HIT_HP:
        HandleHitHp(value, context);
        break;
    case HOOK_HIT_AP:
        HandleHitAp(value, context);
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
        HandlePreemptiveTurn(value, va_arg(context, int));
        break;
    case HOOK_LEVEL_UP:
        HandleLevelUp(context);
        break;
    default:
        break;
    }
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
        PushSideAnchoredCue(FB_CUE_BATTLE_START, FB_CAT_COMBAT, 1.0F, BossFlag(), false);
        if (BossFlag() != 0U)
        {
            EmitBossRoar();
        }
        break;
    case HOOK_ABILITY_USE:
        HandleAbilityUse(context);
        break;
    case HOOK_ITEM_USE:
        HandleItemUse(context);
        break;
    case HOOK_ABILITY_EFFECT:
        HandleAbilityEffect(context);
        break;
    case HOOK_FORM_CHANGE:
        HandleFormChange(context);
        break;
    case HOOK_ENEMY_DEFEATED:
    {
        const int slot = va_arg(context, int);
        Bof3FeedbackEvent ev =
            MakeCombatEvent(FB_CUE_ENEMY_DEFEAT, slot, slot, g_Battle.active_battler, 1.0F,
                            BossFlag() != 0U ? (FB_FLAG_BOSS | FB_FLAG_SEVERE) : 0U);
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
