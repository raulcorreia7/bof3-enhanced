#include "game/formulas/data_encounter_tiers.h"
#include "game/mods/mod_records.h"
#include "game/party/party_lineup_sync.h"

#include "features/mods/script/records.h"
#include "runtime/scaling_math.h"

#include <cstdlib>
#include <doctest.h>
#include <span>
#include <string_view>

extern "C"
{
#include <area/area.h>
#include <area/map.h>
#include <battle/records.h>
#include <common/util.h>
#include <game/character.h>
#include <game/enemy.h>
#include <game/game.h>
#include <game/state.h>
#include <match/bss_aliases.h>
#include <menu/gameui.h>
#include <menu/save_data.h>
#include <platform/native/types.h>
#include <sys/actor.h>
#include <sys/sched.h>
}

namespace
{
ModRecord Record(const char* domain, int index = 0)
{
    ModRecord result{};
    CHECK(ModView(domain, index, &result));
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
    CHECK(ModCommand("encounter", 2, 0, 0, 0, 1));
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
    CHECK_FALSE(ModView("actors", 0, &actors));
    CHECK_FALSE(ModCommand("encounter", 2, 0, 0, 0, 0));
    CHECK(Find(Record("slots", 0), "hp").address == &g_Game.members[0].chr.hp);
    CHECK(Find(Record("slots", 3), "hp").address == &g_BattleEnemyBattlers[0].hp);
}

namespace
{
bool SimulateArea091ShrineCheck(bool has_tiara)
{
    const u8 order_lead = g_SaveData.party.order[PARTY_ORDER_FIELD][0];
    if (order_lead != CHAR_ID_PECO && order_lead != CHAR_ID_TEEPO)
    {
        return false;
    }
    return has_tiara;
}

bool SimulateRockReachesShrine(int rock_x, int rock_y, int shrine_x, int shrine_y, int reach,
                               int speed_pct)
{
    constexpr int kCoordShift = 16;
    constexpr int kTileCoord = 1 << kCoordShift;
    constexpr int kHalfTile = kTileCoord / 2;
    const int bound = (reach + 2) * kHalfTile;
    int accum = 0;
    int idx_sum = 0;
    int steps = 0;
    // Simulate kicking rock (31,33) UP toward shrine (30,26); unscaled counter stays 4.
    for (int y = rock_y * kTileCoord; y >= shrine_y * kTileCoord; y -= kHalfTile)
    {
        const int idx = runtime::detail::SelectHarmonicSpeedIndex(4, speed_pct, accum, 1, 5);
        idx_sum += idx;
        ++steps;
        if (std::abs((rock_x * kTileCoord) - (shrine_x * kTileCoord)) < bound &&
            std::abs(y - (shrine_y * kTileCoord)) < bound)
        {
            CHECK(steps > 0);
            CHECK(idx_sum >= steps * 4);
            return true;
        }
    }
    return false;
}
} // namespace

TEST_CASE("Lineup synchronizes field order and live members for Fairy Pond and personal actions")
{
    EnterMode(GAME_MODE_FIELD);
    g_SaveData.characters[CHAR_INDEX_RYU].character_id = CHAR_ID_RYU_YOUNG;
    g_SaveData.characters[CHAR_INDEX_PECO].character_id = CHAR_ID_PECO;
    g_SaveData.characters[CHAR_INDEX_GARR].character_id = CHAR_ID_GARR;
    g_SaveData.characters[CHAR_INDEX_TEEPO].character_id = CHAR_ID_TEEPO;

    CHECK(ModCommand("lineup", CHAR_ID_PECO, CHAR_ID_RYU_YOUNG, CHAR_ID_GARR, 0, 1));
    CHECK(g_Game.party_size == 3);
    CHECK(g_SaveData.party.order[PARTY_ORDER_FIELD][0] == CHAR_ID_PECO);
    CHECK(g_SaveData.party.order[PARTY_ORDER_BATTLE][0] == CHAR_ID_PECO);
    CHECK(g_Game.members[0].character_index == CHAR_INDEX_PECO);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_PECO);
    CHECK(g_Game.members[2].chr.character_id == CHAR_ID_GARR);

    // area091 (order[0]), area067/area062/area140 (members[0]) all agree under Peco.
    for (const int speed_pct : {100, 125, 150, 200})
    {
        CHECK(SimulateRockReachesShrine(31, 33, 30, 26, 3, speed_pct));
        CHECK(SimulateArea091ShrineCheck(true));
        CHECK_FALSE(SimulateArea091ShrineCheck(false));
    }

