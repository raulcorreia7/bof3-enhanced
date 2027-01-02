#include "engine/core/log/log.h"
#include "games/bof3/dev/dev_room_internal.h"

#include <algorithm>
#include <cstdarg>

extern "C"
{
#include "game/ability.h"
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/gene.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "area/area.h"
#include "area/map.h"
#include "audio/audio.h"
#include "battle/records.h"
#include "common/facing.h"
#include "engine/area/map/map.h"
#include "engine/emi/loader/emi.h"
#include "engine/game/00/data.h"
#include "engine/party/party/party.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "engine/state/scene/scene.h"
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/save_data.h"
#include "overlays/battle/battle/03/battle_03.h"
#include "overlays/bmagic/magic151/03/magic151_03.h"
#include "scenario/flags.h"
#include "scenario/state.h"
#include "slus/data.h"
#include "slus/exports.h"
}

namespace bof3::detail
{
static bool RefillSandbox()
{
    if (Runtime().sandbox.step == SandboxStep::Idle || g_GameMode != GAME_MODE_BATTLE ||
        g_Battle.phase.mode == BATTLE_MODE_ENTRANCE || g_Battle.phase.mode == BATTLE_MODE_RESULT)
    {
        return false;
    }
    for (int i = 0; i < std::min<int>(g_Battle.party_count, PARTY_SLOT_COUNT); ++i)
    {
        auto& chr = g_Game.members[i].chr;
        chr.hp = chr.stats.max_hp;
        chr.ap = chr.stats.max_ap;
        chr.status &= ~STATUS_KO;
    }
    for (int i = 0; i < std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT); ++i)
    {
        auto& enemy = g_BattleEnemyBattlers[i];
        enemy.hp = enemy.stats.max_hp;
        enemy.ap = enemy.stats.max_ap;
        enemy.status &= ~STATUS_KO;
    }
    return true;
}

namespace
{
using runtime::SandboxKind;
using runtime::SandboxStage;

void RestoreSandboxSelection()
{
    int& saved = Runtime().sandbox.saved_selection;
    if (saved >= 0)
    {
        g_BattleActionSelection[ABILITY_NOTING_111] = static_cast<u8>(saved);
        saved = -1;
    }
}

std::int64_t ProtectDummyHit(int id, std::int64_t value, std::va_list args)
{
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.encounter != BATTLE_ENC_BALIO_SUNDER_CAPTURE ||
        HookSystem::IsVanillaMode())
    {
        return value;
    }
    if (id == HOOK_DAMAGE)
    {
        (void)va_arg(args, int); // Attacker precedes the target on physical hits.
    }
    else if (id != HOOK_HIT_HP && id != HOOK_TURN_REGEN_HP && id != HOOK_STATUS)
    {
        return value;
    }
    const auto target = va_arg(args, int);
    if (id == HOOK_STATUS)
    {
        return value & ~(STATUS_KO | STATUS_PETRIFIED |
                         (BATTLER_IS_PLAYER(target) ? STATUS_AILMENT_MASK : 0));
    }
    if (target < 0 || target >= BATTLE_PARTY_CHARACTERS_COUNT + BATTLE_ENEMY_SLOT_COUNT ||
        value <= 0)
    {
        return value;
    }
    const int hp =
        BATTLER_IS_PLAYER(target) ? g_Game.members[target].chr.hp : ENEMY_COMBATANT(target).hp;
    return std::min<std::int64_t>(value, std::max(0, hp - 1));
}

