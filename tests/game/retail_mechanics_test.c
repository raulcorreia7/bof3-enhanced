#include "area/area.h"
#include "battle/records.h"
#include "common/facing.h"
#include "engine/actor/task/task.h"
#include "engine/area/map/map.h"
#include "engine/slus/slus.h"
#include "menu/gameui.h"
#include "overlays/area/area030/04/area030_04.h"
#include "overlays/commu/commu00/00/commu00_00.h"
#include "overlays/commu/commu01/07/commu01_07.h"
#include "overlays/menu/start/08/start_08.h"
#include "platform/mem.h"
#include "sys/cd.h"
#include "sys/sched.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #expr);                             \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

enum
{
    HOOKED_FISH_SLOT = 2,
    FISHING_RESULT_ACTOR = 4,
    FISHING_RESULT_READY = 4,
    FISHING_FAILURE_SCRIPT = 9,
    TROUT_RECORD = ITEM_TROUT - ITEM_JELLYFISH,
};

// Zeroed PS1 RAM address for empty sound banks and sprite scripts.
static const s32 kZeroedRamAddr = (s32)0x80010000u;

typedef union FishingWork
{
    FishingState fishing;
    Actor actor;
} FishingWork;

static void PrepareFishing(FishingWork* work, u8 result_mode)
{
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(work, 0, sizeof(*work));
    memset(g_SndBankSE, 0, sizeof(g_SndBankSE));
    work->actor.anim_delay = 2;
    // AREA030 already has the failure script selected in this fixture.
    work->actor.script_record = FISHING_FAILURE_SCRIPT;
    SELF_SET(work);
    g_FishingHookedFish = HOOKED_FISH_SLOT;
    g_FishingNewRecord = 0;
    g_SpawnedActors[FISHING_RESULT_ACTOR].header.mode = result_mode;
    g_Actors[HOOKED_FISH_SLOT].vars[3] = TROUT_RECORD;
    // Point common/area SE headers at zeroed RAM and mark voice 0 busy so SND_SEPlay
    // exits at queue_array_guard without keying voices (g_SndSEReaders is const on native).
    g_SndBankHeaders[SND_BANK_COMMON] = kZeroedRamAddr;
    g_SndBankHeaders[SND_BANK_AREA] = kZeroedRamAddr;
    g_SndSEFirstPlayFlag = -1;
    g_SndSELastVoice = 0;
    g_SndSELastRetrigger = 1;
    g_SndVoiceStatus[0] = 1;
}

static int TestFishingRecords(void)
{
    static const struct
    {
        u8 mode;
        u8 catch_length;
        u8 expected_best;
        u8 expected_record;
    } cases[] = {
        {FISHING_RESULT_READY, 64, 64, 1},
        {FISHING_RESULT_READY, 50, 50, 0},
        {FISHING_RESULT_READY, 48, 50, 0},
        {FISHING_RESULT_READY - 1, 64, 50, 0},
    };

    FishingWork work;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        PrepareFishing(&work, cases[i].mode);
        g_Actors[HOOKED_FISH_SLOT].roll_90 = cases[i].catch_length;
        g_SaveData.fish_best_catch[TROUT_RECORD] = 50;
        g_SaveData.fish_best_catch[TROUT_RECORD + 1] = 47;

        Fishing_CatchRecord();

        CHECK(g_SaveData.fish_best_catch[TROUT_RECORD] == cases[i].expected_best);
        CHECK(g_SaveData.fish_best_catch[TROUT_RECORD + 1] == 47);
        CHECK(g_FishingNewRecord == cases[i].expected_record);
        CHECK(work.fishing.sub_index == (cases[i].mode == FISHING_RESULT_READY ? 1 : 0));
    }
    SELF_SET(NULL);
    return 0;
}