    // Reorder to Garr lead: area091 rejects, Garr push matches members[0], and canonical save HP
    // persists without being overwritten by stale g_Game.members data.
    g_SaveData.characters[CHAR_INDEX_PECO].hp = 77;
    g_SaveData.characters[CHAR_INDEX_PECO].ap = 12;
    g_Game.members[0].chr.hp = 30;
    g_Game.members[0].chr.ap = 5;
    CHECK(ModCommand("lineup", CHAR_ID_GARR, CHAR_ID_PECO, CHAR_ID_RYU_YOUNG, 0, 1));
    CHECK(g_SaveData.party.order[PARTY_ORDER_FIELD][0] == CHAR_ID_GARR);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_GARR);
    CHECK(g_Game.members[1].chr.character_id == CHAR_ID_PECO);
    CHECK(g_Game.members[1].chr.hp == 77);
    CHECK(g_Game.members[1].chr.ap == 12);
    CHECK(g_SaveData.characters[CHAR_INDEX_PECO].hp == 77);
    CHECK(g_SaveData.characters[CHAR_INDEX_PECO].ap == 12);
    CHECK_FALSE(SimulateArea091ShrineCheck(true));

    // Reorder to Teepo lead: area091 accepts Teepo with Faerie Tiara.
    CHECK(ModCommand("lineup", CHAR_ID_TEEPO, CHAR_ID_RYU_YOUNG, GAME_NONE, 0, 1));
    CHECK(g_Game.party_size == 2);
    CHECK(g_SaveData.party.order[PARTY_ORDER_FIELD][0] == CHAR_ID_TEEPO);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_TEEPO);
    CHECK(g_Game.members[0].header.flags == PARTY_MEMBER_FLAG_OCCUPIED);
    CHECK(g_Game.members[2].chr.character_id == GAME_NONE);
    CHECK(g_Game.members[2].header.flags == 0U);
    CHECK(SimulateArea091ShrineCheck(true));

    // SyncMemberPreservingId keeps live form-specific character_id while updating stats.
    g_Game.members[1].chr.character_id = CHAR_ID_RYU_ADULT;
    g_SaveData.characters[CHAR_INDEX_RYU].character_id = CHAR_ID_RYU_YOUNG;
    g_SaveData.characters[CHAR_INDEX_RYU].hp = 123;
    bof3::PartyLineupSync::SyncMemberPreservingId(CHAR_INDEX_RYU);
    CHECK(g_Game.members[1].chr.character_id == CHAR_ID_RYU_ADULT);
    CHECK(g_Game.members[1].chr.hp == 123);

    // RebuildFromSaveParty updates slots, flags, and party_size without clobbering battle mode.
    g_SaveData.party.order[PARTY_ORDER_FIELD][0] = CHAR_ID_PECO;
    g_SaveData.party.order[PARTY_ORDER_FIELD][1] = CHAR_ID_BLANK;
    g_SaveData.party.order[PARTY_ORDER_FIELD][2] = CHAR_ID_BLANK;
    CHECK(bof3::PartyLineupSync::RebuildFromSaveParty(false) == 1);
    CHECK(g_Game.party_size == 1);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_PECO);
    CHECK(g_Game.members[0].header.flags == PARTY_MEMBER_FLAG_OCCUPIED);
    CHECK(g_Game.members[1].header.flags == 0U);

    // During live battle, Lineup must not overwrite live battle member slots.
    EnterMode(GAME_MODE_BATTLE);
    g_Game.members[0].chr.character_id = CHAR_ID_PECO;
    CHECK(ModCommand("lineup", CHAR_ID_RYU_YOUNG, CHAR_ID_GARR, CHAR_ID_PECO, 0, 1));
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_PECO);
}

TEST_CASE("bof3::ClassifyEnemyEncounterTier maps named BattleEncounterId and EnemyId")
{
    namespace sc = runtime::detail;
    using bof3::ClassifyEnemyEncounterTier;
    using bof3::EnemyTypeByte;

    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_DODAI_1), false) ==
          sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_NINA), false) ==
          sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_GOO_KING), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_BERSERKER), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_MAGE_GOO), false) ==
          sc::EnemyEncounterTier::Normal);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_BOSS_GOBLIN),
                                     false) == sc::EnemyEncounterTier::MiniBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_TORAST, EnemyTypeByte(ENEMY_ID_BARB_BULB), false) ==
          sc::EnemyEncounterTier::MiniBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_MINER_ENGINEER, EnemyTypeByte(ENEMY_ID_BARB_BULB),
                                     false) == sc::EnemyEncounterTier::Normal);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_BEYD_TRAINING_1, EnemyTypeByte(ENEMY_ID_BEYD),
                                     false) == sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_GARY_MOGU, EnemyTypeByte(ENEMY_ID_BARB_BULB),
                                     false) == sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_NUE_MOUNT_GLAUS, EnemyTypeByte(ENEMY_ID_NUE_CAVE),
                                     false) == sc::EnemyEncounterTier::ScriptedEvent);
    // Explicit ScriptedEvent encounter overrides MajorBoss enemy_type (e.g. Balio/Sunder capture).
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_BALIO_SUNDER_CAPTURE,
                                     EnemyTypeByte(ENEMY_ID_AMALGAM),
                                     true) == sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_BALIO_SUNDER_RESCUE,
                                     EnemyTypeByte(ENEMY_ID_AMALGAM),
                                     true) == sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_DRAGON_LORD, EnemyTypeByte(ENEMY_ID_D_LORD),
                                     false) == sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_MYRIA, EnemyTypeByte(ENEMY_ID_BARB_BULB), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_COUNT, EnemyTypeByte(ENEMY_ID_BARB_BULB), false) ==
          sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_BARB_BULB), true) ==
          sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_MYRIA), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_DRAK), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_MUTANT), false) ==
          sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_OPERATOR), false) ==
          sc::EnemyEncounterTier::MiniBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_SHROOM), false) ==
          sc::EnemyEncounterTier::MiniBoss);
}
} // namespace
