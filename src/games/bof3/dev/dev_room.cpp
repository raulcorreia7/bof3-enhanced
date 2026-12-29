#include "compat/psx/cdrom/disc.h"
#include "engine/core/log/log.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/dev/dev_room_internal.h"
#include "games/bof3/feedback/feedback_queue.h"
#include "games/bof3/mods/record_name.h"
#include "games/bof3/runtime_lifecycle.h"
#include "games/bof3/sim/sim_setup.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <utility>
#include <vector>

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
// area/map.h defines WorldMapPoint consumed while parsing engine data.h.
// NOLINTNEXTLINE(misc-include-cleaner)
#include "area/map.h"
#include "audio/bgm.h"
#include "battle/handlers.h"
#include "battle/records.h"
#include "common/facing.h"
#include "engine/area/collision/collision.h"
#include "engine/area/encounter/encounter.h"
#include "engine/area/map/map.h"
#include "engine/emi/loader/emi.h"
#include "engine/game/00/data.h"
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/party/party/party.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/save_data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/exports.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/sound.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "scenario/flags.h"
#include "scenario/state.h"
#include "sys/actor.h"
}

#undef g_AreaLoads

namespace bof3::detail
{
namespace
{
namespace layout = bof3::detail;

constexpr int kDevAreaChangeEntry = 16;
constexpr std::uint32_t kDevFacingRight = 0U;
constexpr int kDevBattleStartGraceTicks = 120;
constexpr int kDevMaxBgmID = 255;

constexpr int kDevFlagKindScenario = 0;
constexpr int kDevFlagKindEvent = 1;
constexpr int kDevFlagKindSearch = 2;
constexpr int kDevFlagKindChest = 3;
constexpr int kDevFlagKindGame = 4;
constexpr int kDevSpritePartPage = 0;
constexpr int kDevSpritePartRow = 1;
constexpr int kDevSpritePartClut = 2;
constexpr int kDevSpritePartPalette = 3;
constexpr int kDevSpritePartMirror = 4;
constexpr int kDevSpritePartDirection = 5;
constexpr int kDevSpritePageCount = 4;
constexpr int kDevSpriteRowCount = 31;
constexpr int kDevSpriteClutCount = 16;
constexpr int kDevSpriteDirectionCount = 4;
constexpr int kDevScenarioCount = SCENARIO_COUNT;
constexpr int kDevFlagBitsPerByte = 8;
constexpr int kDevScenarioFlagBits = SCENARIO_COUNT * SCENE_FLAG_ROW_BYTES * kDevFlagBitsPerByte;
constexpr int kDevEventFlagBits = SCENE_EVENT_FLAG_BYTES * kDevFlagBitsPerByte;
constexpr int kDevSearchFlagBits = SEARCH_SPOT_FLAG_BYTES * kDevFlagBitsPerByte;
constexpr int kDevChestFlagBits = CHEST_FLAG_BYTES * kDevFlagBitsPerByte;
constexpr int kDevGameFlagBits = kDevFlagBitsPerByte;
constexpr u8 kDevAllFlagsSet = 0xFF;

constexpr std::array<const char*, kDevScenarioCount> kDevScenarioNames = {
    "New Game",      "Cedar Woods", "McNeil Manor", "Wyndia",      "Momo Tower",
    "Contest",       "Rhapala",     "Angel Tower",  "Adult Dauna", "Hidden Factory",
    "Junk Town",     "Shisu",       "Black Ship",   "Dragnier",    "Desert of Death",
    "Myria Station", "Title",       "Ending",       "Unused 18",   "Unused 19",
};

constexpr u32 kDevEntryGameFlagMask =
    GAME_FLAG_SCRIPT_ACTIVE | GAME_FLAG_MENU_LOCK | GAME_FLAG_SCROLL_LOCK;
constexpr u32 kDevEntryWalkFlagMask = AREA_WALK_TRANSITION | AREA_WALK_ACCEPT_LOCK;

DevRoomRuntime s_runtime{};
psx::IDiscSource* s_disc = nullptr;

int WrapCycle(int value, int delta, int count)
{
    if (count <= 0)
    {
        return 0;
    }
    return ((value + delta) % count + count) % count;
}

bool CanSafelyEnterDevRoomFromField() noexcept;

using runtime::SandboxStage;

bool SandboxActive()
{
    return Runtime().sandbox.step != SandboxStep::Idle;
}

void FinishSandbox()
{
    if (SandboxActive())
    {
        RestoreSandboxSelection();
        s_runtime.state = Runtime().sandbox.bookmark;
        s_runtime.active_bgm_id = Runtime().sandbox.bgm;
        ClearCatalogCaches();
        s_runtime.pending = {};
        Runtime().sandbox = {};
    }
}

bool StartSandbox(const SandboxStage& request)
{
    if (SandboxActive() || !s_runtime.state.enabled || !FieldIdle() ||
        s_runtime.pending.kind != PendingKind::None || !EMI_IsReady() ||
        !ValidSandboxStage(request, AREA_COUNT, BATTLE_ENC_COUNT))
    {
        return false;
    }
    const bool lab = g_GameAreaId == kDevRoomAreaID && s_runtime.fsm.IsInDevRoom();
    if (!lab && !CanSafelyEnterDevRoomFromField())
    {
        return false;
    }
    auto stage = request;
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
    Runtime().sandbox = {stage, SandboxStep::Chapter, s_runtime.state, s_runtime.active_bgm_id};
    ClearCatalogCaches();
    BookmarkBattlePreviewIfInDevRoom();
    return true;
}

runtime::SandboxServices s_services{StartSandbox, SandboxActive, RefillSandbox, FinishSandbox};

int DevRoomExtensionCount()
{
    return static_cast<int>(s_runtime.registry.extensions.size());
}

bool DevRoomExtensionAt(int index, runtime::DevRoomExtension& out)
{
    if (index == runtime::kSandboxQuery)
    {
        out = {.name = "sandbox.1", .context = &s_services};
        return true;
    }
    if (index < 0 || std::cmp_greater_equal(index, s_runtime.registry.extensions.size()))
    {
        return false;
    }
    out = s_runtime.registry.extensions[static_cast<std::size_t>(index)].value;
    return true;
}

int DevRoomWorldExtensionCount()
{
    return static_cast<int>(s_runtime.registry.world_extensions.size());
}

bool DevRoomWorldExtensionAt(int index, runtime::DevRoomWorldExtension& out)
{
    if (index < 0 || std::cmp_greater_equal(index, s_runtime.registry.world_extensions.size()))
    {
        return false;
    }
    out = s_runtime.registry.world_extensions[static_cast<std::size_t>(index)].value;
    return true;
}

// ---- Safe entry gate, blocker isolation, and unauthorized entry guard --------

[[nodiscard]] bool CanSafelyEnterDevRoomFromField() noexcept
{
    const layout::DevRoomEntryGateInputs in{
        .is_game_update_main = g_SysThreads[0].entry == Game_UpdateMain,
        .is_field_mode = g_GameMode == GAME_MODE_FIELD,
        .scenario_id = static_cast<int>(g_ScenarioState.scenario_id),
        .area_id = static_cast<int>(g_GameAreaId),
        .blocking_game_flags = static_cast<u32>(g_Game.flags) & kDevEntryGameFlagMask,
        .blocking_walk_flags = static_cast<u32>(g_AreaWalkFlags) & kDevEntryWalkFlagMask,
        .area_scroll_mode = g_AreaScrollMode,
        .scene_event_mode = static_cast<int>(g_SaveData.scene_event.mode),
        .area_request_id = static_cast<int>(g_GameRequest),
    };
    return layout::CanSafelyEnterDevRoomFromField(in);
}

void CaptureEntryEncounterCounters() noexcept
{
    if (!s_runtime.state.entry_blockers.captured)
    {
        s_runtime.state.entry_blockers.Capture(0U, 0U, 0U, 0U, 0U,
                                               static_cast<std::uint16_t>(g_EncounterSteps),
                                               g_ScenarioState.last_encounter_steps);
    }
    g_EncounterSteps = 0U;
}

void RestoreEntryBlockers() noexcept
{
    const layout::EntryBlockerSnapshot& snap = s_runtime.state.entry_blockers;
    if (snap.captured)
    {
        g_EncounterSteps = static_cast<s16>(snap.encounter_steps);
        g_ScenarioState.last_encounter_steps = snap.last_encounter_steps;
        s_runtime.state.entry_blockers.Clear();
    }
}

int PickSafeRedirectArea() noexcept
{
    const int last = static_cast<int>(g_GameLastAreaId);
    if (last >= 0 && last < AREA_COUNT && last != kDevRoomAreaID)
    {
        return last;
    }
    return 0;
}

void GuardUnauthorizedDevRoomEntry()
{
    if (!s_runtime.state.IsEntryAuthorized() && std::cmp_equal(g_GameRequest, kDevRoomAreaID))
    {
        core::Log::Warn("dev", "Cleared unauthorized area request into Dev Room area {}",
                        kDevRoomAreaID);
        g_GameRequest = 0;
    }
    const bool in_field_or_load =
        g_GameMode == GAME_MODE_FIELD || g_GameMode == GAME_MODE_AREA_LOAD;
    if (!in_field_or_load || std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return;
    }
    if (s_runtime.state.IsEntryAuthorized())
    {
        return;
    }
    const int safe_area = PickSafeRedirectArea();
    core::Log::Warn("dev", "Blocked non-menu entry into Dev Room area {}; redirecting to area {}",
                    kDevRoomAreaID, safe_area);
    s_runtime.state.DisarmMenuTransition();
    QueuePending(PendingKind::Return, safe_area, 0, 0, 0);
}

void SaveLastFieldContextIfRetail()
{
    if (std::cmp_not_equal(g_GameLastAreaId, kDevRoomAreaID) && g_GameLastAreaId < AREA_COUNT)
    {
        Runtime().fsm.ctx.saved_last_area_id = static_cast<int>(g_GameLastAreaId);
        Runtime().fsm.ctx.saved_last_x = static_cast<int>(g_GameLastX);
        Runtime().fsm.ctx.saved_last_y = static_cast<int>(g_GameLastY);
        Runtime().fsm.ctx.saved_last_cell_type = static_cast<std::uint8_t>(g_GameLastCellType);
    }
}

void ResolveAreaChangeEntry(int area, u32& target_x, u32& target_y, u8& target_facing)
{
    target_x = static_cast<u32>(kDevAreaChangeEntry) << kDevPositionFixedShift;
    target_y = static_cast<u32>(kDevAreaChangeEntry) << kDevPositionFixedShift;
    target_facing = static_cast<u8>(kDevFacingRight);
    if (Runtime().pending.stage_preview)
    {
        switch (area)
        {
        case AREA_ID_ZIG_BOAT_ARRIVAL:
            target_x = target_y = TO_COORD(25);
            target_facing = AREA_ENTRY_MAP_LOADING;
            return;
        case AREA_ID_CAER_XHAN_LIFT_RIDE:
            target_x = TO_COORD(28);
            target_y = TO_COORD(12);
            target_facing = AREA_ENTRY_MAP_LOADING | FACING_UP_LEFT;
            return;
        case AREA_ID_LOOP_ELEVATOR:
            target_x = TO_COORD(4) + COORD_HALF;
            target_y = TO_COORD(10);
            target_facing = AREA_ENTRY_MAP_LOADING;
            return;
        }
    }
    if (Runtime().pending.kind == PendingKind::Encounter)
    {
        const auto row = ScriptedCatalogEntry(Runtime().pending.encounter);
        // Zone 5 owns the two forge pulses. An outdoor load followed by a
        // teleport to the duel mark leaves the tripods unlit.
        if (area == AREA_ID_CLIFF_GAIST && Runtime().pending.encounter == BATTLE_ENC_GAIST)
        {
            constexpr int kForgeX = 33;
            constexpr int kForgeY = 116;
            target_x = TO_COORD(kForgeX);
            target_y = TO_COORD_HALF(kForgeY);
            target_facing = FACING_LEFT;
            return;
        }
        if (row && row->area == area && row->id >= BATTLE_ENC_CONTEST_CLAW &&
            row->id <= BATTLE_ENC_CONTEST_GARR)
        {
            constexpr int kCell = 1 << kDevPositionFixedShift;
            target_x = static_cast<u32>(row->x * kCell);
            target_y = static_cast<u32>(row->y * kCell);
            constexpr std::array<int, 5> kContestRoutes{10, 11, 12, FACING_DOWN_LEFT,
                                                        FACING_UP_RIGHT};
            target_facing = static_cast<u8>(AREA_ENTRY_MAP_LOADING |
                                            kContestRoutes[row->id - BATTLE_ENC_CONTEST_CLAW]);
            return;
        }
    }
    if (area == kDevRoomAreaID)
    {
        const bool returning_from_battle = Runtime().fsm.phase == layout::Phase::Transitioning &&
                                           Runtime().fsm.prev_phase == layout::Phase::BattlePreview;
        const layout::GridPoint spawn = returning_from_battle
                                            ? Runtime().fsm.ctx.battle_return_position
                                            : layout::GridPoint{kHubX, kHubY};
        target_x = static_cast<u32>(spawn.x) << kDevPositionFixedShift;
        target_y = static_cast<u32>(spawn.y) << kDevPositionFixedShift;
        target_facing = static_cast<u8>(
            returning_from_battle ? Runtime().fsm.ctx.battle_return_facing : layout::kFacingEast);
        return;
    }
    if (Runtime().pending.kind == PendingKind::Return &&
        (Runtime().pending.return_x != 0 || Runtime().pending.return_y != 0))
    {
        target_x = static_cast<u32>(Runtime().pending.return_x);
        target_y = static_cast<u32>(Runtime().pending.return_y);
        target_facing = static_cast<u8>(Runtime().pending.return_facing);
    }
}

void PrepareAreaChange(int area)
{
    if (area == kDevRoomAreaID && std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID))
    {
        if (!s_runtime.state.IsEntryAuthorized())
        {
            core::Log::Warn("dev", "Blocked non-menu area change into Dev Room area {}", area);
            return;
        }
        if (s_runtime.fsm.phase == layout::Phase::Inactive)
        {
            (void)s_runtime.fsm.BeginEnterGrandHall(
                static_cast<int>(g_GameAreaId), g_Game.members[0].pos.x.fixed,
                g_Game.members[0].pos.y.fixed, g_Game.members[0].pos.z.fixed,
                static_cast<std::uint8_t>(g_Game.members[0].facing));
            SaveLastFieldContextIfRetail();
        }
        CaptureEntryEncounterCounters();
    }
    u32 target_x = 0U;
    u32 target_y = 0U;
    u8 target_facing = 0U;
    ResolveAreaChangeEntry(area, target_x, target_y, target_facing);
    Game_RequestAreaChange(static_cast<u16>(area), target_x, target_y, target_facing);
    if (Runtime().pending.stage_preview && area == AREA_ID_ZIG_BOAT_ARRIVAL)
    {
        // Scene_RunBoatVoyage loads the boat in place of the active field party.
        g_GamePrevSelection = 146;
    }
    if (Runtime().pending.stage_preview && area == AREA_ID_CAER_XHAN_LIFT_RIDE)
    {
        g_GameEntryMode = GAME_NONE;
        g_GameRequestType = GAME_NONE;
        g_GamePrevSelection = 39;
    }
}

void EnterPreparedArea(int area, bool apply_safe_cell)
{
    if (area != kDevRoomAreaID)
    {
        if (apply_safe_cell && Runtime().pending.kind == PendingKind::Warp)
        {
            PlacePartyForWarp();
        }
        else if (apply_safe_cell)
        {
            PlacePartyOnSafeCell();
            Area_InitMapRenderer();
        }
        return;
    }
    if (!s_runtime.state.IsEntryAuthorized())
    {
        core::Log::Warn("dev", "Refused unarmed Dev Room initialization in area {}", area);
        return;
    }
    const bool returning_from_battle = s_runtime.fsm.phase == layout::Phase::Transitioning &&
                                       s_runtime.fsm.prev_phase == layout::Phase::BattlePreview;
    const layout::GridPoint spawn = returning_from_battle ? s_runtime.fsm.ctx.battle_return_position
                                                          : layout::GridPoint{kHubX, kHubY};
    const std::uint8_t facing =
        returning_from_battle ? s_runtime.fsm.ctx.battle_return_facing : layout::kFacingEast;
    if (RebuildActiveWorldRoomMap(spawn.x, spawn.y, facing))
    {
        if (s_runtime.fsm.phase == layout::Phase::Inactive)
        {
            (void)s_runtime.fsm.BeginEnterGrandHall(-1, 0, 0, 0);
        }
        if (s_runtime.fsm.phase == layout::Phase::Transitioning)
        {
            (void)s_runtime.fsm.CompleteTransition();
        }
        s_runtime.state.DisarmMenuTransition();
        s_runtime.state.battle_preview_state = layout::BattlePreviewState::Inactive;
        s_runtime.state.battle_preview_ticks = 0;
        return;
    }
    core::Log::Warn("dev", "world room bundle unavailable in area {}", area);
    ResetWorldRoomState();
}

bool StepAreaWarp(int area, bool apply_safe_cell = true)
{
    if (std::cmp_not_equal(g_GameAreaId, area))
    {
        if (FieldIdle())
        {
            PrepareAreaChange(area);
        }
        return false;
    }
    if (!FieldIdle())
    {
        return false;
    }
    if (Runtime().pending.stage_preview)
    {
        if (area == AREA_ID_CAER_XHAN_LIFT_RIDE)
        {
            g_ScenarioState.step = 4;
            g_ScenarioState.sub_step = 15;
            Game_SetScriptActive();
            return true;
        }
        // A preview starts after the arrival scene. It must not resume a cutscene
        // from the seed save over the new party or the battle command menu.
        g_ScenarioState.step = 0;
        g_ScenarioState.sub_step = 0;
        g_ScenarioState.timer = 0;
        Game_ClearScriptActive();
        g_AreaDrawFlags = AREA_DRAW_ALL_FLAGS;
        g_AreaScrollMode = 0U;
        g_AreaScrollStep = 0U;
    }
    EnterPreparedArea(area, apply_safe_cell);
    return true;
}

void ClearPending()
{
    s_runtime.pending = {};
    s_runtime.state.ClearPendingKind();
}

void RollbackPendingAction()
{
    const bool in_dev_area = std::cmp_equal(g_GameAreaId, kDevRoomAreaID);
    const bool restore_blockers = s_runtime.state.RollbackPending(in_dev_area);
    s_runtime.pending = {};
    if (restore_blockers)
    {
        RestoreEntryBlockers();
    }
}

// ---- Actors, sprite debug, flags, assets and diagnostics ---------------------

void DecodeCharacterName(const Character& chr, char* out, std::size_t cap)
{
    bof3::DecodeRecordName(chr.name, sizeof(chr.name), out, cap);
}

int DevRoomActorCount()
{
    return ACTOR_COUNT + PARTY_ACTOR_COUNT;
}

Actor* DevRoomActorAt(int index)
{
    if (index < 0 || index >= ACTOR_COUNT + PARTY_ACTOR_COUNT)
    {
        return nullptr;
    }
    return &g_Actors[index];
}

bool DevRoomActor(int index, runtime::DevRoomActor& out)
{
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr)
    {
        return false;
    }
    out = {};
    out.index = index;
    out.party = index >= ACTOR_COUNT;
    out.in_use = (actor->header.flags & ACTOR_FLAG_IN_USE) != 0;
    out.hidden = (actor->header.flags & ACTOR_FLAG_HIDDEN) != 0;
    out.flags = (int)actor->header.flags;
    out.active_flags = (int)actor->active_flags;
    out.interaction_flags = (int)actor->interaction_flags;
    out.option_flags = (int)actor->option_flags;
    out.mode = (int)actor->header.mode;
    out.direction = (int)actor->direction;
    out.sheet_page = (int)actor->sheet_page;
    out.sheet_row = (int)actor->sheet_row;
    out.clut = (int)actor->clut_select;
    out.palette_mode = (int)actor->palette_8bit;
    out.mirror = (int)actor->mirror;
    out.x = (int)actor->pos.x.part.integer;
    out.y = (int)actor->pos.y.part.integer;
    out.z = (int)actor->pos.z.part.integer;
    out.script_section = (int)actor->script_section;
    out.script_index = (int)actor->script_index;
    out.script_record = (int)actor->script_record;
    out.callback_index = (int)actor->callback_index;
    out.message_id = (int)actor->message_id;
    out.action_index = (int)actor->action_index;
    if (out.party)
    {
        const int slot = index - ACTOR_COUNT;
        const Character& chr = g_Game.members[slot].chr;
        DecodeCharacterName(chr, out.name, sizeof(out.name));
        if (out.name[0] == '\0')
        {
            CopyText(out.name, sizeof(out.name), std::format("Party {}", slot + 1).c_str());
        }
    }
    else
    {
        CopyText(out.name, sizeof(out.name), std::format("Actor {:02}", index).c_str());
    }
    return true;
}