void TickDummy()
{
    auto& session = Runtime().sandbox;
    const auto& phase = g_Battle.phase;
    if (phase.mode == BATTLE_MODE_ENTRANCE || g_Battle.encounter != BATTLE_ENC_BALIO_SUNDER_CAPTURE)
    {
        return;
    }
    // Battle_ReadCommandMenu commits both confirm and double-tap here, one tick
    // before Battle_TryEscape rejects scripted encounters.
    constexpr int kRunCommand = 4;
    constexpr int kEscapePanel = 6;
    if (phase.mode == BATTLE_MODE_COMMANDS && phase.step == kRunCommand &&
        phase.sub_step == kEscapePanel)
    {
        session.step = SandboxStep::Return;
        return;
    }
    for (int i = 0; i < std::min<int>(g_Battle.party_count, PARTY_SLOT_COUNT); ++i)
    {
        auto& chr = g_Game.members[i].chr;
        chr.hp = std::max<u16>(1, chr.hp);
        chr.ap = chr.stats.max_ap;
        chr.status &= ~(STATUS_KO | STATUS_AILMENT_MASK);
    }
    for (int i = 0; i < std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT); ++i)
    {
        auto& enemy = g_BattleEnemyBattlers[i];
        // Retail skips damage entirely for the capture encounter's 0xffff HP sentinel.
        constexpr u16 kPunchingBagHp = 30000;
        if (enemy.stats.max_hp != kPunchingBagHp || enemy.hp <= 1 ||
            (phase.mode == BATTLE_MODE_COMMANDS && phase.step == 0))
        {
            enemy.hp = enemy.base.max_hp = enemy.stats.max_hp = kPunchingBagHp;
        }
        enemy.status &= ~(STATUS_KO | STATUS_PETRIFIED);
    }
}

void ApplySandboxAura(const runtime::PreviewAura& aura)
{
    auto& receiver = g_BattleEnemyBattlers[0];
    receiver.status |= aura.status;
    switch (aura.flags)
    {
    case SceneAuraWardBarrier:
        receiver.turn.damage_flags.value |= BATTLER_DAMAGE_DEFENDING;
        break;
    case SceneAuraStanceFocus:
        if (!aura.hint)
        {
            receiver.focus_counter = 1;
        }
        else
        {
            receiver.turn.damage_flags.value |=
                aura.hint == 11 ? BATTLER_DAMAGE_LEARNING : BATTLER_DAMAGE_EXAMINING;
        }
        break;
    case SceneAuraStatBuff:
        receiver.stat_multipliers[aura.hint] = 1;
        break;
    case SceneAuraStatDebuff:
        receiver.stat_multipliers[0] = -1;
        break;
    case SceneAuraVulnCurse:
        receiver.turn.action_flags.value |= BATTLER_ACTION_HOLY_RESIST_ZERO;
        break;
    case SceneAuraVulnFire:
        receiver.turn.action_flags.value |= BATTLER_ACTION_FIRE_RESIST_ZERO;
        break;
    default:
        break;
    }
}

u8 SandboxTarget(int ability, bool enemy)
{
    const int flags = ability == runtime::kSandboxAttack ? static_cast<int>(ABILITY_AIM_ONE_ENEMY)
                                                         : g_Abilities[ability].targeting_flags;
    const bool enemy_side = ((flags & ABILITY_TARGET_FLAG_OPPONENT) != 0) != enemy;
    if (!(flags & ABILITY_TARGET_FLAG_ALL))
    {
        return enemy_side ? BATTLE_PARTY_CHARACTERS_COUNT : 0;
    }
    if ((flags & ABILITY_TARGET_FLAG_BOTH_SIDES) && !(flags & ABILITY_TARGET_FLAG_SELECT))
    {
        return BATTLE_TARGET_BOTH_SIDES;
    }
    return enemy_side ? BATTLE_TARGET_ENEMY_SIDE : BATTLE_TARGET_PARTY_SIDE;
}

