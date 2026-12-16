#include "master_lesson_fixture.h"

#include "hooks/mods.h"
#include "native_slots.h"
#include "overlays/menu/sisyou/00/sisyou_00.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void Check(int ok, int line)
{
    if (!ok)
    {
        fprintf(stderr, "master lesson failed at line %d\n", line);
        exit(1);
    }
}

#define CHECK(expr) Check((expr), __LINE__)

const uint8_t kMasterFixtureAbilities[kMasterFixtureSkills] = {ABILITY_HEAL, ABILITY_PURIFY,
                                                               ABILITY_CURE};

static MasterSkill (*s_skills)[MASTER_SKILL_COUNT];
static Callback* s_steps;
static s16* s_messages;
static u8* s_step;
static u8* s_sub_step;
static u8* s_cursor;

static void* FindRegion(const char* name)
{
    for (int image = 0; image < native_image_count; ++image)
    {
        const NativeImage* entry = &native_images[image];
        if (strcmp(entry->id, "emi/etc/sisyou/00") != 0)
        {
            continue;
        }
        for (int chunk = 0; chunk < entry->state_chunk_count; ++chunk)
        {
            const NativeStateChunk* regions = &entry->state_chunks[chunk];
            for (int i = 0; i < regions->count; ++i)
            {
                if (strcmp(regions->regions[i].name, name) == 0)
                {
                    return regions->regions[i].ptr;
                }
            }
        }
    }
    return NULL;
}

int MasterFixtureSkillEvent(void)
{
    return HOOK_SKILL_LEARNED;
}

void MasterFixtureReset(int due)
{
    s_skills = FindRegion("s_MenuMasterSkills");
    s_steps = FindRegion("g_MasterMenuStepHandlers");
    s_messages = FindRegion("s_MenuMasterMessageIds");
    s_step = FindRegion("g_MenuMasterStep");
    s_sub_step = FindRegion("g_MenuMasterSubStep");
    s_cursor = FindRegion("g_MenuMasterCursor");
    CHECK(s_skills && s_steps && s_messages && s_step && s_sub_step && s_cursor);
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(s_skills, UINT8_MAX, sizeof(MasterSkill) * MASTER_COUNT * MASTER_SKILL_COUNT);
    for (int i = 0; i < kMasterFixtureSkills; ++i)
    {
        const u8 ability = kMasterFixtureAbilities[i];
        s_skills[MASTER_MYGAS][i] = (MasterSkill){.level = (u8)(i + 1), .ability = ability};
        g_Abilities[ability].name[0] = ability;
    }
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    ryu->master_level = 1;
    ryu->level = (u8)(1 + due);
    ryu->master_id = MASTER_MYGAS;
    g_Game.party_size = 2;
    g_Game.members[0].character_index = CHAR_INDEX_RYU;
    g_Game.members[1].character_index = CHAR_INDEX_NINA;
    g_SaveData.scene_event.selection = MASTER_MYGAS;
}

static void Tick(void)
{
    CHECK(*s_step == MASTER_STEP_LESSON || *s_step == MASTER_STEP_OFFER);
    s_steps[*s_step]();
}

static void ExpectMessage(int offset)
{
    CHECK(g_GameRequest == GAME_REQUEST_MESSAGE);
    CHECK(g_UIMessageState.request == s_messages[MASTER_MYGAS] + offset);
}

void MasterFixtureStart(void)
{
    g_GameRequest = GAME_REQUEST_IDLE;
    *s_step = MASTER_STEP_LESSON;
    *s_sub_step = 0;
    Tick();
    ExpectMessage(MASTER_MESSAGE_OFFER);
    g_GameRequest = GAME_REQUEST_IDLE;
}

void MasterFixtureLesson(int index)
{
    Tick();
    const u8 sub_step = *s_sub_step;
    for (int frame = 0; frame < 3; ++frame)
    {
        ExpectMessage(MASTER_MESSAGE_SKILL_LEARNED);
        CHECK(*s_step == MASTER_STEP_LESSON && *s_sub_step == sub_step && *s_cursor == 0);
        CHECK(g_TextVariables[1][0] == kMasterFixtureAbilities[index]);
        for (int i = 0; i < kMasterFixtureSkills; ++i)
        {
            CHECK(!!BIT_ARRAY_TEST(g_SaveData.learned_abilities, kMasterFixtureAbilities[i]) ==
                  (i <= index));
        }
        if (frame < 2)
        {
            Tick();
        }
    }
    g_GameRequest = GAME_REQUEST_IDLE;
}

void MasterFixtureFinish(void)
{
    int visited_second = 0;
    for (int guard = 0; *s_step == MASTER_STEP_LESSON && guard < 5; ++guard)
    {
        visited_second |= *s_cursor == 1;
        Tick();
        CHECK(g_GameRequest == GAME_REQUEST_IDLE);
    }
    CHECK(visited_second && *s_step == MASTER_STEP_OFFER);
    Tick();
    ExpectMessage(MASTER_MESSAGE_OFFER_REPLY);
}

static SaveData s_save;
static u8 s_saved_step;
static u8 s_saved_sub_step;
static u8 s_saved_cursor;

void MasterFixtureSave(void)
{
    s_save = g_SaveData;
    s_saved_step = *s_step;
    s_saved_sub_step = *s_sub_step;
    s_saved_cursor = *s_cursor;
}

void MasterFixtureLoad(void)
{
    g_SaveData = s_save;
    *s_step = s_saved_step;
    *s_sub_step = s_saved_sub_step;
    *s_cursor = s_saved_cursor;
    g_GameRequest = GAME_REQUEST_IDLE;
}