bool DevRoomWarpPartyToActor(int index)
{
    if (g_GameMode != GAME_MODE_FIELD)
    {
        return false;
    }
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr)
    {
        return false;
    }
    if (index < ACTOR_COUNT && !(actor->header.flags & ACTOR_FLAG_IN_USE))
    {
        return false;
    }
    SetPartyFixedPosition(actor->pos.x.fixed, actor->pos.y.fixed, actor->pos.z.fixed);
    Area_InitMapRenderer();
    return true;
}

bool DevRoomBringActorToParty(int index)
{
    if (g_GameMode != GAME_MODE_FIELD || index < 0 || index >= ACTOR_COUNT)
    {
        return false;
    }
    Actor& actor = g_Actors[index];
    if ((actor.header.flags & ACTOR_FLAG_IN_USE) == 0)
    {
        return false;
    }
    const WorldPos& leader = g_Game.members[0].pos;
    actor.pos.x.fixed = leader.x.fixed;
    actor.pos.y.fixed = leader.y.fixed;
    actor.pos.z.fixed = leader.z.fixed;
    return true;
}

bool DevRoomTriggerActorInteraction(int index)
{
    if (g_GameMode != GAME_MODE_FIELD || index < 0 || index >= ACTOR_COUNT)
    {
        return false;
    }
    Actor& actor = g_Actors[index];
    if ((actor.header.flags & ACTOR_FLAG_IN_USE) == 0)
    {
        return false;
    }
    actor.interaction_flags |= ACTOR_INTERACTION_PENDING;
    return true;
}