static int TestFishingLureLoss(void)
{
    FishingWork work;
    PrepareFishing(&work, 0);
    FishingEquipment* equipment = &g_SaveData.fishing_equipment;
    u8* ids = g_SaveData.inventory_ids[ITEM_CATEGORY_ACCESSORY];
    u8* counts = g_SaveData.inventory_counts[ITEM_CATEGORY_ACCESSORY];
    equipment->lure_id = ACCESSORY_WORM;
    equipment->lure_count = 1;
    equipment->rod_id = ACCESSORY_WOODEN_ROD;
    ids[0] = ACCESSORY_WORM;
    counts[0] = 2;
    ids[1] = ACCESSORY_SPIRIT;
    counts[1] = 4;

    Fishing_LureConsume();
    CHECK(counts[0] == 1 && ids[0] == ACCESSORY_WORM);
    CHECK(equipment->lure_id == ACCESSORY_WORM && equipment->lure_count == 1);

    work.actor.anim_delay = 2;
    Fishing_LureConsume();
    CHECK(counts[0] == 0 && ids[0] == ITEM_NOTHING);
    CHECK(equipment->lure_id == ACCESSORY_WORM && equipment->lure_count == 1);

    work.actor.anim_delay = 2;
    Fishing_LureConsume();
    CHECK(equipment->lure_id == ITEM_NOTHING && equipment->lure_count == 0);
    CHECK(equipment->rod_id == ACCESSORY_WOODEN_ROD);
    CHECK(counts[1] == 4 && ids[1] == ACCESSORY_SPIRIT);
    SELF_SET(NULL);
    return 0;
}

static int TestFairyWorkPower(void)
{
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    // The pinned roster's clearing/building stat is 2, 1 and 4 for its first three fairies.
    g_SaveData.fairy_jobs[0] = (FairyJob){.active = 1, .type = FAIRY_JOB_CLEAR};
    g_SaveData.fairy_jobs[1] = (FairyJob){.active = 1, .type = FAIRY_JOB_BUILD};
    g_SaveData.fairy_jobs[2] = (FairyJob){.active = 1, .type = FAIRY_JOB_CLEAR};
    g_SaveData.fairy_jobs[3] = (FairyJob){.active = 0, .type = FAIRY_JOB_BUILD};
    g_SaveData.fairy_jobs[4] = (FairyJob){.active = 1, .type = FAIRY_JOB_HUNT};

    Fairy_SumClearBuildPower();
    CHECK(g_SaveData.fairy_job_sum == 6 && g_SaveData.fairy_job_target == 1);

    g_SaveData.fairy_jobs[2].type = FAIRY_JOB_BUILD;
    Fairy_SumClearBuildPower();
    CHECK(g_SaveData.fairy_job_sum == 2 && g_SaveData.fairy_job_target == 5);

    g_SaveData.fairy_jobs[0].active = 0;
    g_SaveData.fairy_jobs[1].active = 0;
    g_SaveData.fairy_jobs[2].active = 0;
    Fairy_SumClearBuildPower();
    CHECK(g_SaveData.fairy_job_sum == 0 && g_SaveData.fairy_job_target == 0);
    return 0;
}