bool ArmSandboxTurn(const SandboxStage& stage)
{
    auto& step = Runtime().sandbox.step;
    const auto& phase = g_Battle.phase;
    if (phase.mode == BATTLE_MODE_COMMANDS && phase.step == 0)
    {
        if (stage.kind != SandboxKind::Aura && step == SandboxStep::Watching)
        {
            // A low-level party must survive ordinary damage between practice rounds.
            if (stage.loop)
            {
                for (int i = 0; i < std::min<int>(g_Battle.party_count, PARTY_SLOT_COUNT); ++i)
                {
                    auto& hp = g_Game.members[i].chr.stats.max_hp;
                    hp = std::max<u16>(hp, 999);
                }
                for (int i = 0; i < std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT);
                     ++i)
                {
                    auto& hp = g_BattleEnemyBattlers[i].stats.max_hp;
                    hp = std::max<u16>(hp, 9999);
                }
            }
            (void)RefillSandbox();
            g_Battle.flags |= BATTLE_STATE_COMMAND_ARMED;
            step = SandboxStep::Armed;
        }
        return false;
    }
    if (stage.kind == SandboxKind::Aura && phase.mode == BATTLE_MODE_COMMANDS && phase.step >= 2)
    {
        ApplySandboxAura(runtime::kPreviewAuras[static_cast<std::size_t>(stage.effect)]);
        step = SandboxStep::Finished;
        return false;
    }
    if (step == SandboxStep::Playing && phase.mode == BATTLE_MODE_ROUND_END)
    {
        RestoreSandboxSelection();
        step = stage.loop ? SandboxStep::Watching : SandboxStep::Finished;
        return false;
    }
    return step == SandboxStep::Armed;
}

bool SelectSandboxModule(int effect)
{
    const int selection = runtime::SandboxEffectModuleSelection(effect);
    if (selection <= 0)
    {
        return false;
    }
    if (Runtime().sandbox.saved_selection < 0)
    {
        Runtime().sandbox.saved_selection = g_BattleActionSelection[ABILITY_NOTING_111];
    }
    g_BattleActionSelection[ABILITY_NOTING_111] = static_cast<u8>(selection);
    return true;
}

void PrepareSandboxDragon(const SandboxStage& stage)
{
    if (stage.effect == ABILITY_ACCESSION)
    {
        // The command menu normally seeds the message panel. Accession shows
        // the disc form name before the queued event selects its text slot.
        Battle_SetSlotEvent(0, 1, 1, 0, 1, g_TextVariable14);
        const int form = stage.dragon < 0 ? DRAGON_FORM_TRYGON : stage.dragon;
        g_Battle.gene_count = 0;
        g_Battle.gene_ap_cost = 0;
        for (const auto gene : g_DragonFormRecipes[form - DRAGON_FORM_TRUE_KAISER])
        {
            if (gene < GENE_ID_COUNT)
            {
                g_Battle.genes[g_Battle.gene_count++] = gene;
                g_Battle.gene_ap_cost += g_GeneAPCosts[gene];
            }
        }
        auto& ryu = g_Game.members[0].chr;
        ryu.stats.max_ap = std::max<u16>(ryu.stats.max_ap, g_Battle.gene_ap_cost + 100);
        ryu.ap = ryu.stats.max_ap;
    }
    if (stage.effect == ABILITY_RESTORE_FORM || stage.effect == ABILITY_ACCESSION)
    {
        s_BattleBattlerTemplates[0] = g_Game.members[0];
        g_Battle.saved_party_count = g_Battle.party_count;
    }
}

void PrepareSandboxRevival(bool enemy)
{
    if (enemy)
    {
        g_Game.members[0].chr.status |= STATUS_KO;
        g_Game.members[0].chr.hp = 0;
    }
    else
    {
        g_BattleEnemyBattlers[0].status |= STATUS_KO;
        g_BattleEnemyBattlers[0].hp = 0;
    }
}

struct SandboxTurn
{
    bool enemy;
    u8 caster;
    bool effect_module;
    int ability_id;
    u8 action;
    u8 target;
    bool revive;
};

SandboxTurn PlanSandboxTurn(const SandboxStage& stage)
{
    const bool enemy = stage.caster == runtime::kSandboxEnemy;
    const u8 caster = enemy ? BATTLE_PARTY_CHARACTERS_COUNT : 0;
    const bool effect_module = stage.kind == SandboxKind::EffectModule;
    const int ability_id = effect_module ? static_cast<int>(ABILITY_NOTING_111) : stage.effect;
    const u8 action = !effect_module && stage.effect == runtime::kSandboxAttack
                          ? BATTLE_ACTION_ATTACK
                          : BATTLE_ACTION_ABILITY;
    u8 target = SandboxTarget(ability_id, enemy);
    const bool revive =
        !effect_module && stage.kind != SandboxKind::Dummy &&
        (stage.effect == ABILITY_RAISE_DEAD || stage.effect == ABILITY_RESURRECT ||
         stage.effect == ABILITY_RAISE_DEAD_SKILL || stage.effect == ABILITY_RESURRECT_SKILL);
    if (revive)
    {
        target = enemy ? 0 : BATTLE_PARTY_CHARACTERS_COUNT;
    }
    return {enemy, caster, effect_module, ability_id, action, target, revive};
}