bool DevRoomSetActorHidden(int index, bool hidden)
{
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr)
    {
        return false;
    }
    if (hidden)
    {
        actor->header.flags |= ACTOR_FLAG_HIDDEN;
    }
    else
    {
        actor->header.flags &= (u8)~ACTOR_FLAG_HIDDEN;
    }
    return true;
}

bool DevRoomCycleActorSprite(int index, int part, int delta)
{
    Actor* actor = DevRoomActorAt(index);
    if (actor == nullptr || delta == 0)
    {
        return false;
    }
    switch (part)
    {
    case kDevSpritePartPage:
        actor->sheet_page = (u8)WrapCycle((int)actor->sheet_page, delta, kDevSpritePageCount);
        return true;
    case kDevSpritePartRow:
        actor->sheet_row = (u8)WrapCycle((int)actor->sheet_row, delta, kDevSpriteRowCount);
        return true;
    case kDevSpritePartClut:
        actor->clut_select = (u8)WrapCycle((int)actor->clut_select, delta, kDevSpriteClutCount);
        return true;
    case kDevSpritePartPalette:
        actor->palette_8bit = (u8)WrapCycle((int)actor->palette_8bit, delta, 2);
        return true;
    case kDevSpritePartMirror:
        actor->mirror = (u8)WrapCycle((int)actor->mirror, delta, 2);
        return true;
    case kDevSpritePartDirection:
        actor->direction =
            (u8)(WrapCycle((int)actor->direction - 1, delta, kDevSpriteDirectionCount) + 1);
        return true;
    default:
        return false;
    }
}

struct FlagSlot
{
    int kind = 0;
    int group = 0;
    int bit = 0;
    int byte_bit = 0;
    u8* byte = nullptr;
};

void SetFlagByteSlot(int kind, int index, u8* bytes, FlagSlot& out)
{
    out.kind = kind;
    out.bit = index;
    out.byte_bit = index % kDevFlagBitsPerByte;
    out.byte = &bytes[index / kDevFlagBitsPerByte];
}

bool ResolveFlagSlot(int index, FlagSlot& out)
{
    if (index < 0)
    {
        return false;
    }
    out = {};
    if (index < kDevScenarioFlagBits)
    {
        constexpr int kBitsPerScenario = SCENE_FLAG_ROW_BYTES * kDevFlagBitsPerByte;
        out.group = index / kBitsPerScenario;
        SetFlagByteSlot(kDevFlagKindScenario, index % kBitsPerScenario,
                        g_SaveData.scene_flag_rows[out.group], out);
        return true;
    }
    index -= kDevScenarioFlagBits;
    if (index < kDevEventFlagBits)
    {
        SetFlagByteSlot(kDevFlagKindEvent, index, g_SaveData.scene_event_flags, out);
        return true;
    }
    index -= kDevEventFlagBits;
    if (index < kDevSearchFlagBits)
    {
        SetFlagByteSlot(kDevFlagKindSearch, index, g_SaveData.search_spot_flags, out);
        return true;
    }
    index -= kDevSearchFlagBits;
    if (index < kDevChestFlagBits)
    {
        SetFlagByteSlot(kDevFlagKindChest, index, g_SaveData.chest_flags, out);
        return true;
    }
    index -= kDevChestFlagBits;
    if (index < kDevGameFlagBits)
    {
        out.kind = kDevFlagKindGame;
        out.bit = index;
        out.byte_bit = index;
        out.byte = &g_SaveData.game_flags;
        return true;
    }
    return false;
}