static int TestFairyMerchantProgress(void)
{
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    g_FairyVillageUpdateCount = 0;
    g_SaveData.fairy_culture = 1;
    g_SaveData.battle_count = 100;
    // The first merchant room has an 8-byte record with level and battle stamp.
    g_FairyRooms[0] = FAIRY_ROOM_MERCHANT;
    g_FairyRoomStyles[0] = 1;

    Fairy_ProgressType5Rooms();
    CHECK(g_FairyRoomLevels[0] == 1 && g_FairyRoomTimers == 100 && g_FairyVillageUpdateCount == 0);

    g_SaveData.battle_count = 125;
    Fairy_ProgressType5Rooms();
    CHECK(g_FairyRoomLevels[0] == 1 && g_FairyRoomTimers == 100 && g_FairyVillageUpdateCount == 0);

    // The first two roster rows have merchant power 2 each. At subtype 1, this room
    // takes 14 battles per level. A stronger fairy assigned to room 2 does not contribute.
    g_SaveData.fairy_jobs[0] = (FairyJob){.active = 1, .type = 1};
    g_SaveData.fairy_jobs[1] = (FairyJob){.active = 1, .type = 1};
    g_SaveData.fairy_jobs[3] = (FairyJob){.active = 1, .type = 2};
    g_SaveData.battle_count = 113;
    Fairy_ProgressType5Rooms();
    CHECK(g_FairyRoomLevels[0] == 1 && g_FairyRoomTimers == 100 && g_FairyVillageUpdateCount == 0);

    g_SaveData.battle_count = 114;
    Fairy_ProgressType5Rooms();
    CHECK(g_FairyRoomLevels[0] == 2 && g_FairyRoomTimers == 114 && g_FairyVillageUpdateCount == 1);
    CHECK(g_FairyVillageUpdates[0].type == 0 && g_FairyVillageUpdates[0].fairy == 0);

    g_SaveData.battle_count = 200;
    Fairy_ProgressType5Rooms();
    CHECK(g_FairyRoomLevels[0] == 5 && g_FairyRoomTimers == 200 && g_FairyVillageUpdateCount == 2);

    g_SaveData.battle_count = 300;
    Fairy_ProgressType5Rooms();
    CHECK(g_FairyRoomLevels[0] == 5 && g_FairyRoomTimers == 200 && g_FairyVillageUpdateCount == 2);
    return 0;
}

void BattleHealthRead(u32* current, u32* maximum);

static int TestBattleHealth(void)
{
    u32 current;
    u32 maximum;
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.phase.mode = BATTLE_MODE_TURNS;
    g_Battle.party_count = 2;
    g_Game.members[0].chr.stats.max_hp = 25;
    g_Game.members[0].chr.hp = 20;
    g_Game.members[1].chr.stats.max_hp = 30;
    g_Game.members[1].chr.hp = 0;
    BattleHealthRead(&current, &maximum);
    CHECK(current == 20 && maximum == 55);
    g_Battle.phase.mode = BATTLE_MODE_RESULT;
    BattleHealthRead(&current, &maximum);
    CHECK(current == 0 && maximum == 0);
    g_Battle.phase.mode = BATTLE_MODE_TURNS;
    g_GameMode = 0;
    BattleHealthRead(&current, &maximum);
    CHECK(current == 0 && maximum == 0);
    return 0;
}

int SetupPartEndsStream(const u8* bytes, size_t size, size_t* offset);
extern u8 g_AreaSetupStream__emi_world00_area003_13[];
extern u8 g_AreaSetupStream__emi_world00_area015_13[];
extern AreaLoad g_AreaLoad__emi_world01_area045_13;

static int TestSplitAreaSetup(void)
{
    // A chain test split just before its 0xff operand must keep skipping
    // until the actual end opcode, even when the operand looks like one.
    const u8 head[] = {AREA_SETUP_CONTROL_IF_CHAIN, 0, AREA_SETUP_CONTROL_CHAIN_ELSE_IF};
    const u8 middle[] = {0xff, AREA_SETUP_CONTROL_CHAIN_BRANCH_END};
    const u8 end[] = {AREA_SETUP_CONTROL_CHAIN_END, AREA_SETUP_CONTROL_STREAM_END};
    size_t offset = 0;
    CHECK(!SetupPartEndsStream(head, sizeof(head), &offset) && offset == 1);
    CHECK(!SetupPartEndsStream(middle, sizeof(middle), &offset) && offset == 0);
    CHECK(SetupPartEndsStream(end, sizeof(end), &offset));

    // An unmatched scenario skips nested branches across one or two array
    // boundaries. Area 045's stream starts inside an unrelated array. The interpreter clears unused
    // actors after the final record.
    u8* const streams[] = {
        g_AreaSetupStream__emi_world00_area003_13,
        g_AreaSetupStream__emi_world00_area015_13,
        g_AreaLoad__emi_world01_area045_13.setup_stream,
    };
    g_ScenarioState.scenario_id = 0;
    for (size_t i = 0; i < sizeof(streams) / sizeof(streams[0]); ++i)
    {
        g_Actors[0].header.flags = 1;
        Area_RunSetupStream(streams[i]);
        CHECK(g_Actors[0].header.flags == 0);
    }
    return 0;
}

