#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "slus/data.h"
#include "victory.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <game/character.h>
#include <game/records.h>
#include <match/bss_aliases.h>
#include <menu/inventory.h>
#include <platform/native/types.h>

extern "C"
{
#include "audio/se.h"
#include "battle/functions.h"
#include "engine/input/pad/pad.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/sound.h"

#include <common/util.h>
    // NOLINTNEXTLINE(readability-identifier-naming)
    extern void UI_MessageRunScript(void);
    void CheatSetNoEncounters(int enabled);
    void CheatsReset(void);
    void CheatRestorePartyHpAp(void);
    void CheatGrantMaxZenny(void);
    void CheatPlaySpellCritVoice(int actor);
    void CheatTriggerSpellCritFlash(int actor);
    void CheatTriggerSpellCritVisual(int actor);
    // NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier)
    extern std::uint32_t Battle_AllocEffect__emi_battle_battle_03(BattleEffectMode mode,
                                                                  std::uint32_t effect_type);
    // NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

    void ApplyMessageSpeed(int multiplier);
    int ReadPartyPosition(s32* x, s32* y);
}

enum : std::uint16_t
{
    kFastStoryMaxScriptSteps = 256,
    kMessagePanelDrawState = 2,
    kMessageStateRun = 0,
    kMessageStateTick = 1,
    kMessageStateEnd = 2,
    kMessageStatePage = 3,
    kMessageStateBoxEnd = 7,
    kMessagePageLastPhase = 6,
    kVictoryStepAfterDrops = 4
};

constexpr std::uint32_t kZennyCap = 9999999U;

static int s_instant_message_active = 0;
static int s_message_reveal_armed = 0;

void CheatSetNoEncounters(int enabled)
{
    if (enabled)
    {
        g_EncounterSteps = 0;
    }
}

void CheatsReset(void)
{
    s_instant_message_active = 0;
    s_message_reveal_armed = 0;
}

namespace
{
constexpr std::uint32_t kPartyFirstSeBank = 3U;
constexpr std::uint32_t kRetailCritSfxIndex = 3U;
constexpr std::uint32_t kRetailScreenFlashEffectType = 2U;
} // namespace

void CheatPlaySpellCritVoice(int actor)
{
    if (actor < 0 || actor >= BATTLE_PARTY_CHARACTERS_COUNT ||
        g_Battle.active_battler != static_cast<u8>(actor))
    {
        return;
    }
    const u8 bank_slot = g_Game.members[actor].script_section.value;
    if (bank_slot < BATTLE_PARTY_CHARACTERS_COUNT)
    {
        // NOLINTNEXTLINE(misc-include-cleaner)
        SND_SEPlay(static_cast<u16>(EMI_SE_ID(kPartyFirstSeBank + bank_slot, kRetailCritSfxIndex)));
    }
}

void CheatTriggerSpellCritFlash(int actor)
{
    if (actor < 0 || actor >= COMBATANT_COUNT || g_Battle.active_battler != static_cast<u8>(actor))
    {
        return;
    }
    (void)Battle_AllocEffect__emi_battle_battle_03(BATTLE_EFFECT_MODE_BATTLER,
                                                   kRetailScreenFlashEffectType);
}

void CheatTriggerSpellCritVisual(int actor)
{
    CheatPlaySpellCritVoice(actor);
    CheatTriggerSpellCritFlash(actor);
}

void CheatRestorePartyHpAp(void)
{
    int i;
    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        if (g_SaveData.characters[i].stats.max_hp > 0)
        {
            g_SaveData.characters[i].hp = g_SaveData.characters[i].stats.max_hp;
            g_SaveData.characters[i].ap = g_SaveData.characters[i].stats.max_ap;
        }
    }
    for (i = 0; i < PARTY_SLOT_COUNT; ++i)
    {
        if (g_Game.members[i].chr.stats.max_hp > 0)
        {
            g_Game.members[i].chr.hp = g_Game.members[i].chr.stats.max_hp;
            g_Game.members[i].chr.ap = g_Game.members[i].chr.stats.max_ap;
        }
    }
}

void CheatGrantMaxZenny(void)
{
    g_SaveData.zenny = kZennyCap;
}