void FillFlagInfo(const FlagSlot& slot, runtime::DevRoomFlag& out)
{
    out.kind = slot.kind;
    out.group = slot.group;
    out.bit = slot.bit;
    out.value = ((*slot.byte >> slot.byte_bit) & 1U) != 0U;
    switch (slot.kind)
    {
    case kDevFlagKindScenario:
        CopyText(out.group_name, sizeof(out.group_name),
                 std::format("S{:02} {}", slot.group, kDevScenarioNames[slot.group]).c_str());
        CopyText(
            out.label, sizeof(out.label),
            std::format("S{:02} {} · flag {}", slot.group, kDevScenarioNames[slot.group], slot.bit)
                .c_str());
        break;
    case kDevFlagKindEvent:
        CopyText(out.group_name, sizeof(out.group_name), "Scene events");
        CopyText(out.label, sizeof(out.label), std::format("Event flag {}", slot.bit).c_str());
        break;
    case kDevFlagKindSearch:
        CopyText(out.group_name, sizeof(out.group_name), "Search spots");
        CopyText(out.label, sizeof(out.label), std::format("Search spot {}", slot.bit).c_str());
        break;
    case kDevFlagKindChest:
        CopyText(out.group_name, sizeof(out.group_name), "Chests");
        CopyText(out.label, sizeof(out.label), std::format("Chest {}", slot.bit).c_str());
        break;
    default:
        CopyText(out.group_name, sizeof(out.group_name), "Game flags");
        CopyText(out.label, sizeof(out.label), std::format("Game flag {}", slot.bit).c_str());
        break;
    }
}

int DevRoomFlagCount()
{
    return kDevScenarioFlagBits + kDevEventFlagBits + kDevSearchFlagBits + kDevChestFlagBits +
           kDevGameFlagBits;
}

bool DevRoomFlag(int index, runtime::DevRoomFlag& out)
{
    FlagSlot slot{};
    if (!ResolveFlagSlot(index, slot))
    {
        return false;
    }
    out = {};
    FillFlagInfo(slot, out);
    return true;
}

bool DevRoomSetFlag(int index, bool value)
{
    FlagSlot slot{};
    if (!ResolveFlagSlot(index, slot))
    {
        return false;
    }
    const u8 mask = (u8)(1U << slot.byte_bit);
    if (value)
    {
        *slot.byte |= mask;
    }
    else
    {
        *slot.byte &= (u8)~mask;
    }
    return true;
}

bool DevRoomScenarioState(runtime::DevRoomScenarioState& out)
{
    out = {};
    out.scenario_id = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.scenario_id));
    out.flags = (int)g_ScenarioState.flags_01;
    out.mode = (int)g_ScenarioState.mode;
    out.step = static_cast<int>(static_cast<unsigned char>(g_ScenarioState.step));
    out.sub_step = (int)g_ScenarioState.sub_step;
    out.timer = (int)g_ScenarioState.timer;
    out.last_encounter_steps = (int)g_ScenarioState.last_encounter_steps;
    return true;
}

bool DevRoomResetScenarioStep()
{
    g_ScenarioState.step = 0;
    g_ScenarioState.sub_step = 0;
    g_ScenarioState.mode = 0;
    g_ScenarioState.timer = 0;
    return true;
}

bool DevRoomSetAllChests(bool opened)
{
    std::memset(g_SaveData.chest_flags, opened ? kDevAllFlagsSet : 0,
                sizeof(g_SaveData.chest_flags));
    return true;
}

bool DevRoomSetAllSearchSpots(bool found)
{
    std::memset(g_SaveData.search_spot_flags, found ? kDevAllFlagsSet : 0,
                sizeof(g_SaveData.search_spot_flags));
    return true;
}

bool SameRegistration(const runtime::DevRoomCustomRoom& a, const runtime::DevRoomCustomRoom& b)
{
    return a.id == b.id;
}

bool SameRegistration(const runtime::DevRoomCustomStation& a,
                      const runtime::DevRoomCustomStation& b)
{
    return a.room_id == b.room_id && b.id && std::strcmp(a.id, b.id) == 0;
}

template <class Provider> bool SameRegistration(const Provider& a, const Provider& b)
{
    return b.name && std::strcmp(a.name, b.name) == 0;
}

template <class T> void EraseRegistered(std::vector<Registration<T>>& entries, const T* key)
{
    if (key && std::erase_if(entries, [key](const auto& entry)
                             { return entry.key == key || SameRegistration(entry.value, *key); }))
    {
        s_runtime.registry.dirty = true;
    }
}

template <class T> bool RegisterEntry(std::vector<Registration<T>>& entries, const T* key)
{
    const auto found = std::ranges::find_if(entries, [key](const auto& entry)
                                            { return SameRegistration(entry.value, *key); });
    auto& entry = found == entries.end() ? entries.emplace_back() : *found;
    entry = {*key, key};
    s_runtime.registry.dirty = true;
    return true;
}

bool DevRoomRegisterExtension(const runtime::DevRoomExtension* extension)
{
    if (extension == nullptr || extension->name == nullptr || extension->name[0] == '\0' ||
        extension->count == nullptr || extension->record == nullptr)
    {
        return false;
    }
    return RegisterEntry(s_runtime.registry.extensions, extension);
}

void DevRoomUnregisterExtension(const runtime::DevRoomExtension* extension)
{
    EraseRegistered(s_runtime.registry.extensions, extension);
}

bool DevRoomRegisterWorldExtension(const runtime::DevRoomWorldExtension* extension)
{
    if (extension == nullptr || extension->name == nullptr || extension->name[0] == '\0' ||
        extension->count == nullptr || extension->station == nullptr)
    {
        return false;
    }
    return RegisterEntry(s_runtime.registry.world_extensions, extension);
}

void DevRoomUnregisterWorldExtension(const runtime::DevRoomWorldExtension* extension)
{
    EraseRegistered(s_runtime.registry.world_extensions, extension);
}

bool DevRoomRegisterCustomRoom(const runtime::DevRoomCustomRoom* room)
{
    if (room == nullptr || !layout::IsValidCustomRoomID(room->id) || room->name == nullptr ||
        room->name[0] == '\0')
    {
        return false;
    }
    return RegisterEntry(s_runtime.registry.rooms, room);
}

void DevRoomUnregisterCustomRoom(const runtime::DevRoomCustomRoom* room)
{
    EraseRegistered(s_runtime.registry.rooms, room);
}

bool DevRoomRegisterStation(const runtime::DevRoomCustomStation* station)
{
    if (station == nullptr || station->id == nullptr || station->id[0] == '\0' ||
        station->room_id < 0 || station->label == nullptr || station->label[0] == '\0')
    {
        return false;
    }
    return RegisterEntry(s_runtime.registry.stations, station);
}

void DevRoomUnregisterStation(const runtime::DevRoomCustomStation* station)
{
    EraseRegistered(s_runtime.registry.stations, station);
}

// ---- Talking NPC dialog & choice execution -----------------------------------

int CurrentInteraction(layout::DevRoomNpcSpec& spec)
{
    if (!s_runtime.state.enabled || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        s_runtime.pending.kind != PendingKind::None ||
        s_runtime.state.map_state != MapBuildState::Ready ||
        (s_runtime.fsm.phase != Phase::GrandHall && s_runtime.fsm.phase != Phase::SubRoom))
    {
        return -1;
    }
    return layout::SanctuaryInteraction(
        s_runtime.fsm.ctx.active_room_id, g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift,
        g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift, spec);
}

bool DevRoomNearbyNpcDialog(runtime::DevRoomNpcDialog& out)
{
    out = {};
    layout::DevRoomNpcSpec spec{};
    const int npc_index = CurrentInteraction(spec);
    if (npc_index < 0)
    {
        return false;
    }
    out.active = true;
    out.npc_index = npc_index;
    CopyText(out.name, sizeof(out.name), spec.name);
    CopyText(out.role, sizeof(out.role), spec.role);
    CopyText(out.greeting, sizeof(out.greeting), spec.greeting);
    out.choice_count = std::min(spec.choice_count, runtime::kDevRoomMaxNpcChoices);
    for (int i = 0; i < out.choice_count; ++i)
    {
        const auto& choice = spec.choices[static_cast<std::size_t>(i)];
        CopyText(out.choice_labels[i], sizeof(out.choice_labels[i]), choice.label);
        out.choice_actions[i] = static_cast<int>(choice.action);
        out.choice_params[i] = choice.param;
    }
    return true;
}