extern int native_find_image_by_emi(int emi_slot, int emi_entry);
extern void native_slot_load(int image);
extern void native_slot_unload(int image);
extern AreaLoad g_AreaLoad__emi_world03_area131_13;

static int TestDeepSeaArrival(void)
{
    const int chapter = native_find_image_by_emi((int)EMI_SLOT_SCENA + (int)SCENARIO_SHISU, 0);
    CHECK(chapter >= 0);
    native_slot_load(chapter);

    // The first Deep Sea crossing returns from the wave cutscene to Zig's boat
    // with flag 1 set. The deck setup spawns the camera sway actor on this visit.
    g_ScenarioState.scenario_id = SCENARIO_SHISU;
    g_GameArea.last_area_id = AREA_ID_ZIG_BOAT_ARRIVAL;
    g_GameArea.area_id = AREA_ID_ZIG_BOAT;
    g_GameArea.cell_type = 1;
    g_SceneFlags = (u32*)g_SaveData.scene_flag_rows[SCENARIO_SHISU];
    memset(g_SceneFlags, 0, SCENE_FLAG_ROW_BYTES);
    SYS_SetFlag(g_SceneFlags, 1);
    memset(g_SpawnedActors, 0, sizeof(g_SpawnedActors));
    g_Scripts = (u32)kZeroedRamAddr;
    Area_RunSetupStream(g_AreaLoad__emi_world03_area131_13.setup_stream);
    CHECK(g_SpawnedActors[0].type == 0xB1);
    g_AreaCameraRefreshCount = 0;
    Actor_DispatchAll();
    CHECK(g_SpawnedActors[0].header.mode == 1);
    CHECK(g_AreaCameraRefreshCount == 2);
    native_slot_unload(chapter);
    return 0;
}

extern AreaLoad g_AreaLoad__emi_world00_area015_13;
extern AreaLoad g_AreaLoad__emi_world00_area018_13;

static int TestEncounterRates(void)
{
    g_GameArea.area_id = AREA_ID_MCNEIL_MANOR_AREA;
    EncounterZone* const manor = g_EncounterZones[g_GameArea.area_id];
    g_ScenarioState.flags_01 = 0;
    g_AreaLoad__emi_world00_area015_13.callback();
    CHECK(manor[1].rate == 0 && manor[2].rate == 0);
    g_ScenarioState.flags_01 = 1;
    g_AreaLoad__emi_world00_area015_13.callback();
    CHECK(manor[1].rate == 2 && manor[2].rate == 2);

    g_GameArea.area_id = AREA_ID_YRAAL_ROAD;
    EncounterZone* const road = g_EncounterZones[g_GameArea.area_id];
    g_ScenarioState.scenario_id = SCENARIO_ADULT_DAUNA;
    g_AreaLoad__emi_world00_area018_13.callback();
    CHECK(road[0].rate == 0);
    g_ScenarioState.scenario_id = 0;
    g_AreaLoad__emi_world00_area018_13.callback();
    CHECK(road[0].rate == 2);
    return 0;
}

extern void Scene_RunWalletEvent(void);

static int CountVitalIds(u8 item_id)
{
    int count;
    int i;

    count = 0;
    for (i = 0; i < INV_VITAL_ITEM_SLOTS; ++i)
    {
        if (g_SaveData.vital_item_ids[i] == item_id)
        {
            count++;
        }
    }
    return count;
}