bool ReadyToCast(const SandboxTurn& turn)
{
    const auto& phase = g_Battle.phase;
    if (phase.mode == BATTLE_MODE_TURN_SETUP && phase.step > 0)
    {
        g_Battle.flags &= ~BATTLE_STATE_COMMAND_ARMED;
        g_Battle.turn_cursor = 0;
        g_Battle.turn_count = 1;
        g_Battle.turn_order[0] = turn.caster;
        if (!turn.enemy)
        {
            auto& command = g_Game.members[0].u.turn.command;
            command.type = turn.action;
            command.id = static_cast<u8>(turn.ability_id);
            command.target = turn.target;
        }
    }
    return phase.mode == BATTLE_MODE_TURNS && phase.step == 0 && phase.sub_step == 1 &&
           g_Battle.active_battler == turn.caster && g_Battle.action;
}

// Keep the retail command, archive load, action animation and round-end handlers.
// One turn per round prevents a second actor from interrupting a loop.
void TickSandboxAction(const SandboxStage& stage)
{
    auto& step = Runtime().sandbox.step;
    if (!g_Battle.enemy_count || !g_Battle.party_count || step == SandboxStep::Finished)
    {
        return;
    }
    if (!ArmSandboxTurn(stage))
    {
        return;
    }
    const auto turn = PlanSandboxTurn(stage);
    if (!ReadyToCast(turn))
    {
        return;
    }
    const auto& [enemy, caster, effect_module, ability_id, action, target, revive] = turn;
    if (effect_module && !SelectSandboxModule(stage.effect))
    {
        return;
    }
    if (revive)
    {
        PrepareSandboxRevival(enemy);
    }
    if (!effect_module)
    {
        PrepareSandboxDragon(stage);
    }
    auto& ap = enemy ? g_BattleEnemyBattlers[0].ap : g_Game.members[0].chr.ap;
    ap = std::max<u16>(ap, g_Abilities[ability_id].cost);
    // Enemy AI chooses its action during TurnNextPick. Replace it only after that choice.
    g_Battle.action_type = action;
    g_Battle.action->type = action;
    g_Battle.action->ability_id = static_cast<u16>(ability_id);
    g_Battle.target_selector = target;
    if (enemy)
    {
        g_BattleEnemyBattlers[0].turn.command.target = target;
    }
    step = SandboxStep::Playing;
    core::Log::Info("dev", "Sandbox turn {}={} caster={} target={}",
                    effect_module ? "bmagic" : "ability", stage.effect, caster, target);
}

void LaunchSandboxMenu(SandboxKind kind)
{
    if (kind == SandboxKind::Menu)
    {
        g_GameRequest = GAME_REQUEST_MENU;
    }
    else
    {
        // GAME_REQUEST_SHOP opens the party swap screen. The shop overlay
        // dispatches its merchant screen from step zero with a stock record.
        g_MenuFontParam = -2;
        g_ShopScreenType = 0;
        g_ShopStockParam = SHOP_MCNEIL_GENERAL;
        g_MenuStep = {};
        g_GameEntrySubstate = 0;
        g_GameMode = GAME_MODE_SHOP;
    }
}