bool ExecuteNpcRoomAction(runtime::DevRoomNpcAction action, int param, char* result,
                          std::size_t cap)
{
    switch (action)
    {
    case runtime::DevRoomNpcAction::EnterBossColiseum:
        CopyText(result, cap, "Entering Story Boss Coliseum");
        return DevRoomEnterRoom(layout::kRoomCombatLab);
    case runtime::DevRoomNpcAction::EnterBarracks:
        CopyText(result, cap, "Entering Armory & Shops");
        return DevRoomEnterRoom(layout::kRoomPartyArmoryLab);
    case runtime::DevRoomNpcAction::EnterWorkshop:
        CopyText(result, cap, "Entering Sprite & Animation Gallery");
        return DevRoomEnterRoom(layout::kRoomSpriteGallery);
    case runtime::DevRoomNpcAction::EnterWorldGate:
        CopyText(result, cap, "Entering Retail Area Preview");
        return DevRoomEnterRoom(layout::kRoomRetailPreview);
    case runtime::DevRoomNpcAction::EnterSubRoom:
    {
        const layout::RoomSpec* room = layout::FindRoomSpec(param);
        CopyText(result, cap, room != nullptr ? room->name : "Entering room");
        return DevRoomEnterRoom(param);
    }
    case runtime::DevRoomNpcAction::ReturnToPlaza:
        CopyText(result, cap, "Returning to Sanctuary Plaza");
        return DevRoomReturnToHall();
    default:
        return false;
    }
}

bool ExecuteNpcBattleOrAudioAction(runtime::DevRoomNpcAction action, int param, char* result,
                                   std::size_t cap)
{
    switch (action)
    {
    case runtime::DevRoomNpcAction::FightBoss:
    {
        const auto row = ScriptedCatalogEntry(param);
        if (!row)
        {
            CopyText(result, cap, "Unknown boss encounter");
            return false;
        }
        const bool ok = QueueEncounter(row->id);
        CopyText(result, cap, ok ? row->label : "Could not launch boss encounter");
        return ok;
    }
    case runtime::DevRoomNpcAction::FightAreaFormation:
    {
        const int area = layout::DecodeFormationArea(param);
        const int formation = layout::DecodeFormationIndex(param);
        const bool ok = LaunchInArenaFormation(area, formation);
        CopyText(result, cap, ok ? "Launching area formation" : "Formation unavailable");
        return ok;
    }
    case runtime::DevRoomNpcAction::GrantAllItems:
        CopyText(result, cap, "All items and gear granted");
        return DevRoomGiveAllItems();
    case runtime::DevRoomNpcAction::RefillAp:
        CopyText(result, cap, "Party AP refilled");
        return DevRoomRefillPartyAp();
    case runtime::DevRoomNpcAction::CycleBgm:
    {
        const int step = param != 0 ? param : 1;
        const int next = WrapCycle(s_runtime.active_bgm_id, step, kDevMaxBgmID) + 1;
        const bool ok = DevRoomSetBgm(next);
        const std::string msg = std::format("Playing BGM #{}", next);
        CopyText(result, cap, ok ? msg.c_str() : "BGM unavailable");
        return ok;
    }
    case runtime::DevRoomNpcAction::StopBgm:
        CopyText(result, cap, "BGM stopped");
        return DevRoomSetBgm(0);
    case runtime::DevRoomNpcAction::CycleDragonTier:
        CopyText(result, cap, "Dragon Tier cycled");
        return true;
    default:
        return ExecuteNpcRoomAction(action, param, result, cap);
    }
}

bool ExecuteNpcUtilityAction(runtime::DevRoomNpcAction action, int param,
                             const layout::DevRoomNpcSpec& spec, char* result, std::size_t cap)
{
    switch (action)
    {
    case runtime::DevRoomNpcAction::CycleStageWeather:
        return CycleStageProgram(param, spec.x, spec.y, result, cap);
    case runtime::DevRoomNpcAction::InspectStats:
    case runtime::DevRoomNpcAction::InspectDrops:
    case runtime::DevRoomNpcAction::InspectResistances:
        return InspectSanctuaryEnemy(spec.enemy_slot, action, result, cap);
    case runtime::DevRoomNpcAction::SafeReturn:
    {
        const bool ok = ExitWorldRoom();
        CopyText(result, cap, ok ? "Returning to saved field" : "No saved field bookmark");
        return ok;
    }
    case runtime::DevRoomNpcAction::RestorePartySnapshot:
    {
        const bool ok = DevRoomRestorePartySnapshot();
        CopyText(result, cap, ok ? "Original party restored" : "No party snapshot saved");
        return ok;
    }
    case runtime::DevRoomNpcAction::FullHeal:
        CopyText(result, cap, "Party HP and AP restored");
        return DevRoomHealParty();
    case runtime::DevRoomNpcAction::MaxZenny:
        CopyText(result, cap, "Zenny maxed");
        return DevRoomMaxZenny();
    case runtime::DevRoomNpcAction::UnlockGenes:
        CopyText(result, cap, "All Dragon Genes unlocked");
        return DevRoomUnlockGenes();
    case runtime::DevRoomNpcAction::QuickTestKit:
        GrantQuickTestKit();
        CopyText(result, cap, "Quick test kit granted");
        return true;
    case runtime::DevRoomNpcAction::ApplyLoadout:
    {
        const bool ok = DevRoomApplyTestLoadout(param);
        CopyText(result, cap, ok ? "Test loadout applied" : "Invalid loadout");
        return ok;
    }
    case runtime::DevRoomNpcAction::OpenWorkbench:
        s_runtime.state.workbench_request.Request(spec.workbench_room, spec.default_tab);
        CopyText(result, cap, "Opening workbench");
        return true;
    default:
        return ExecuteNpcBattleOrAudioAction(action, param, result, cap);
    }
}

bool DevRoomInvokeNpcChoice(int npc_index, int choice_index, char* result, std::size_t result_cap)
{
    layout::DevRoomNpcSpec spec{};
    if (npc_index < 0 || CurrentInteraction(spec) != npc_index || choice_index < 0 ||
        choice_index >= spec.choice_count)
    {
        CopyText(result, result_cap, "Invalid NPC choice");
        return false;
    }
    const auto& choice = spec.choices[static_cast<std::size_t>(choice_index)];
    return ExecuteNpcUtilityAction(choice.action, choice.param, spec, result, result_cap);
}

void ClearDevRoomSessionState()
{
    Runtime().sandbox = {};
    s_runtime.pending = {};
    s_runtime.state.ResetAll();
    s_runtime.registry.dirty = false;
    s_runtime.scene_script_bytes = 0;
    ClearSpawnedDevRoomNpcs();
    ClearCatalogCaches();
    ResetPartySnapshot();
}

void DevRoomReset()
{
    ClearDevRoomSessionState();
    s_runtime.registry = {};
}

void TickWorldRoomInit()
{
    if (s_runtime.pending.kind != PendingKind::None ||
        s_runtime.fsm.phase == layout::Phase::BattlePreview || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) || !FieldIdle() ||
        g_AreaMapBundle.width != kMapWidth || g_AreaMapBundle.height != kMapHeight ||
        g_AreaMap.cell_codes == nullptr ||
        g_AreaMap.cell_codes[(kHubY * kMapWidth) + kHubX] == (u8)AREA_CELL_OPEN)
    {
        return;
    }
    if (PrepareWorldRoomMap())
    {
        ForceFieldPartyState();
        PlacePartyAtFixedCell(kHubX, kHubY);
        Area_InitMapRenderer();
        if (s_runtime.fsm.phase == layout::Phase::Inactive)
        {
            (void)s_runtime.fsm.BeginEnterGrandHall(-1, 0, 0, 0);
        }
        if (s_runtime.fsm.phase == layout::Phase::Transitioning)
        {
            (void)s_runtime.fsm.CompleteTransition();
        }
    }
}

void TickWorldRoomReturnPad()
{
    if (s_runtime.pending.kind != PendingKind::None || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) || !FieldIdle() ||
        s_runtime.fsm.phase != layout::Phase::GrandHall)
    {
        return;
    }
    const int cell_x = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int cell_y = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    const bool on_pad = layout::ReturnPadContains(cell_x, cell_y);
    if (!s_runtime.fsm.ctx.return_pad_armed && !on_pad)
    {
        s_runtime.fsm.ctx.return_pad_armed = true;
    }
    else if (s_runtime.fsm.ctx.return_pad_armed && on_pad && !ExitWorldRoom())
    {
        core::Log::Warn("dev", "world room return pad has no stored field position");
    }
}