static int TestVitalItemCounts(void)
{
    // Vital items have no count array in retail: g_ItemCategoryCounts[ITEM_CATEGORY_VITAL] is
    // NULL and the PS1 item routines read/write RAM through that NULL base. Native builds must
    // keep those accesses in bounds without disturbing the occupied vital slots.
    memset(g_SaveData.vital_item_ids, 0, sizeof(g_SaveData.vital_item_ids));
    Item_VitalAdd(VITAL_ITEM_FLIER);
    Item_VitalAdd(VITAL_ITEM_EGG);

    // The manor wallet return: adding a vital item the party does not hold yet.
    CHECK(Item_Add(ITEM_CATEGORY_VITAL, VITAL_ITEM_WALLET, 1, 0));
    CHECK(g_SaveData.vital_item_ids[0] == VITAL_ITEM_FLIER);
    CHECK(g_SaveData.vital_item_ids[1] == VITAL_ITEM_EGG);
    CHECK(CountVitalIds(VITAL_ITEM_WALLET) == 1);

    // Adding it again succeeds without duplicating or stacking the vital slot.
    CHECK(Item_Add(ITEM_CATEGORY_VITAL, VITAL_ITEM_WALLET, 1, 0));
    CHECK(CountVitalIds(VITAL_ITEM_WALLET) == 1);
    CHECK(Item_Count(ITEM_CATEGORY_VITAL, VITAL_ITEM_WALLET, 0) == 1);

    // Vital items are presence-only: the first removal clears the slot and a second returns 0.
    CHECK(Item_Remove(ITEM_CATEGORY_VITAL, VITAL_ITEM_WALLET, 1, 0) == 1);
    CHECK(!Item_VitalHas(VITAL_ITEM_WALLET));
    CHECK(Item_Remove(ITEM_CATEGORY_VITAL, VITAL_ITEM_WALLET, 1, 0) == 0);
    {
        static u32 scene_flags[8];

        g_SceneFlags = scene_flags;
    }
    g_ScenarioState.sub_step = 10;
    Scene_RunWalletEvent();
    CHECK(Item_VitalHas(VITAL_ITEM_WALLET));
    CHECK(CountVitalIds(VITAL_ITEM_WALLET) == 1);
    CHECK(g_SaveData.vital_item_ids[0] == VITAL_ITEM_FLIER);
    CHECK(g_SaveData.vital_item_ids[1] == VITAL_ITEM_EGG);
    return 0;
}

void SetFastRun(int enabled);
void SetFastRunSpeed(int percent);

enum
{
    FIELD_FREE_MODE = 1,
    FIELD_SCRIPTED_MODE = 2,
    FIELD_WALK_SPEED = 3,
    RETAIL_RUN_RATE = 8,
    FAST_RUN_RATE = 16,
};

static void ResetRunner(int facing)
{
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_AreaCamera, 0, sizeof(g_AreaCamera));
    g_AreaCameraSpeed = 0;
    g_Game.current = &g_Game.members[0];
    SELF_SET(&g_Game.members[0]);
    g_Game.members[0].header.mode = FIELD_FREE_MODE;
    g_Game.members[0].header.step = 1;
    g_Game.members[0].u.field.counter.unsigned_value = FIELD_SPEED_RUN;
    SELF(Actor)->direction = (u8)facing;
}

static int RunsAt(int rate, int frames)
{
    Area_RunWalk();
    return SELF(Actor)->timer == frames &&
           SELF(Actor)->vel.x == g_FacingOffsets[SELF(Actor)->direction].x * rate &&
           g_Game.members[0].u.field.counter.unsigned_value == FIELD_SPEED_RUN;
}