void PrepareBossEntrance(const SandboxStage& stage)
{
    if (stage.encounter == BATTLE_ENC_GAIST)
    {
        for (u32 flag = 55; flag <= 58; ++flag)
        {
            SYS_SetFlag(g_SceneFlags, flag);
        }
    }
    if (stage.encounter == BATTLE_ENC_MYRIA || stage.encounter == BATTLE_ENC_DRAGON_LORD)
    {
        const bool myria = stage.encounter == BATTLE_ENC_MYRIA;
        Game_RequestAreaChange(static_cast<u16>(stage.area),
                               myria ? TO_COORD(22) : TO_COORD_HALF(32),
                               myria ? TO_COORD(18) : TO_COORD_HALF(38),
                               static_cast<u8>(AREA_ENTRY_MAP_LOADING | (myria ? 0 : 9)));
        g_GamePrevSelection = GAME_NONE;
        if (myria)
        {
            g_GameEntryMode = GAME_NONE;
            g_GameRequestType = GAME_NONE;
        }
    }
}

void LaunchSandbox(const SandboxStage& stage)
{
    if (stage.kind == SandboxKind::Dummy)
    {
        PrepareDummyParty();
    }
    if (stage.kind == SandboxKind::Menu || stage.kind == SandboxKind::Shop)
    {
        LaunchSandboxMenu(stage.kind);
        return;
    }
    if (stage.kind == SandboxKind::Field && stage.area == AREA_ID_ANGEL_TOWER_OUTSIDE)
    {
        // Use the seal chamber entrance after Garr's flashback. The ordinary
        // area warp centers the party on the exterior treasure balcony.
        SYS_ClearFlag(g_SceneFlags, 0x3D);
        SYS_ClearFlag(g_SceneFlags, 4);
        SYS_SetFlag(g_SceneFlags, 5);
        Game_RequestAreaChange(AREA_ID_ANGEL_TOWER_OUTSIDE, TO_COORD(72), TO_COORD(88),
                               AREA_ENTRY_MAP_LOADING | FACING_UP);
        g_GamePrevSelection = GAME_NONE;
        return;
    }
    // The retail arena owns backdrop, encounter data, lights and scripted actors.
    const auto kind = stage.encounter > 0    ? PendingKind::Encounter
                      : stage.formation >= 0 ? PendingKind::Formation
                                             : PendingKind::Warp;
    QueuePending(kind, stage.area, stage.formation, stage.encounter, 0);
    Runtime().pending.stage_preview = true;
    PrepareBossEntrance(stage);
}

void PrepareSandboxChapter(const SandboxStage& stage)
{
    int chapter = -1;
    switch (stage.area)
    {
    case AREA_ID_ANGEL_TOWER_OUTSIDE:
    case AREA_ID_CLIFF_GAIST:
        chapter = SCENARIO_JUNK_TOWN;
        break;
    case AREA_ID_ZIG_BOAT_ARRIVAL:
        chapter = SCENARIO_SHISU;
        break;
    case AREA_ID_MYRIA_STATION_MYRIA_FIGHT:
        chapter = SCENARIO_MYRIA_STATION;
        break;
    case AREA_ID_EDEN_TEEPO_FIGHT:
        chapter = SCENARIO_DESERT_OF_DEATH;
        break;
    default:
        return;
    }
    g_ScenarioState.scenario_id = static_cast<s8>(chapter);
    g_ScenarioState.step = 0;
    g_ScenarioState.sub_step = 0;
    g_SceneFlags = reinterpret_cast<u32*>(g_SaveData.scene_flag_rows[chapter]);
    Scene_LoadOverlay();
}

void TickSandboxBattle(const SandboxStage& stage)
{
    auto& session = Runtime().sandbox;
    if (!session.entered_battle && stage.kind == SandboxKind::Dummy)
    {
        session.protection = HookSystem::ScopedSlot(HookSlot::Sandbox, ProtectDummyHit, nullptr);
    }
    session.entered_battle = true;
    if (g_Battle.phase.mode == BATTLE_MODE_RESULT)
    {
        RestoreSandboxSelection();
        session.step = SandboxStep::Return;
        return;
    }
    if (stage.kind == SandboxKind::Dummy)
    {
        TickDummy();
        if (session.step == SandboxStep::Return || stage.effect < 0)
        {
            return;
        }
    }
    else if (stage.kind != SandboxKind::Ability && stage.kind != SandboxKind::EffectModule &&
             stage.kind != SandboxKind::Aura)
    {
        return;
    }
    TickSandboxAction(stage);
}