void TickBattlePreviewReturn()
{
    if (Runtime().fsm.phase != layout::Phase::BattlePreview)
    {
        return;
    }
    if (g_GameMode == GAME_MODE_BATTLE)
    {
        // The game-over overlay exits to a scripted scene. Area 190 has no
        // camera scripts, so a lost practice bout uses the retail field reload.
        if (std::cmp_equal(g_GameAreaId, kDevRoomAreaID) &&
            g_Battle.phase.mode == BATTLE_MODE_RESULT && g_Battle.phase.step == 0 &&
            (g_Battle.outcome.result & BATTLE_RESULT_DEFEAT) != 0)
        {
            g_Battle.choose_ending_hook = Battle_EndToArea;
        }
        Runtime().state.MarkBattlePreviewActive();
        return;
    }
    if (Runtime().pending.kind != PendingKind::None || g_GameMode != GAME_MODE_FIELD ||
        !FieldIdle())
    {
        return;
    }
    ++Runtime().state.battle_preview_ticks;
    if (Runtime().state.battle_preview_state == layout::BattlePreviewState::WaitingForBattle &&
        Runtime().state.battle_preview_ticks < kDevBattleStartGraceTicks)
    {
        return;
    }
    if (Runtime().fsm.BeginReturnFromBattle())
    {
        QueuePending(PendingKind::Warp, kDevRoomAreaID, 0, 0, 0);
        core::Log::Info("dev", "Battle preview ended, returning to Dev Room {}",
                        Runtime().fsm.ctx.target_room_id);
    }
}

bool EnsurePendingFormationLoaded()
{
    if (!SandboxActive() && std::cmp_equal(g_GameAreaId, kDevRoomAreaID) &&
        LoadEncounterBlockIntoRam(Runtime().pending.area))
    {
        return true;
    }
    return StepAreaWarp(Runtime().pending.area);
}

bool StepPendingFormation()
{
    if (!EnsurePendingFormationLoaded())
    {
        return false;
    }
    std::array<u8, kDevFormationSlots> saved_weights{};
    for (int i = 0; i < kDevFormationSlots; ++i)
    {
        saved_weights[i] = ENCOUNTER_FORMATIONS[i].weight;
        ENCOUNTER_FORMATIONS[i].weight =
            static_cast<u8>(i == Runtime().pending.formation ? kDevForcedFormationWeight : 0);
    }
    const s32 built = Area_EncounterBuild(4, 0);
    for (int i = 0; i < kDevFormationSlots; ++i)
    {
        ENCOUNTER_FORMATIONS[i].weight = saved_weights[i];
    }
    if (built == 0)
    {
        core::Log::Warn("dev", "formation {} in area {} could not be built",
                        Runtime().pending.formation, Runtime().pending.area);
        if (SandboxActive())
        {
            Runtime().sandbox.step = SandboxStep::Return;
        }
        else if (Runtime().fsm.phase == layout::Phase::BattlePreview &&
                 Runtime().fsm.BeginReturnFromBattle())
        {
            (void)Runtime().fsm.CompleteTransition();
        }
        return true;
    }
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, 0);
    Game_BattleStartScripted(0);
    return true;
}

void RestoreSavedLastAreaState() noexcept
{
    if (Runtime().pending.saved_last_area_id >= 0 &&
        Runtime().pending.saved_last_area_id < AREA_COUNT &&
        Runtime().pending.saved_last_area_id != kDevRoomAreaID)
    {
        g_GameLastAreaId = static_cast<u16>(Runtime().pending.saved_last_area_id);
        g_GameLastX = static_cast<u8>(Runtime().pending.saved_last_x);
        g_GameLastY = static_cast<u8>(Runtime().pending.saved_last_y);
        g_GameLastCellType = static_cast<u8>(Runtime().pending.saved_last_cell_type);
    }
    else if (std::cmp_equal(g_GameLastAreaId, kDevRoomAreaID))
    {
        g_GameLastAreaId = static_cast<u16>(Runtime().pending.area);
    }
}