static int TestFastRun(void)
{
    SetFastRunSpeed(150);
    SetFastRun(0);
    ResetRunner(FACING_RIGHT);
    CHECK(RunsAt(RETAIL_RUN_RATE, 2));

    SetFastRun(1);
    int fast_steps = 0;
    int slow_steps = 0;
    int total_frames = 0;
    for (int step = 0; step < 3; ++step)
    {
        ResetRunner(FACING_RIGHT);
        Area_RunWalk();
        total_frames += SELF(Actor)->timer;
        const int vel = SELF(Actor)->vel.x;
        if (SELF(Actor)->timer == 1 && vel == g_FacingOffsets[FACING_RIGHT].x * FAST_RUN_RATE)
        {
            ++fast_steps;
        }
        else
        {
            CHECK(SELF(Actor)->timer == 2 &&
                  vel == g_FacingOffsets[FACING_RIGHT].x * RETAIL_RUN_RATE &&
                  g_Game.members[0].u.field.counter.unsigned_value == FIELD_SPEED_RUN);
            ++slow_steps;
        }
    }
    /* Harmonic 150%: 2 fast (1f) + 1 normal (2f) = 4 frames vs retail 6 frames -> exact 1.50x */
    CHECK(fast_steps == 2 && slow_steps == 1 && total_frames == 4);

    /* Slower run speed: 50% (rate 4, timer 4) is the minimum practical bound */
    SetFastRunSpeed(50);
    ResetRunner(FACING_RIGHT);
    CHECK(RunsAt(4, 4));
    SetFastRunSpeed(25);
    ResetRunner(FACING_RIGHT);
    CHECK(RunsAt(4, 4));

    SetFastRunSpeed(200);
    ResetRunner(FACING_RIGHT);
    CHECK(RunsAt(FAST_RUN_RATE, 1) && g_AreaCameraSpeed == 8 * FAST_RUN_RATE);
    ResetRunner(FACING_UP_RIGHT);
    CHECK(RunsAt(FAST_RUN_RATE, 2));

    SetFastRunSpeed(100);
    ResetRunner(FACING_RIGHT);
    CHECK(RunsAt(RETAIL_RUN_RATE, 2));
    SetFastRunSpeed(150);
    SetFastRun(0);
    SetFastRun(1);

    ResetRunner(FACING_RIGHT);
    g_Game.flags |= GAME_FLAG_SCRIPT_ACTIVE;
    CHECK(RunsAt(RETAIL_RUN_RATE, 2));
    ResetRunner(FACING_RIGHT);
    g_Game.walk_flags |= AREA_WALK_ENTRY_PENDING;
    CHECK(RunsAt(RETAIL_RUN_RATE, 2));
    ResetRunner(FACING_RIGHT);
    g_Game.members[0].header.mode = FIELD_SCRIPTED_MODE;
    CHECK(RunsAt(RETAIL_RUN_RATE, 2));

    /* Walking speed (index 3, rate 4, timer 4) stays at retail speed so slowdown/walk is never
     * overridden by Fast Run. */
    SetFastRunSpeed(200);
    ResetRunner(FACING_RIGHT);
    g_Game.members[0].u.field.counter.unsigned_value = FIELD_WALK_SPEED;
    Area_RunWalk();
    CHECK(SELF(Actor)->timer == 4 &&
          g_Game.members[0].u.field.counter.unsigned_value == FIELD_WALK_SPEED);
    SetFastRunSpeed(50);
    ResetRunner(FACING_RIGHT);
    g_Game.members[0].u.field.counter.unsigned_value = FIELD_WALK_SPEED;
    Area_RunWalk();
    CHECK(SELF(Actor)->timer == 4 &&
          g_Game.members[0].u.field.counter.unsigned_value == FIELD_WALK_SPEED);
    SetFastRunSpeed(25);
    ResetRunner(FACING_RIGHT);
    g_Game.members[0].u.field.counter.unsigned_value = FIELD_WALK_SPEED;
    Area_RunWalk();
    CHECK(SELF(Actor)->timer == 4 &&
          g_Game.members[0].u.field.counter.unsigned_value == FIELD_WALK_SPEED);
    SetFastRunSpeed(100);
    ResetRunner(FACING_RIGHT);
    g_Game.members[0].u.field.counter.unsigned_value = FIELD_WALK_SPEED;
    Area_RunWalk();
    CHECK(SELF(Actor)->timer == 4 &&
          g_Game.members[0].u.field.counter.unsigned_value == FIELD_WALK_SPEED);

    SetFastRunSpeed(200);
    ResetRunner(FACING_RIGHT);
    g_Game.members[1].header.mode = FIELD_FREE_MODE;
    g_Game.members[1].u.field.counter.unsigned_value = FIELD_SPEED_RUN;
    g_Game.current = &g_Game.members[1];
    SELF_SET(&g_Game.members[1]);
    SELF(Actor)->direction = FACING_RIGHT;
    Area_SetWalkVelocity();
    CHECK(SELF(Actor)->timer == 1 &&
          SELF(Actor)->vel.x == g_FacingOffsets[FACING_RIGHT].x * FAST_RUN_RATE);
    SetFastRun(0);
    SetFastRunSpeed(150);
    SELF_SET(NULL);
    return 0;
}

