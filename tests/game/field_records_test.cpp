#include "game/mod_records.h"

#include "features/mods/v1/records.h"

#include <doctest.h>
#include <span>
#include <string_view>

extern "C"
{
#include <area/area.h>
#include <area/map.h>
#include <battle/records.h>
#include <game/game.h>
#include <game/state.h>
#include <match/bss_aliases.h>
#include <menu/gameui.h>
#include <sys/actor.h>
#include <sys/sched.h>
}

namespace
{
ModRecord Record(const char* domain, int index = 0)
{
    ModRecord result{};
    CHECK(Bof3ModView(domain, index, &result));
    return result;
}

ModField Find(const ModRecord& record, std::string_view name)
{
    for (const auto& field : std::span(record.fields, record.count))
    {
        if (field.name == name)
        {
            return field;
        }
    }
    FAIL_CHECK("missing field");
    return {};
}

void EnterMode(GameMode mode)
{
    auto& entry = g_SysThreads[0].tail.game_entry;
    entry.state = mode;
    entry.request = GAME_REQUEST_IDLE;
    g_Game.walk_flags = 0;
}

void CheckReadOnlyLeader()
{
    const auto view = Record("field");
    for (const auto* name : {"x", "y", "z", "facing"})
    {
        const auto field = Find(view, name);
        CHECK(field.minimum > field.maximum);
    }
    CHECK(Find(view, "z").minimum < 0);
}

TEST_CASE("Field scripts track the active leader and retain fractional movement")
{
    EnterMode(GAME_MODE_FIELD);
    g_AreaMapBundle.width = 100;
    g_AreaMapBundle.height = 80;
    auto& leader = g_Game.members[0];
    leader.pos.x.fixed = 0x001B8000;
    leader.pos.y.fixed = 0x00160000;
    const auto view = Record("field");
    CHECK(Find(view, "x").address == &leader.pos.x.part.integer);
    CHECK(Find(view, "y").address == &leader.pos.y.part.integer);
    CHECK(Find(view, "z").address == &leader.pos.z.part.integer);
    CHECK(Find(view, "facing").address == &leader.facing);
    CHECK(Find(view, "x").maximum == 98);
    CHECK(Find(view, "y").maximum == 79);
    CHECK(Find(Record("actors", 1), "x").address == &g_Actors[1].pos.x.part.integer);
    g_GameRequest = GAME_REQUEST_AREA_CHANGE;
    CheckReadOnlyLeader();
    g_GameRequest = GAME_REQUEST_IDLE;
    g_Game.party_size = 0;
    CHECK(Bof3ModCommand("encounter", 2, 0, 0, 0, 1));
    CHECK(g_AreaEncounterPlacement.origin.x.fixed == leader.pos.x.fixed);
    CHECK(g_AreaEncounterPlacement.origin.y.fixed == leader.pos.y.fixed);
    CheckReadOnlyLeader();
}

TEST_CASE("Field controls cannot write through live battle slots")
{
    EnterMode(GAME_MODE_BATTLE);
    g_Battle.party_count = 1;
    g_Battle.enemy_count = 1;
    CheckReadOnlyLeader();
    ModRecord actors{};
    CHECK_FALSE(Bof3ModView("actors", 0, &actors));
    CHECK_FALSE(Bof3ModCommand("encounter", 2, 0, 0, 0, 0));
    CHECK(Find(Record("slots", 0), "hp").address == &g_Game.members[0].chr.hp);
    CHECK(Find(Record("slots", 3), "hp").address == &g_BattleEnemyBattlers[0].hp);
}
} // namespace