void AlignReturnedPartyIfNeeded(int width, int height)
{
    const bool has_saved = Runtime().pending.return_x != 0 || Runtime().pending.return_y != 0;
    const int raw_x =
        has_saved ? (Runtime().pending.return_x >> kDevPositionFixedShift) : (width / 2);
    const int raw_y =
        has_saved ? (Runtime().pending.return_y >> kDevPositionFixedShift) : (height / 2);
    const auto passable = [width, height](int x, int y) noexcept
    { return SafeCellPassable(x, y, width, height); };
    const auto is_exit = [](int x, int y) noexcept
    {
        const int code = Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK;
        return code == AREA_CELL_EXIT || code == AREA_CELL_THRESHOLD;
    };
    const bool landed_safe = has_saved && passable(raw_x, raw_y) && !is_exit(raw_x, raw_y);
    if (landed_safe)
    {
        return;
    }
    const layout::GridPoint safe =
        layout::ResolveSafeFieldCell(raw_x, raw_y, width, height, passable, is_exit);
    const s32 center_x = (safe.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 center_y = (safe.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 elev = Area_HeightRead(center_x, center_y);
    const s32 center_z = static_cast<s32>(elev) * (1 << kDevPositionFixedShift);
    SetPartyFixedPosition(center_x, center_y, center_z);
    SetPartyFacing(Runtime().pending.return_facing);
    g_AreaCamera.scroll_x.fixed = center_x;
    g_AreaCamera.scroll_y.fixed = center_y;
    ++g_AreaCameraRefreshCount;
    Area_InitMapRenderer();
}

bool StepPendingReturn()
{
    if (!StepAreaWarp(Runtime().pending.area, false))
    {
        return false;
    }
    RestoreSavedLastAreaState();
    if (g_AreaMapBundle.width > 0 && g_AreaMapBundle.height > 0)
    {
        AlignReturnedPartyIfNeeded(g_AreaMapBundle.width, g_AreaMapBundle.height);
    }
    // Never call ForceFieldPartyState on retail areas (clobbers world-map followers/backdrop).
    RestoreEntryBlockers();
    ResetWorldRoomState();
    return true;
}

bool StepPendingPartyAction(bool join)
{
    if (!FieldIdle())
    {
        return false;
    }
    if (!join)
    {
        Party_MemberRemove(Runtime().pending.character_id);
        return true;
    }
    if (g_Game.party_size < PARTY_SLOT_COUNT)
    {
        (void)Party_MemberJoin(Runtime().pending.character_id);
    }
    else
    {
        core::Log::Warn("dev", "party full; cannot join character id {}",
                        Runtime().pending.character_id);
    }
    return true;
}

bool StepPendingEncounter()
{
    const auto fight = ScriptedCatalogEntry(Runtime().pending.encounter);
    if (fight && Runtime().pending.stage_preview &&
        (fight->id == BATTLE_ENC_MYRIA || fight->id == BATTLE_ENC_DRAGON_LORD))
    {
        if (g_GameAreaId != fight->area || g_GameMode != GAME_MODE_FIELD)
        {
            return false;
        }
        // Starting this script on the old map loses its first signal when
        // the new party script initializes the scene variables.
        constexpr int kMyriaBattleStep = 6;
        constexpr int kEdenStep = 7;
        constexpr int kEdenArrival = 16;
        if (fight->id == BATTLE_ENC_DRAGON_LORD)
        {
            g_ScenarioState.step = kEdenStep;
            g_ScenarioState.sub_step = kEdenArrival;
        }
        else
        {
            g_ScenarioState.step = kMyriaBattleStep;
        }
        Game_SetScriptActive();
        return true;
    }
    if (!fight || !StepAreaWarp(fight->area, false))
    {
        return false;
    }
    if (!SandboxActive() && Runtime().pending.stage_preview &&
        (fight->id == BATTLE_ENC_BULLY || fight->id == BATTLE_ENC_GAZER ||
         fight->id == BATTLE_ENC_AMMONITE || fight->id == BATTLE_ENC_WORKER_OPERATOR))
    {
        // A pending entrance fade would overwrite the followers' scene scripts.
        g_Game.gather.active = 0;
        g_Game.walk_flags &= ~AREA_WALK_ACCEPT_LOCK;
        const auto& leader = g_Game.members[0].pos;
        // The Whelp keeps walking to the battle line after the crane trigger.
        const bool blocked = Area_IsStepBlocked(leader.x.fixed, leader.y.fixed) != 0;
        return blocked || (fight->id == BATTLE_ENC_WORKER_OPERATOR && g_ScenarioState.step != 0);
    }
    StartScriptedPreview(*fight);
    return true;
}

bool StepPendingAction()
{
    switch (Runtime().pending.kind)
    {
    case PendingKind::Warp:
    {
        if (Runtime().pending.stage_preview && Runtime().pending.area == AREA_ID_LOOP_ELEVATOR)
        {
            if (g_GameAreaId != AREA_ID_MYRIA_STATION_AFTER_SAMPLES || !FieldIdle())
            {
                return false;
            }
            // Area_MyriaStationArriveHook starts the boarding sequence on the Samples landing.
            constexpr int kBoardElevator = 38;
            Scene_StartEvent(kBoardElevator, 0);
            return true;
        }
        // Fishing spots own their spawn and enter the minigame without an idle field frame.
        const bool fishing =
            g_GameMode == GAME_MODE_FISHING && std::cmp_equal(g_GameAreaId, Runtime().pending.area);
        const bool done = fishing || StepAreaWarp(Runtime().pending.area);
        if (done && !SandboxActive() && Runtime().pending.area != kDevRoomAreaID)
        {
            ResetWorldRoomState();
        }
        return done;
    }
    case PendingKind::Encounter:
        return StepPendingEncounter();
    case PendingKind::Formation:
        return StepPendingFormation();
    case PendingKind::Join:
        return StepPendingPartyAction(true);
    case PendingKind::Remove:
        return StepPendingPartyAction(false);
    case PendingKind::Return:
        return StepPendingReturn();
    case PendingKind::None:
        return false;
    }
    return false;
}

void OnDevRoomStateRestored()
{
    // Actor slots and the field camera are part of the restored image. Only
    // host-side preview state and transient enemy records need unwinding.
    FinishSandbox();
    if (!std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        ClearDevRoomSessionState();
    }
}

} // namespace

// ---- Shared bof3::detail runtime & field helpers -----------------------------

DevRoomRuntime& Runtime() noexcept
{
    return s_runtime;
}

psx::IDiscSource*& DiscSource() noexcept
{
    return s_disc;
}

void CopyText(char* dst, std::size_t cap, const char* src) noexcept
{
    if (dst == nullptr || cap == 0U)
    {
        return;
    }
    if (src == nullptr)
    {
        dst[0] = '\0';
        return;
    }
    std::snprintf(dst, cap, "%s", src);
}

const runtime::DevRoomCustomRoom* FindCustomRoom(int room_id) noexcept
{
    for (const auto& entry : s_runtime.registry.rooms)
    {
        if (entry.value.id == room_id)
        {
            return &entry.value;
        }
    }
    return nullptr;
}

bool RoomExists(int room_id) noexcept
{
    return room_id == kGrandHallID || FindRoomSpec(room_id) != nullptr ||
           FindCustomRoom(room_id) != nullptr;
}

Phase ActiveMapPhase() noexcept
{
    if (s_runtime.fsm.phase == Phase::Transitioning)
    {
        return s_runtime.fsm.next_phase;
    }
    return s_runtime.fsm.phase;
}

int ActiveMapRoomID() noexcept
{
    if (s_runtime.fsm.phase == Phase::Transitioning)
    {
        return s_runtime.fsm.ctx.target_room_id;
    }
    return s_runtime.fsm.ctx.active_room_id;
}

void ResetWorldRoomState() noexcept
{
    ClearSpawnedDevRoomNpcs();
    s_runtime.state.ResetWorldRoom();
}

bool FieldDataLoaded() noexcept
{
    return g_GameMode == GAME_MODE_FIELD && g_AreaMapBundle.width != 0 &&
           g_AreaMapBundle.height != 0;
}

bool FieldIdle() noexcept
{
    return g_GameMode == GAME_MODE_FIELD && g_GameRequest == GAME_REQUEST_IDLE &&
           (g_Game.walk_flags & AREA_WALK_TRANSITION) == 0;
}

constexpr int kAreaCellType90 = 0x90;
constexpr int kAreaCellTypeD0 = 0xD0;
constexpr int kAreaCellTypeE0 = 0xE0;

bool IsRetailWalkableCellType(int code_type) noexcept
{
    return code_type == AREA_CELL_OPEN || code_type == AREA_CELL_WALKABLE_60 ||
           code_type == kAreaCellType90 || code_type == kAreaCellTypeD0 ||
           code_type == kAreaCellTypeE0;
}

bool SafeCellPassable(int x, int y, int width, int height) noexcept
{
    if (x < 0 || y < 0 || x >= width || y >= height)
    {
        return false;
    }
    const int code = Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK;
    if (!IsRetailWalkableCellType(code))
    {
        return false;
    }
    return Area_CellIsBlocked((u16)x, (u16)y) == 0;
}

void PlacePartyOnSafeCell()
{
    const int width = g_AreaMapBundle.width;
    const int height = g_AreaMapBundle.height;
    if (width <= 0 || height <= 0)
    {
        core::Log::Warn("dev", "no map data loaded in area {}", (int)g_GameAreaId);
        return;
    }
    const int target_x = width / 2;
    const int target_y = height / 2;
    const auto passable = [width, height](int x, int y) noexcept
    { return SafeCellPassable(x, y, width, height); };
    const auto is_exit = [](int x, int y) noexcept
    { return (Area_CellGetCode(x, y) & AREA_CELL_TYPE_MASK) == AREA_CELL_EXIT; };
    const layout::GridPoint safe =
        layout::ResolveSafeFieldCell(target_x, target_y, width, height, passable, is_exit);
    const s32 center_x = (safe.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 center_y = (safe.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 height_value = Area_HeightRead(center_x, center_y);
    SetPartyFixedPosition(center_x, center_y,
                          static_cast<s32>(height_value) * (1 << kDevPositionFixedShift));
}

void SetPartyFixedPosition(s32 center_x, s32 center_y, s32 center_z)
{
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        auto& pos = g_Game.members[slot].pos;
        pos.x.fixed = center_x;
        pos.y.fixed = center_y;
        pos.z.fixed = center_z;
    }
    g_AreaScrollTargetX = center_x;
    g_AreaScrollTargetY = center_y;
}

void ForceFieldPartyState()
{
    // Area 190 has no actor scripts or camera scripts; enter as normal field play.
    g_AreaDrawFlags = AREA_DRAW_ALL_FLAGS;
    g_AreaDrawMode = GFX_LAYER_FIELD_SCENE;
    g_AreaScrollMode = 0U;
    g_AreaScrollStep = 0U;
    g_Game.gather.active = 0U;
    g_Game.flags &= ~(GAME_FLAG_SCRIPT_ACTIVE | GAME_FLAG_MENU_LOCK | GAME_FLAG_SCROLL_LOCK);
    g_AreaWalkFlags &= ~(AREA_WALK_ENTRY_ACTIVE | AREA_WALK_ENTRY_PENDING | AREA_WALK_TRANSITION |
                         AREA_WALK_ACCEPT_LOCK);
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        auto& member = g_Game.members[slot];
        member.header.flags &= ~ACTOR_FLAG_HIDDEN;
        member.header.mode = 1;
        member.header.step = 0;
        member.draw_layer = static_cast<s8>(g_AreaDrawMode);
    }
}

void PlacePartyAtFixedCell(int x, int y)
{
    const s32 center_x = (x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s32 center_y = (y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    const s16 height = Area_HeightRead(center_x, center_y);
    SetPartyFixedPosition(center_x, center_y,
                          static_cast<s32>(height) * (1 << kDevPositionFixedShift));
}

void SetPartyFacing(std::uint8_t facing)
{
    for (int i = 0; i < PARTY_SLOT_COUNT; ++i)
    {
        g_Game.members[i].facing = facing;
        g_Actors[i].direction = facing;
    }
}

void BookmarkBattlePreviewIfInDevRoom()
{
    if (!s_runtime.fsm.IsInDevRoom())
    {
        return;
    }
    const GridPoint cur{g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift,
                        g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift};
    const auto facing = static_cast<std::uint8_t>(g_Game.members[0].facing);
    if (s_runtime.fsm.BeginBattlePreview(cur, facing) && s_runtime.fsm.CompleteTransition())
    {
        s_runtime.state.BeginBattlePreviewWait();
    }
}

bool LaunchInArenaEncounter(int encounter, int area)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        s_runtime.pending.kind != PendingKind::None ||
        (g_AreaWalkFlags & AREA_WALK_TRANSITION) != 0U ||
        s_runtime.state.map_state != layout::MapBuildState::Ready ||
        g_AreaMap.cell_codes == nullptr)
    {
        return false;
    }
    return ChallengeSanctuaryBoss(encounter, area);
}

bool LaunchInArenaFormation(int area, int formation)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        area < 0 || area >= AREA_COUNT || formation < 0 || formation >= kDevFormationSlots ||
        s_runtime.pending.kind != PendingKind::None ||
        (g_AreaWalkFlags & AREA_WALK_TRANSITION) != 0U ||
        s_runtime.state.map_state != layout::MapBuildState::Ready ||
        g_AreaMap.cell_codes == nullptr)
    {
        return false;
    }
    if (!LoadEncounterBlockIntoRam(area))
    {
        return false;
    }
    return LaunchSanctuaryGroup(formation);
}

bool QueueWarp(int area)
{
    if (SandboxActive() || g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT)
    {
        return false;
    }
    if (!s_runtime.state.CanEnterAreaFromWorld(area))
    {
        core::Log::Warn("dev", "Blocked non-menu warp request into Dev Room area {}", area);
        return false;
    }
    QueuePending(PendingKind::Warp, area, 0, 0, 0);
    return true;
}