static int TestSkillsTabHelpIds(void)
{
    static u8 prim_scratch[4096];
    static const s32 expected[SKILLS_COMMAND_COUNT] = {44, 45, 46, 38};
    for (int tab = 0; tab < SKILLS_COMMAND_COUNT; ++tab)
    {
        memset(&g_PadStates[0], 0, sizeof(g_PadStates[0]));
        memset(&g_UIPanelTasks[MENU_START_PANEL_DESCRIPTION], 0,
               sizeof(g_UIPanelTasks[MENU_START_PANEL_DESCRIPTION]));
        g_GfxPrimCursor = prim_scratch;
        g_StartSkillsCommandCursor = (s8)tab;
        Menu_SkillsChooseCommand();
        CHECK(g_UIPanelTasks[MENU_START_PANEL_DESCRIPTION].u.message.id == expected[tab]);
        CHECK(g_StartSkillCommandMessages[tab] == expected[tab]);
    }
    return 0;
}

static int TestOverlayTableBounds(void)
{
    CHECK(sizeof(g_FairyCellFrames) == COMMU_CELL_FRAME_TOTAL * sizeof(CommuCellFrame));
    CHECK(sizeof(g_FishingDrawModes) == FISHING_DRAW_MODE_COUNT * sizeof(FishingDrawMode));
    CHECK(g_FairyCellFrames[11].points[2].x == 290 && g_FairyCellFrames[11].points[2].y == 210);
    return 0;
}

static int TestSiblingFieldOffsets(void)
{
    PartyMember member;
    EMIStream stream;
    BattleState battle;
    EnemyBattler enemy;
    memset(&member, 0, sizeof(member));
    memset(&stream, 0, sizeof(stream));
    memset(&battle, 0, sizeof(battle));
    memset(&enemy, 0, sizeof(enemy));

    member.facing = FACING_UP;
    CHECK(FIELD_DELTA(PartyMember, chr.character_id, facing) < 0);
    CHECK(SIBLING_REF(&member.chr.character_id, PartyMember, chr.character_id, facing, u8) ==
          FACING_UP);
    CHECK(SIBLING_ADDR(&member.param, PartyMember, param, chr.character_id, u8) ==
          &member.chr.character_id);

    stream.read_status = 1;
    CHECK(SIBLING_ADDR(&stream.ring_base, EMIStream, ring_base, state, u8) == &stream.state);
    CHECK(SIBLING_REF(&stream.state, EMIStream, state, read_status, u8) == stream.read_status);

    CHECK((const void*)SIBLING_ADDR(&battle.command_count, BattleState, command_count, member_index,
                                    s8) == (const void*)&battle.member_index);
    CHECK((u8*)&battle.flags + FIELD_DELTA(BattleState, flags, target_selector) ==
          (u8*)&battle.target_selector);

    CHECK((u8*)&enemy.name + FIELD_DELTA(EnemyBattler, name, stats.max_hp) ==
          (u8*)&enemy.stats.max_hp);
    CHECK((u8*)&enemy.name + FIELD_DELTA(EnemyBattler, name, hp) == (u8*)&enemy.hp);
    return 0;
}

int RunRetailMechanicsTest(void)
{
    return TestFishingRecords() || TestFishingLureLoss() || TestFairyWorkPower() ||
           TestFairyMerchantProgress() || TestBattleHealth() || TestSplitAreaSetup() ||
           TestEncounterRates() || TestVitalItemCounts() || TestFastRun() ||
           TestSkillsTabHelpIds() || TestOverlayTableBounds() || TestSiblingFieldOffsets() ||
           TestDeepSeaArrival();
}