bool BeginSandbox(runtime::SandboxStage stage, bool lab)
{
    if (stage.kind == runtime::SandboxKind::Dummy)
    {
        if (!lab || HookSystem::IsVanillaMode() ||
            Runtime().state.map_state != MapBuildState::Ready)
        {
            return false;
        }
        stage.encounter = BATTLE_ENC_BALIO_SUNDER_CAPTURE;
    }
    if (stage.encounter > 0)
    {
        const auto row = ScriptedCatalogEntry(stage.encounter);
        if (!row)
        {
            return false;
        }
        stage.area = row->area;
    }
    if (stage.encounter == BATTLE_ENC_GAIST && stage.caster == runtime::kSandboxParty)
    {
        stage.caster = CHAR_ID_RYU_ADULT;
    }
    Runtime().sandbox = {stage, SandboxStep::Chapter, Runtime().state, Runtime().active_bgm_id};
    ClearCatalogCaches();
    BookmarkBattlePreviewIfInDevRoom();
    return true;
}

bool StartSandbox(const SandboxStage& request)
{
    if (SandboxActive() || !Runtime().state.enabled || !FieldIdle() ||
        Runtime().pending.kind != PendingKind::None || !EMI_IsReady() ||
        !ValidSandboxStage(request, AREA_COUNT, BATTLE_ENC_COUNT))
    {
        return false;
    }
    const bool lab = g_GameAreaId == kDevRoomAreaID && Runtime().fsm.IsInDevRoom();
    if (!lab && !CanSafelyEnterDevRoomFromField())
    {
        return false;
    }
    return BeginSandbox(request, lab);
}

}

runtime::SandboxServices& SandboxAPI()
{
    static runtime::SandboxServices services{StartSandbox, SandboxActive, RefillSandbox,
                                             FinishSandbox};
    return services;
}

bool SandboxActive()
{
    return Runtime().sandbox.step != SandboxStep::Idle;
}

void FinishSandbox()
{
    if (SandboxActive())
    {
        RestoreSandboxSelection();
        Runtime().state = Runtime().sandbox.bookmark;
        Runtime().active_bgm_id = Runtime().sandbox.bgm;
        ClearCatalogCaches();
        Runtime().pending = {};
        Runtime().sandbox = {};
    }
}

static void TickSandboxField(const SandboxStage& stage, SandboxStep& step)
{
    if (!FieldIdle() || !EMI_IsReady())
    {
        return;
    }
    const auto id = static_cast<u8>(stage.caster);
    switch (step)
    {
    case SandboxStep::Chapter:
        PrepareSandboxChapter(stage);
        step = stage.caster >= 0 ? SandboxStep::PartyCode : SandboxStep::Launch;
        break;
    case SandboxStep::PartyCode:
        EMI_PartyLoadCode(id, GAME_NONE, GAME_NONE);
        step = SandboxStep::PartyArt;
        break;
    case SandboxStep::PartyArt:
        EMI_PartyLoad(id, GAME_NONE, GAME_NONE, EMI_FAMILY_PL);
        step = SandboxStep::Launch;
        break;
    case SandboxStep::Launch:
        if (stage.caster >= 0)
        {
            g_Game.party_size = 1;
            for (auto& order : g_SaveData.party.order)
            {
                std::ranges::fill(order, GAME_NONE);
                order[0] = id;
            }
            Party_BattlersBuild(PARTY_ORDER_FIELD);
            Party_LoadPalettes();
            (void)DevRoomHealParty();
            (void)DevRoomUnlockGenes();
        }
        LaunchSandbox(stage);
        step = SandboxStep::Watching;
        break;
    default:
        break;
    }
}

void TickSandbox()
{
    auto& step = Runtime().sandbox.step;
    const auto& stage = Runtime().sandbox.stage;
    if (g_GameMode == GAME_MODE_BATTLE)
    {
        TickSandboxBattle(stage);
        return;
    }
    if (Runtime().sandbox.entered_battle)
    {
        RestoreSandboxSelection();
        step = SandboxStep::Return;
        return;
    }
    TickSandboxField(stage, step);
}

} // namespace bof3::detail