bool QueueEncounter(int encounter)
{
    if (SandboxActive() || g_GameMode != GAME_MODE_FIELD || encounter <= 0 ||
        encounter >= BATTLE_ENC_COUNT)
    {
        return false;
    }
    const auto row = ScriptedCatalogEntry(encounter);
    if (!row)
    {
        return false;
    }
    if (std::cmp_equal(g_GameAreaId, kDevRoomAreaID) &&
        LaunchInArenaEncounter(encounter, row->area))
    {
        return true;
    }
    BookmarkBattlePreviewIfInDevRoom();
    QueuePending(PendingKind::Encounter, row->area, 0, encounter, 0);
    return true;
}

bool QueueFormation(int area, int formation)
{
    if (SandboxActive() || g_GameMode != GAME_MODE_FIELD || area < 0 || area >= AREA_COUNT ||
        formation < 0 || formation >= kDevFormationSlots)
    {
        return false;
    }
    if (std::cmp_equal(g_GameAreaId, kDevRoomAreaID) && LaunchInArenaFormation(area, formation))
    {
        return true;
    }
    BookmarkBattlePreviewIfInDevRoom();
    QueuePending(PendingKind::Formation, area, formation, 0, 0);
    return true;
}

bool QueueCharacter(int index, PendingKind kind)
{
    if (SandboxActive() || g_GameMode != GAME_MODE_FIELD || index < 0 || index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    QueuePending(kind, 0, 0, 0, index);
    return true;
}

bool EnterWorldRoom()
{
    if (SandboxActive() || s_runtime.pending.kind != PendingKind::None ||
        !CanSafelyEnterDevRoomFromField())
    {
        core::Log::Warn("dev", "Refused Dev Room entry outside safe idle field (area={}, mode={})",
                        static_cast<int>(g_GameAreaId), static_cast<int>(g_GameMode));
        return false;
    }
    if (std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID) && s_runtime.fsm.phase != Phase::Inactive)
    {
        ResetWorldRoomState();
    }
    s_runtime.state.ArmMenuTransition();
    if (!QueueWarp(kDevRoomAreaID))
    {
        s_runtime.state.DisarmMenuTransition();
        return false;
    }
    return true;
}

bool ExitWorldRoom()
{
    if (SandboxActive() || g_GameMode != GAME_MODE_FIELD ||
        s_runtime.pending.kind != PendingKind::None ||
        std::cmp_not_equal(g_GameAreaId, kDevRoomAreaID) || !s_runtime.fsm.IsInDevRoom())
    {
        return false;
    }
    int return_area = s_runtime.fsm.ctx.return_field_area;
    if (return_area < 0 || return_area >= AREA_COUNT || return_area == kDevRoomAreaID)
    {
        return_area = s_runtime.fsm.ctx.saved_last_area_id;
    }
    if (return_area < 0 || return_area >= AREA_COUNT || return_area == kDevRoomAreaID)
    {
        return false;
    }
    QueuePending(PendingKind::Return, return_area, 0, 0, 0);
    s_runtime.pending.return_x = s_runtime.fsm.ctx.return_field_x;
    s_runtime.pending.return_y = s_runtime.fsm.ctx.return_field_y;
    s_runtime.pending.return_facing = s_runtime.fsm.ctx.return_field_facing;
    s_runtime.pending.saved_last_area_id = s_runtime.fsm.ctx.saved_last_area_id;
    s_runtime.pending.saved_last_x = s_runtime.fsm.ctx.saved_last_x;
    s_runtime.pending.saved_last_y = s_runtime.fsm.ctx.saved_last_y;
    s_runtime.pending.saved_last_cell_type = s_runtime.fsm.ctx.saved_last_cell_type;
    ClearSpawnedDevRoomNpcs();
    (void)s_runtime.fsm.BeginExitToField();
    return true;
}

int TakeDevRoomOpenRequest()
{
    if (Runtime().sandbox.step == SandboxStep::Return)
    {
        return runtime::kSandboxReturnRequest;
    }
    return s_runtime.state.workbench_request.TakeRoom();
}

int TakeDevRoomOpenTabRequest()
{
    return s_runtime.state.workbench_request.TakeTab();
}

void SetDevRoomEnabled(bool enabled)
{
    s_runtime.state.SetEnabled(enabled);
}

void QueuePending(PendingKind kind, int area, int formation, int encounter, int character_id)
{
    s_runtime.pending = {.kind = kind,
                         .area = area,
                         .formation = formation,
                         .encounter = encounter,
                         .character_id = character_id};
    s_runtime.state.SetPendingKind(kind);
}

} // namespace bof3::detail

namespace bof3
{

runtime::DevRoom DevRoomServices()
{
    using namespace bof3::detail;
    bof3::ActiveLifecycleRegistry().Register("dev_room",
                                             {
                                                 .on_game_loaded = &ClearDevRoomSessionState,
                                                 .on_session_reset = &DevRoomReset,
                                                 .on_state_restored = &OnDevRoomStateRestored,
                                             });
    runtime::DevRoom services{};
    BindCatalogServices(services);
    services.reset = &DevRoomReset;
    services.extension_count = &DevRoomExtensionCount;
    services.extension = &DevRoomExtensionAt;
    services.actor_count = &DevRoomActorCount;
    services.actor = &DevRoomActor;
    services.warp_party_to_actor = &DevRoomWarpPartyToActor;
    services.bring_actor_to_party = &DevRoomBringActorToParty;
    services.trigger_actor_interaction = &DevRoomTriggerActorInteraction;
    services.set_actor_hidden = &DevRoomSetActorHidden;
    services.cycle_actor_sprite = &DevRoomCycleActorSprite;
    services.flag_count = &DevRoomFlagCount;
    services.flag = &DevRoomFlag;
    services.set_flag = &DevRoomSetFlag;
    services.scenario_state = &DevRoomScenarioState;
    services.reset_scenario_step = &DevRoomResetScenarioStep;
    services.set_all_chests = &DevRoomSetAllChests;
    services.set_all_search_spots = &DevRoomSetAllSearchSpots;
    services.enter_world_room = &EnterWorldRoom;
    services.exit_world_room = &ExitWorldRoom;
    services.world_extension_count = &DevRoomWorldExtensionCount;
    services.world_extension = &DevRoomWorldExtensionAt;
    services.take_open_request = &TakeDevRoomOpenRequest;
    services.take_open_tab_request = &TakeDevRoomOpenTabRequest;
    services.set_enabled = &SetDevRoomEnabled;
    services.register_extension = &DevRoomRegisterExtension;
    services.unregister_extension = &DevRoomUnregisterExtension;
    services.register_world_extension = &DevRoomRegisterWorldExtension;
    services.unregister_world_extension = &DevRoomUnregisterWorldExtension;
    BindWorldServices(services);
    services.register_custom_room = &DevRoomRegisterCustomRoom;
    services.unregister_custom_room = &DevRoomUnregisterCustomRoom;
    services.register_station = &DevRoomRegisterStation;
    services.unregister_station = &DevRoomUnregisterStation;
    services.nearby_npc_dialog = &DevRoomNearbyNpcDialog;
    services.invoke_npc_choice = &DevRoomInvokeNpcChoice;
    services.return_to_saved_field = &ExitWorldRoom;
    return services;
}

#ifndef NDEBUG
bool QueueStagePreview(int area, int encounter)
{
    using namespace bof3::detail;
    if (area == kDevRoomAreaID)
    {
        return EnterWorldRoom();
    }
    const bool queued = encounter > 0 ? QueueEncounter(encounter) : QueueWarp(area);
    if (queued)
    {
        Runtime().pending.stage_preview = true;
    }
    return queued;
}
#endif

void DevRoomTick()
{
    using namespace bof3::detail;
    GuardUnauthorizedDevRoomEntry();
    if (std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        g_EncounterSteps = 0U;
    }
    if (SandboxActive())
    {
        TickSandbox();
    }
    else
    {
        TickBattlePreviewReturn();
        TickWorldRoomInit();
    }
    if (!SandboxActive() && g_GameMode == GAME_MODE_FIELD &&
        std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        if (Runtime().pending.kind == PendingKind::None)
        {
            EnforceDevRoomBounds();
            SyncDevRoomNpcs(Runtime().fsm.ctx.active_room_id);
        }
        UpdateWorldRoomStations();
    }
    TickWorldRoomReturnPad();
    if (Runtime().pending.kind == PendingKind::None)
    {
        return;
    }
    const bof3::ScopedFeedbackSuppress preview_suppress(Runtime().pending.stage_preview);
    if (StepPendingAction())
    {
        ClearPending();
        return;
    }
    ++Runtime().pending.ticks;
    if (Runtime().pending.ticks >= kDevPendingDeadlineTicks)
    {
        core::Log::Warn("dev", "queued action timed out in area {} mode {}",
                        static_cast<int>(g_GameAreaId), static_cast<int>(g_GameMode));
        if (SandboxActive())
        {
            Runtime().sandbox.step = SandboxStep::Return;
        }
        RollbackPendingAction();
    }
}

} // namespace bof3