int CheatReadVictory(VictoryState* out)
{
    if (g_Battle.phase.mode != BATTLE_MODE_RESULT || !BATTLE_IS_VICTORY())
    {
        return 0;
    }
    if (out != nullptr)
    {
        unsigned i;
        out->area = g_GameArea.area_id;
        out->encounter = g_Battle.encounter;
        out->battle_count = g_SaveData.battle_count;
        out->turns = g_Battle.round;
        out->exp = g_Battle.outcome.reward_exp;
        out->zenny = g_Battle.outcome.reward_zenny;
        out->party_count = g_Battle.party_count;
        out->enemy_count = g_Battle.enemy_count;
        out->fallen = 0;
        out->wounded = 0;
        for (i = 0; i < g_Battle.party_count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
        {
            const u32 hp = g_Game.members[i].chr.hp;
            const u32 maximum = g_Game.members[i].chr.stats.max_hp;
            out->fallen += maximum > 0 && hp == 0;
            out->wounded += hp > 0 && hp <= maximum / 2;
        }
    }
    return 1;
}

void CheatSetRewards(u32 exp, s32 zenny)
{
    if (g_Battle.phase.mode == BATTLE_MODE_RESULT && BATTLE_IS_VICTORY())
    {
        g_Battle.outcome.reward_exp = exp;
        g_Battle.outcome.reward_zenny = zenny;
    }
}

static unsigned FindItemSlot(const u8* ids, const u8* counts, u8 item_id)
{
    unsigned empty = INV_SLOTS_PER_CATEGORY;
    for (unsigned slot = 0; slot < INV_SLOTS_PER_CATEGORY; ++slot)
    {
        if (ids[slot] == item_id)
        {
            return slot;
        }
        if (empty == INV_SLOTS_PER_CATEGORY && (ids[slot] == ITEM_NOTHING || counts[slot] == 0))
        {
            empty = slot;
        }
    }
    return empty;
}

static int CanAddItem(const u8* ids, const u8* counts, u8 item_id, unsigned slot)
{
    return slot < INV_SLOTS_PER_CATEGORY && (ids[slot] != item_id || counts[slot] < ITEM_STACK_MAX);
}

static void ReplayPendingDropQuantity(u8* pending_ids, u8* pending_counts, u8 drop_id,
                                      unsigned quantity)
{
    if (quantity == 0U)
    {
        return;
    }
    const unsigned slot = FindItemSlot(pending_ids, pending_counts, drop_id);
    if (slot >= INV_SLOTS_PER_CATEGORY)
    {
        return;
    }
    const unsigned total = quantity + (pending_ids[slot] == drop_id ? pending_counts[slot] : 0U);
    pending_ids[slot] = drop_id;
    pending_counts[slot] = total > ITEM_STACK_MAX ? ITEM_STACK_MAX : static_cast<u8>(total);
}

static int LeavesRoomForVictoryDrops(const u8* ids, const u8* counts, u8 item_id)
{
    const BattleOutcome* outcome = &g_Battle.outcome;
    if (g_Battle.phase.step >= kVictoryStepAfterDrops || outcome->drop_count == 0)
    {
        return 1;
    }

    // Reserve room by replaying the stock payout on copies of the ordinary inventory rows.
    u8 pending_ids[INV_SLOTS_PER_CATEGORY];
    u8 pending_counts[INV_SLOTS_PER_CATEGORY];
    memcpy(pending_ids, ids, sizeof(pending_ids));
    memcpy(pending_counts, counts, sizeof(pending_counts));
    u16 pending_quantities[UINT8_MAX + 1U] = {0};
    for (unsigned drop = 0; drop < outcome->drop_count && drop < BATTLE_DROP_COUNT_MAX; ++drop)
    {
        const u16 key = outcome->drops.items[drop];
        if ((key >> BYTE_WIDTH) == ITEM_CATEGORY_ITEM)
        {
            pending_quantities[static_cast<u8>(key)] += outcome->drops.item_counts[drop];
        }
    }

    // The rewards screen sorts packed item keys before paying them out.
    for (unsigned drop_id = 1; drop_id <= UINT8_MAX; ++drop_id)
    {
        ReplayPendingDropQuantity(pending_ids, pending_counts, static_cast<u8>(drop_id),
                                  pending_quantities[drop_id]);
    }
    const unsigned slot = FindItemSlot(pending_ids, pending_counts, item_id);
    return CanAddItem(pending_ids, pending_counts, item_id, slot);
}

int GrantVictoryConsumable(u8 item_id)
{
    if (!CheatReadVictory(nullptr) || item_id == ITEM_NOTHING || item_id >= ITEM_COUNT)
    {
        return 0;
    }

    // Match Item_Add's slot order without touching its scratch status byte.
    u8* ids = g_SaveData.inventory_ids[ITEM_CATEGORY_ITEM];
    u8* counts = g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM];
    const unsigned slot = FindItemSlot(ids, counts, item_id);
    if (!CanAddItem(ids, counts, item_id, slot) || !LeavesRoomForVictoryDrops(ids, counts, item_id))
    {
        return 0;
    }
    counts[slot] = ids[slot] == item_id ? counts[slot] + 1U : 1U;
    ids[slot] = item_id;
    return 1;
}

static bool AdvanceMessageTick(int instant)
{
    if (g_UIMessageState.state == kMessageStateRun)
    {
        UI_MessageRunScript();
        return true;
    }
    if (g_UIMessageState.state != kMessageStateTick)
    {
        return false;
    }
    if (instant != 0 || --g_UIMessageState.count == 0)
    {
        g_UIMessageState.count = 0;
        g_UIMessageState.state = kMessageStateRun;
        if (instant != 0)
        {
            UI_MessageRunScript();
        }
    }
    return true;
}

static void StepMessageReveal(int steps, int instant)
{
    if (g_UIPanelTasks[0].state != kMessagePanelDrawState || g_UIMessageState.cursor == nullptr)
    {
        return;
    }
    for (int step = 0; step < steps; ++step)
    {
        if (!AdvanceMessageTick(instant))
        {
            return;
        }
    }
}

static int IsMessagePanelOpen()
{
    return g_UIPanelTasks[0].active != 0 && g_UIPanelTasks[0].panel == 0 &&
           g_UIPanelTasks[0].mode == 0;
}

static void ArmMessageReveal()
{
    const bool revealing =
        g_UIMessageState.state == kMessageStateRun || g_UIMessageState.state == kMessageStateTick;
    if (!revealing)
    {
        s_message_reveal_armed = 0;
    }
    else if (!s_message_reveal_armed)
    {
        // Ignore the button that opened the current page; arm for the next press.
        s_message_reveal_armed = 1;
    }
    else if (g_PadStates[0].pressed != 0)
    {
        // A press during reveal completes the page instead of being discarded.
        // The pad state refreshes in this frame, so the same press cannot also advance it.
        StepMessageReveal(kFastStoryMaxScriptSteps, 1);
    }
}

static void FinishInstantMessage()
{
    if ((g_UIMessageState.state == kMessageStateEnd ||
         g_UIMessageState.state == kMessageStatePage) &&
        g_UIMessageState.step == 0)
    {
        g_UIMessageState.flags |= FRONTEND_FLAG_ADVANCE_REQUEST;
    }
    else
    {
        g_UIMessageState.flags &= (u16)~FRONTEND_FLAG_ADVANCE_REQUEST;
    }
    if (g_UIMessageState.state == kMessageStatePage && g_UIMessageState.step == 1)
    {
        g_UIMessageState.count = 0;
        g_UIMessageState.phase = std::max<int>(g_UIMessageState.phase, kMessagePageLastPhase);
    }
    else if (g_UIMessageState.state == kMessageStateBoxEnd && g_UIMessageState.step == 0)
    {
        g_UIMessageState.count = 0;
    }
}

void ApplyMessageSpeed(int multiplier)
{
    const int instant = multiplier <= 0;
    if (!instant && s_instant_message_active)
    {
        g_UIMessageState.flags &= (u16)~FRONTEND_FLAG_ADVANCE_REQUEST;
    }
    s_instant_message_active = instant;
    if (!IsMessagePanelOpen())
    {
        s_message_reveal_armed = 0;
        if (instant)
        {
            g_UIMessageState.flags &= (u16)~FRONTEND_FLAG_ADVANCE_REQUEST;
        }
        return;
    }
    ArmMessageReveal();
    if (multiplier == 1)
    {
        return;
    }
    const int steps = std::min(multiplier - 1, static_cast<int>(kFastStoryMaxScriptSteps));
    StepMessageReveal(instant ? kFastStoryMaxScriptSteps : steps, instant);
    if (instant)
    {
        FinishInstantMessage();
    }
}

int ReadPartyPosition(s32* x, s32* y)
{
    if (x == nullptr || y == nullptr)
    {
        return 0;
    }
    *x = g_PartyPos.x.fixed;
    *y = g_PartyPos.y.fixed;
    return 1;
}
