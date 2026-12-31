#include "sim_save.h"

#include "compat/psx/gpu/scene.h"
#include "compat/psx/kernel/vsync.h"
#include "engine/core/log/log.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/feedback/feedback_queue.h"
#include "games/bof3/qol/auto_battle.h"
#include "games/bof3/sim/sim_setup.h"
#include "sdk/runtime/dev_room.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

extern "C"
{
#ifndef NDEBUG
  // The menu overlay declares its audio IDs before the native memory aliases.
  #include "overlays/menu/start/08/start_08.h"
#endif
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
#include "common/facing.h"
#include "engine/area/encounter/encounter.h"
#include "engine/game/00/data.h"
#include "engine/party/character/character.h"
#include "engine/party/party/party.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "engine/state/scene/scene.h"
#include "match/bss_aliases.h"
#ifndef NDEBUG
  #include "battle/functions.h"
  #include "overlays/battle/battle.h"
  #include "overlays/bmagic/magic151/03/magic151_03.h"

    extern BattleEffect g_BattleEffects__emi_battle_battle_03[BATTLE_EFFECT_COUNT];
    extern u8 g_BattleMessageReadIndex;
#endif
#include "menu/gameui.h"
#include "menu/inventory.h"
#include "menu/save_data.h"
#include "scenario/flags.h"
#include "scenario/runtime.h"
#include "scenario/state.h"
#include "slus/data.h"
#include "slus/exports.h"
#include "sys/cd_format.h"

#include <engine/emi/loader/emi.h>
#include <engine/sys/flags/flags.h>
#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "sys/sched.h"
}

#include <cstring>
#include <libetc.h>

enum
{
    kInvCategoryCount = 4,
    kPartySlotEmpty = 0xFF,
    kMaxItemStack = 99,
    kMaxLevel = 99,
    kMaxClockHours = 99,
    kMaxClockMinSec = 59,
    kMaxClockTicks = 29,
    kMaxZenny = 9999999,
    kMaxCounter = 999999,
    kMaxExp = 9999999,
    kMinHp = 20,
    kMaxHp = 999,
    kMinAp = 5,
    kMaxAp = 999,
    kMinStat = 5,
    kMaxStat = 255,
    kLearnedAbilityWordBits = 32,
    kLearnedAbilityWords = 8,
    kSampleItemModulo = 64
};

#ifndef NDEBUG
namespace
{
using Lineup = std::array<u8, PARTY_SLOT_COUNT>;

struct Visit
{
    u8 chapter;
    Lineup party = {CHAR_ID_BLANK, CHAR_ID_BLANK, CHAR_ID_BLANK};
};

constexpr u8 kYoung = CHAR_ID_RYU_YOUNG;
constexpr u8 kAdult = CHAR_ID_RYU_ADULT;
constexpr u8 kNina = CHAR_ID_NINA_YOUNG;
constexpr u8 kEmpty = CHAR_ID_BLANK;
constexpr Lineup kRyuOnly{kYoung, kEmpty, kEmpty};
constexpr Lineup kAdultOnly{kAdult, kEmpty, kEmpty};
constexpr Lineup kKids{kYoung, CHAR_ID_TEEPO, CHAR_ID_REI};
constexpr Lineup kGarrPair{kAdult, CHAR_ID_GARR, kEmpty};
constexpr Lineup kChampions{kYoung, CHAR_ID_GARR, CHAR_ID_MOMO};
constexpr Lineup kGarrNina{kYoung, kNina, CHAR_ID_GARR};
constexpr Lineup kCrew{kAdult, CHAR_ID_REI, CHAR_ID_MOMO};

// A field can be revisited with a different party. These are representative visits,
// using the chapter's own starting party unless an event has changed it.
constexpr Visit kMine{SCENARIO_NEW_GAME};
constexpr Visit kWaking{SCENARIO_CEDAR_WOODS};
constexpr Visit kYraall{SCENARIO_CEDAR_WOODS, kKids};
constexpr Visit kManor{SCENARIO_MCNEIL_MANOR};
constexpr Visit kCaptured{SCENARIO_MCNEIL_MANOR, kKids};
constexpr Visit kJourney{SCENARIO_WYNDIA};
constexpr Visit kEscape{SCENARIO_WYNDIA, {kYoung, kNina, kEmpty}};
constexpr Visit kWyndia{SCENARIO_MOMO_TOWER};
constexpr Visit kTower{SCENARIO_MOMO_TOWER, {kYoung, kNina, CHAR_ID_MOMO}};
constexpr Visit kContest{SCENARIO_CONTEST};
constexpr Visit kAfterContest{SCENARIO_RHAPALA, kChampions};
constexpr Visit kRhapala{SCENARIO_RHAPALA};
constexpr Visit kLighthouse{SCENARIO_ANGEL_TOWER};
constexpr Visit kTowerRoad{SCENARIO_ANGEL_TOWER, kGarrNina};
constexpr Visit kAdultMine{SCENARIO_ADULT_DAUNA, kGarrPair};
constexpr Visit kReunion{SCENARIO_ADULT_DAUNA, {kAdult, CHAR_ID_NINA_ADULT, CHAR_ID_REI}};
constexpr Visit kFactory{SCENARIO_HIDDEN_FACTORY, kCrew};
constexpr Visit kGuild{SCENARIO_JUNK_TOWN};
constexpr Visit kGaistDuel{SCENARIO_JUNK_TOWN, kAdultOnly};
constexpr Visit kMariner{SCENARIO_SHISU};
constexpr Visit kCrossing{SCENARIO_BLACK_SHIP};
constexpr Visit kColony{SCENARIO_DRAGNIER};
constexpr Visit kDesert{SCENARIO_DESERT_OF_DEATH};
constexpr Visit kApproach{SCENARIO_DESERT_OF_DEATH, kCrew};
constexpr Visit kDream{SCENARIO_DESERT_OF_DEATH, kAdultOnly};
constexpr Visit kStation{SCENARIO_MYRIA_STATION};
constexpr Visit kEnding{SCENARIO_ENDING};

// Indexed like the field archives, with a separate visit for alternate versions of a map.
// clang-format off
constexpr auto kVisits = std::to_array<Visit>({
    kManor, kAdultMine, kMine, kJourney, kMine, kWaking, kWaking, kYraall, kYraall, kYraall, // 0
    kYraall, kCaptured, kJourney, kManor, kYraall, kManor, kManor, kYraall, kManor, kYraall, // 10
    kManor, kReunion, kYraall, kYraall, kMine, kMine, kManor, kManor, kManor, kYraall, // 20
    kYraall, kMine, kAdultMine, kYraall, kAdultMine, kAdultMine, kAdultMine, kEscape, kEscape, kEscape, // 30
    kTower, kJourney, kWyndia, kReunion, kTower, kWyndia, kRhapala, kRhapala, kTower, kContest, // 40
    kContest, kJourney, kContest, kRhapala, kTower, kContest, kEscape, kRhapala, kGuild, kWyndia, // 50
    kRhapala, kYraall, kContest, kWyndia, kWyndia, kTower, kGuild, kRhapala, kMariner, kRhapala, // 60
    kRhapala, kWyndia, kRhapala, kTowerRoad, kTowerRoad, kGuild, kRhapala, kRhapala, kContest, kContest, // 70
    kContest, kContest, kTowerRoad, kTowerRoad, kTowerRoad, kTowerRoad, kColony, kRhapala, kTowerRoad, kRhapala, // 80
    kYraall, kTowerRoad, kRhapala, kRhapala, kRhapala, kManor, kYraall, kTowerRoad, kGuild, kEscape, // 90
    kFactory, kMariner, kTowerRoad, kTowerRoad, kMariner, kMariner, kMariner, kMariner, kAdultMine, kAdultMine, // 100
    kAdultMine, kFactory, kColony, kTowerRoad, kGuild, kAdultMine, kGuild, kFactory, kFactory, kFactory, // 110
    kGaistDuel, kGuild, kFactory, kColony, kColony, kDesert, kColony, kColony, kGuild, kAdultMine, // 120
    kMariner, kMariner, kMariner, kCrossing, kCrossing, kCrossing, kCrossing, kCrossing, kColony, kColony, // 130
    kColony, kDream, kDream, kColony, kColony, kColony, kColony, kDesert, kDesert, kDesert, // 140
    kDesert, kColony, kColony, kColony, kDesert, kColony, kMariner, kDesert, kStation, kStation, // 150
    kStation, kStation, kStation, kStation, kStation, kStation, kStation, kApproach, kStation, kStation, // 160
    kStation, kStation, kApproach, kStation, kStation, kLighthouse, kTowerRoad, kFactory, kGuild, kMariner, // 170
    kCrossing, kColony, kDesert, kStation, kStation, kStation, kApproach, kFactory, kCrossing, kDesert, // 180
    kYraall, kDesert, kDesert, kDesert, kColony, kGuild, kDesert, kApproach, kStation, kEnding, // 190
});
// clang-format on
static_assert(kVisits.size() == AREA_COUNT);

bool ValidStage(int area, int encounter)
{
    return area >= 0 && area < AREA_COUNT &&
           (encounter == -1 || (encounter > 0 && encounter < BATTLE_ENC_COUNT));
}

Visit StageVisit(int area, int encounter)
{
    switch (encounter)
    {
    case BATTLE_ENC_DRAGON_LORD:
        // The formation menu opens on the team selected by the Eden reunion.
        return {SCENARIO_DESERT_OF_DEATH, {kAdult, CHAR_ID_NINA_ADULT, CHAR_ID_REI}};
    case BATTLE_ENC_NUE_CAVE:
        // The cave script places Rei between Ryu and Teepo.
        return {SCENARIO_CEDAR_WOODS, {kYoung, CHAR_ID_REI, CHAR_ID_TEEPO}};
    case BATTLE_ENC_CONTEST_CLAW:
    case BATTLE_ENC_CONTEST_GARR:
        return {SCENARIO_CONTEST, kRyuOnly};
    case BATTLE_ENC_CONTEST_EMITAI:
        return {SCENARIO_CONTEST, kTower.party};
    case BATTLE_ENC_CONTEST_CAWER:
        return {SCENARIO_CONTEST, {kNina, kEmpty, kEmpty}};
    case BATTLE_ENC_CONTEST_PATRIO:
        return {SCENARIO_CONTEST, {CHAR_ID_MOMO, kEmpty, kEmpty}};
    case BATTLE_ENC_STALLION:
        // Garr joins between the two Maekyss Gorge encounters.
        return kAfterContest;
    case BATTLE_ENC_BEYD_TRAINING_1:
        return {SCENARIO_RHAPALA, kRyuOnly};
    case BATTLE_ENC_GARR_ANGEL_TOWER:
        return {SCENARIO_ANGEL_TOWER, kRyuOnly};
    case BATTLE_ENC_ANGLER:
        return {SCENARIO_JUNK_TOWN, kCrew};
    default:
        return kVisits[static_cast<std::size_t>(area)];
    }
}

Lineup StageLineup(const Visit& visit)
{
    if (visit.party[0] != kEmpty)
    {
        return visit.party;
    }
    Lineup ids{};
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const auto id = g_NewGamePresets[visit.chapter].party[i];
        // High-bit members supply sprites without occupying a playable slot.
        ids[i] = id < CHAR_ID_SLOT_COUNT ? id : kEmpty;
    }
    return ids;
}

u32 StageGenes(int area, const Visit& visit)
{
    if (area == AREA_ID_WYNDIA_CASTLE_BASEMENT ||
        (visit.chapter == SCENARIO_WYNDIA && visit.party == kEscape.party))
    {
        // Myrneg grants Flame and Accession before the rescue. Defender is later.
        return 1U << GENE_FLAME;
    }
    if (visit.chapter == SCENARIO_ADULT_DAUNA && area != AREA_ID_DAUNA_MINE_ZOMBIE_DRAGON &&
        area != AREA_ID_DAUNA_MINE_GARR)
    {
        // The encounter at Dauna precedes the Shadow and Fusion awards.
        return g_NewGamePresets[SCENARIO_HIDDEN_FACTORY].found_genes;
    }
    return g_NewGamePresets[visit.chapter].found_genes;
}

void JoinStageParty(Lineup party)
{
    g_Game.party_size = 0;
    for (auto& order : g_SaveData.party.order)
    {
        std::ranges::fill(order, kEmpty);
    }
    for (const auto id : party)
    {
        if (id != kEmpty)
        {
            (void)Party_MemberJoin(id);
        }
    }
    Party_LoadPalettes();
}

void SetStageParty(Lineup party)
{
    EMI_PartyLoadArchives(party[0], party[1], party[2], EMI_FAMILY_PL);
    JoinStageParty(party);
}

auto StageAbilityCount(u8 character, u8 ability)
{
    const std::span<const u8> list(Char_GetAbilities(character, ability, 0),
                                   CHARACTER_ABILITY_COUNT);
    return std::ranges::count(list, ability);
}

// A vehicle, a scene actor or an animated backdrop can legitimately replace
// the walkers. Only these previews may hide or overlap their party sprites.
bool ScriptedFieldView(int area)
{
    switch (area)
    {
    case AREA_ID_DAUNA_MINE_INTRO:
    case AREA_ID_NO_TEXT_25:
    case AREA_ID_TITLE_INTRO:
    case AREA_ID_TIDAL_CAVES_ENTRANCE:
    case AREA_ID_STEEL_BEACH_MAP:
    case AREA_ID_CAER_XHAN_LIFT_RIDE:
    case AREA_ID_ZIG_BOAT_ARRIVAL:
    case AREA_ID_DESERT_OF_DEATH_MAP:
    case AREA_ID_KOMBINAT_CAMP:
    case AREA_ID_UNUSED_190: // An unarmed menu restore takes the return warp.
        return true;
    default:
        return false;
    }
}

// Save order alone cannot detect an invisible leader, a missing follower or
// two actors occupying the same cell after an interrupted arrival.
bool StageActors(const Lineup& order, bool battle)
{
    const bool scripted = !battle && ScriptedFieldView(g_GameAreaId);
    // The lift and the two pre-battle dialogues keep map entry active.
    // These riders and speakers still need distinct, visible positions.
    constexpr int kElevatorInMotion = 39;
    const bool arrival =
        !battle && GAME_SCRIPT_ACTIVE() &&
        ((g_GameAreaId == AREA_ID_DESERT_MANMO && g_ScenarioState.step == 2) ||
         (g_GameAreaId == AREA_ID_MYRIA_STATION_MYRIA_FIGHT && g_ScenarioState.step == 6) ||
         (g_GameAreaId == AREA_ID_LOOP_ELEVATOR &&
          g_SaveData.scene_event.mode == kElevatorInMotion));
    const auto flags = g_GameArea.request_flags;
    const bool marker = !battle && (flags & (AREA_LOAD_FLAG_WORLD_MAP | AREA_LOAD_FLAG_FISHING));
    // Retail camp entries check scene event 119 before reducing the party to a leader.
    constexpr int kCampPartyFlag = 119;
    const bool camp_leader = (flags & AREA_LOAD_FLAG_SHOP) &&
                             !SYS_TestFlag(g_SaveData.scene_event_flags, kCampPartyFlag);
    const bool solo = marker || (!battle && (camp_leader || g_GameAreaId == AREA_ID_ADULT_CAMP ||
                                             g_GameAreaId == AREA_ID_DESERT_OF_DEATH_MAP));
    const int count = solo ? 1 : Party_CountOrder(PARTY_ORDER_FIELD);
    if (count == 0 || count != g_Game.party_size ||
        (!battle && !scripted && !arrival && (g_Game.walk_flags & AREA_WALK_MAP_LOADING)))
    {
        return false;
    }
    for (int i = 0; i < count; ++i)
    {
        const auto& member = g_Game.members[i];
        // Retail uses Ryu for the map marker even when Teepo leads the walking order.
        const auto id = marker ? g_SaveData.characters[CHAR_INDEX_RYU].character_id
                               : order[static_cast<std::size_t>(i)];
        if (!ACTOR_IN_USE(member) || !member.range_54 || member.chr.character_id != id ||
            (battle && g_PartyBattleOrder[i] != id))
        {
            return false;
        }
        if (scripted)
        {
            continue;
        }
        if (member.header.flags & (ACTOR_FLAG_HIDDEN | ACTOR_FLAG_OFFSCREEN))
        {
            return false;
        }
        for (int j = 0; j < i; ++j)
        {
            const auto& other = g_Game.members[j].pos;
            if (member.pos.x.fixed == other.x.fixed && member.pos.y.fixed == other.y.fixed)
            {
                return false;
            }
        }
    }
    return true;
}

// The torch battlers supply the stands. Separate area actors draw their flames.
bool GaistActorsReady(bool battle)
{
    constexpr u8 kAreaEffect = 0x18;
    constexpr u8 kGaistPulse = 0x64;
    constexpr int kTorchCount = 2;
    constexpr int kFieldGaist = 560;
    const auto is_flame = [](const auto& actor)
    {
        return ACTOR_IN_USE(actor) && actor.type == kAreaEffect && actor.link == kGaistPulse &&
               actor.header.step != 0;
    };
    if (std::ranges::count_if(g_SpawnedActors, is_flame) != kTorchCount)
    {
        return false;
    }
    // The transformation hides the seated actor when the boss takes his place.
    for (const auto& actor : std::span(g_Actors).first<ACTOR_COUNT>())
    {
        if (ACTOR_IN_USE(actor) && Area_GetSceneActorDefId(actor.script_section) == kFieldGaist)
        {
            return ((actor.header.flags & ACTOR_FLAG_HIDDEN) != 0) == battle;
        }
    }
    return false;
}

// A pre-battle actor uses a separate field slot, so a correct enemy count
// alone cannot catch an idle double at the command menu.
bool HasFieldDouble(int encounter)
{
    constexpr u8 kBattleRole = 7;
    constexpr int kMyriaIntro = 609;
    constexpr int kIdleBeyd = 408;
    constexpr int kMcNeilHost = 130;
    int scene = 0;
    if (encounter == BATTLE_ENC_MYRIA)
    {
        scene = kMyriaIntro;
    }
    else if (g_GameAreaId == AREA_ID_BEYD_TRAINING)
    {
        scene = kIdleBeyd;
    }
    else if (encounter == BATTLE_ENC_KASSEN)
    {
        scene = kMcNeilHost;
    }
    return scene != 0 &&
           std::ranges::any_of(std::span(g_Actors).first<ACTOR_COUNT>(),
                               [scene](const auto& actor)
                               {
                                   return ACTOR_IN_USE(actor) && actor.vars[3] != kBattleRole &&
                                          Area_GetSceneActorDefId(actor.script_section) == scene;
                               });
}

// Scripted battles create a compact enemy slot for each nonempty formation row.
// Count alone cannot distinguish the three different contests on the Dodai.
bool StageFormation(int encounter, SimStage& stage)
{
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.encounter != encounter ||
        g_Battle.party_count == 0 || g_Battle.party_count != g_Game.party_size ||
        g_Battle.enemy_count > BATTLE_ENEMY_SLOT_COUNT)
    {
        return false;
    }

    static_assert(std::size(SimStage{}.enemy_types) == ENCOUNTER_ENEMY_COUNT);
    stage.enemies = g_Battle.enemy_count;
    const auto group = s_BattleEncounters[encounter].enemy_group;
    const auto& enemies = ENCOUNTER_FORMATIONS[group].enemies;
    bool valid = true;
    for (const auto id : enemies)
    {
        if (id >= ENCOUNTER_ENEMY_COUNT)
        {
            continue;
        }
        // Ammonite has two alternate AI records. Only the two map actors are live.
        if (encounter == BATTLE_ENC_AMMONITE && stage.expected_enemies == 2)
        {
            break;
        }
        const int slot = stage.expected_enemies++;
        const auto& live = g_BattleEnemyBattlers[slot];
        stage.enemy_types[slot] = live.enemy_id.byte.type;
        // Beyd's second training script replaces his tutorial row with his
        // saved training stats before the command menu opens.
        const auto expected = encounter == BATTLE_ENC_BEYD_TRAINING_2
                                  ? static_cast<u8>(ENEMY_ID_BEYD_ALT)
                                  : ENCOUNTER_ENEMIES[id].enemy_id.byte.type;
        valid &= live.slot == slot + BATTLE_PARTY_CHARACTERS_COUNT && live.hp > 0 &&
                 live.enemy_id.byte.type == expected && live.range_54 != nullptr;
    }
    if (stage.area == AREA_ID_CONTEST_FIRST_FIGHT)
    {
        const auto& rival = g_BattleEnemyBattlers[0].pos;
        const auto& hero = g_Game.members[0].pos;
        const auto& west = g_BattleEnemyBattlers[1].pos;
        const auto& east = g_BattleEnemyBattlers[2].pos;
        valid &= west.x.fixed < east.x.fixed && rival.x.fixed == west.x.fixed &&
                 rival.y.fixed == west.y.fixed && rival.z.fixed > west.z.fixed &&
                 hero.x.fixed == east.x.fixed && hero.y.fixed == east.y.fixed &&
                 hero.z.fixed > east.z.fixed;
    }
    // A formation alone does not prove that the actors finished taking their marks.
    if (encounter == BATTLE_ENC_WORKER_OPERATOR)
    {
        // The Whelp is caught between the crane operator and the worker.
        const auto x = g_Game.members[0].pos.x.fixed;
        valid &= g_ScenarioState.step == 7 && g_ScenarioState.sub_step == 2 &&
                 g_BattleEnemyBattlers[1].pos.x.fixed < x &&
                 x < g_BattleEnemyBattlers[0].pos.x.fixed;
    }
    if (encounter == BATTLE_ENC_BULLY)
    {
        valid &= g_ScenarioState.step == 12 && g_ScenarioState.sub_step == 5;
    }
    if (encounter == BATTLE_ENC_GAZER)
    {
        valid &= g_ScenarioState.step == 14 && g_ScenarioState.sub_step == 35;
    }
    if (encounter == BATTLE_ENC_AMMONITE)
    {
        // The two branches start after a successful escape or a catch on the deck.
        valid &= g_ScenarioState.step == 9 &&
                 (g_ScenarioState.sub_step == 23 || g_ScenarioState.sub_step == 32);
    }
    if (encounter == BATTLE_ENC_MANMO)
    {
        // Manmo has a live battle slot before the sand cone has cleared.
        valid &= g_ScenarioState.step == 2 && g_ScenarioState.sub_step == 9 && g_AreaSceneMode == 3;
    }
    if (encounter == BATTLE_ENC_DRAGON_LORD)
    {
        // The enemy ID is already correct if the human actor skipped the transformation.
        constexpr int kDragonLordScene = 707;
        valid &= g_ScenarioState.step == 7 && g_ScenarioState.sub_step == 25 &&
                 ACTOR_IN_USE(g_Actors[0]) &&
                 Area_GetSceneActorDefId(g_Actors[0].script_section) == kDragonLordScene;
    }
    if (encounter == BATTLE_ENC_MYRIA)
    {
        valid &= g_ScenarioState.step == 6 && g_ScenarioState.sub_step == 14;
    }
    return valid && stage.enemies > 0 && stage.enemies == stage.expected_enemies &&
           !HasFieldDouble(encounter);
}
} // namespace

static void SeedStage(int area, int encounter)
{
    const Visit visit = StageVisit(area, encounter);
    // The title overlay owns the EXP curves, quest flags, inventory and spell grants.
    // It may wait for a character archive and must run on the game worker.
    SimClearInventory();
    Party_InitDefaults();
    Menu_StartSeedNewGame(visit.chapter);
    if (encounter <= 0 && (area == AREA_ID_FISHING_YRAAL || area == AREA_ID_FISHING_RHAPALA ||
                           area == AREA_ID_FISHING_DAUNA))
    {
        // The chapter presets omit optional purchases. Keep usable tackle and fill
        // only missing slots from McNeil's shop. Equipped items count outside the bag.
        auto& gear = g_SaveData.fishing_equipment;
        if (gear.rod_id < ACCESSORY_WOODEN_ROD || gear.rod_id > ACCESSORY_MASTERS_ROD)
        {
            gear.rod_id = ACCESSORY_WOODEN_ROD;
        }
        if (gear.lure_id < ACCESSORY_WORM || gear.lure_id > ACCESSORY_DING_FROG ||
            gear.lure_count == 0)
        {
            gear.lure_id = ACCESSORY_WORM;
            gear.lure_count = 1;
        }
    }
    g_ScenarioState.scenario_id = static_cast<s8>(visit.chapter);
    g_SceneFlags = reinterpret_cast<u32*>(g_SaveData.scene_flag_rows[visit.chapter]);
    Scene_LoadOverlay();
    while (!EMI_IsReady())
    {
        SYS_ThreadWait(1U);
    }

    // Keep earlier arrival events from replacing the party for this visit.
    struct Arrival
    {
        int area;
        u32 flag;
        bool field_only = false;
    };

    constexpr Arrival kArrivals[]{
        // The worker and prison fights still need their own pre-battle script state.
        {AREA_ID_DAUNA_MINE_WORKER, 2, true},
        {AREA_ID_DAUNA_MINE_WORKER, 10, true},
        {AREA_ID_CEDAR_WOODS_BEFORE_NUE, 0},
        {AREA_ID_CEDAR_WOODS_HOUSE_BEFORE_NUE, 1},
        {AREA_ID_WYNDIA_CASTLE, 3, true},
        {AREA_ID_WYNDIA_CASTLE_BASEMENT, 3, true},
        {AREA_ID_COLONY_OUTSIDE, 7},
        {AREA_ID_DAUNA_MINE_GARR, 2},
        {AREA_ID_RYU_DREAM_FIRST, 20},
        {AREA_ID_RYU_DREAM_LAST, 27},
        {AREA_ID_MYRIA_STATION_CHIMERA, 13},
        {AREA_ID_EDEN_TEEPO_FIGHT, 18},
        {AREA_ID_MOMO_TOWER_OUTSIDE, 1},
        {AREA_ID_ANGEL_TOWER_GARR_FIGHT, 8},
        {AREA_ID_KOMBINAT_ARRIVAL, 0},
        {AREA_ID_KOMBINAT_CAMP, 0}, // Flag 2 belongs to the later tent entrance.
        {AREA_ID_DESERT_ENTRANCE_CAMP, 0},
        {AREA_ID_OASIS, 10},
        {AREA_ID_OASIS, 11},
        // Scene_BeginSampleFight owns an entry fade and a separate actor.
        // The survey opens directly in the specimen room after that fade.
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_1, 32},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_2, 34},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_3, 37},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_4, 39},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_5_6, 40},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_5_6, 41},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_7, 42},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_8, 44},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_9, 46},
        {AREA_ID_BOSS_LOOKALIKE_SAMPLE_10_11_12, 47},
    };
    for (const auto& arrival : kArrivals)
    {
        if (area == arrival.area && (!arrival.field_only || encounter <= 0))
        {
            SYS_SetFlag(g_SceneFlags, arrival.flag);
        }
    }
    if (encounter == BATTLE_ENC_DRAGON_LORD)
    {
        SYS_SetFlag(g_SceneFlags, 19U);
        SYS_SetFlag(g_SceneFlags, 20U);
        SYS_ClearFlag(g_SceneFlags, 31U);
    }
    if (area == AREA_ID_CONTEST_FIRST_FIGHT)
    {
        // Fresh bouts have no saved Dodai HP from an earlier round.
        SYS_ClearFlag(g_SceneFlags, 30U);
        SYS_ClearFlag(g_SceneFlags, 35U);
    }
    if (visit.chapter == SCENARIO_ADULT_DAUNA)
    {
        // The chapter preset predates the age change inside the first Dauna scene.
        auto& ryu = g_SaveData.characters[CHAR_INDEX_RYU];
        auto& nina = g_SaveData.characters[CHAR_INDEX_NINA];
        ryu.character_id = kAdult;
        ryu.base.surprise_chance = 55;
        ryu.base.evasion = 8;
        ryu.base.accuracy = 100;
        nina.character_id = CHAR_ID_NINA_ADULT;
        nina.base.evasion = 12;
    }
    const auto genes = StageGenes(area, visit);
    if (genes != 0U && StageAbilityCount(CHAR_INDEX_RYU, ABILITY_ACCESSION) == 0)
    {
        (void)Char_AbilityAdd(ABILITY_ACCESSION, CHAR_INDEX_RYU, 0, 0);
    }
    g_SaveData.found_genes = genes;
    if (visit.chapter >= SCENARIO_HIDDEN_FACTORY &&
        StageAbilityCount(CHAR_INDEX_REI, ABILITY_WERETIGER) == 0)
    {
        (void)Char_AbilityAdd(ABILITY_WERETIGER, CHAR_INDEX_REI, 0, 0);
    }
    for (auto& character : g_SaveData.characters)
    {
        Char_RebuildStats(&character);
        character.hp = character.stats.max_hp;
        character.ap = character.stats.max_ap;
    }
    if (encounter == BATTLE_ENC_MIKBA)
    {
        auto& rei = g_SaveData.characters[CHAR_INDEX_REI];
        rei.hp = 0;
        rei.status |= STATUS_KO;
    }
    if (visit.party[0] != kEmpty)
    {
        SetStageParty(encounter == BATTLE_ENC_DRAGON_LORD ? kAdultOnly : visit.party);
    }
    else
    {
        Party_BattlersBuild(PARTY_ORDER_FIELD);
    }
}

int SimStartStage(int area, int encounter)
{
    if (!ValidStage(area, encounter))
    {
        return false;
    }
    const bof3::ScopedFeedbackSuppress suppress_feedback;
    SeedStage(area, encounter);
    if (area == AREA_ID_CLIFF_GAIST)
    {
        // The forge setup after Garr's conversation owns Gaist and both torch flames.
        // Moving the party here after an outdoor entry skips those actors.
        constexpr u32 kGaistMeeting = 55;
        constexpr u32 kGarrTalkComplete = 58;
        constexpr int kForgeX = 33;
        constexpr int kForgeY = 116;
        for (u32 flag = kGaistMeeting; flag <= kGarrTalkComplete; ++flag)
        {
            SYS_SetFlag(g_SceneFlags, flag);
        }
        Game_ClearScriptActive();
        g_ScenarioState.step = 0;
        g_ScenarioState.sub_step = 0;
        Game_RequestAreaChange(AREA_ID_CLIFF_GAIST, TO_COORD(kForgeX), TO_COORD_HALF(kForgeY),
                               FACING_LEFT);
        return true;
    }
    if (area == AREA_ID_DESERT_MANMO)
    {
        // The emergence script clears the sand cone that would otherwise hide Manmo.
        Scene_BeginManmoFight();
        return true;
    }
    if (area == AREA_ID_DAUNA_MINE_INTRO && encounter <= 0)
    {
        // Scene_RunMinePrologue moves to the second cell after the opening text.
        SYS_SetFlag(g_SceneFlags, 0U);
        Game_SetScriptActive();
        Game_RequestAreaChange(AREA_ID_DAUNA_MINE_INTRO, TO_COORD(68), TO_COORD(8), FACING_DOWN);
        g_ScenarioState.step = 2;
        g_ScenarioState.sub_step = 5;
        return true;
    }
    if (area == AREA_ID_END_GAME_SAVE && encounter <= 0)
    {
        Game_ClearScriptActive();
        g_ScenarioState.step = 0;
        g_ScenarioState.sub_step = 0;
        Game_RequestAreaChange(AREA_ID_END_GAME_SAVE, TO_COORD(0xB6), TO_COORD_HALF(0x12),
                               FACING_LEFT);
        return true;
    }
    if ((area == AREA_ID_TITLE_INTRO || area == AREA_ID_NO_TEXT_25) && encounter <= 0)
    {
        // The Whelp boards after its escape. The mine lift and train own their moving scenery.
        for (u32 flag = 0; flag <= 5; ++flag)
        {
            SYS_SetFlag(g_SceneFlags, flag);
        }
        Game_SetScriptActive();
        if (area == AREA_ID_TITLE_INTRO)
        {
            Game_RequestAreaChange(AREA_ID_TITLE_INTRO, TO_COORD(4), TO_COORD(36), FACING_UP);
            g_ScenarioState.step = 0;
        }
        else
        {
            Game_RequestAreaChange(AREA_ID_NO_TEXT_25, TO_COORD_HALF(11), TO_COORD(90), FACING_UP);
            g_ScenarioState.step = 11;
            g_ScenarioState.timer = 600;
        }
        g_ScenarioState.sub_step = 0;
        return true;
    }
    if (area == AREA_ID_KOMBINAT_CAMP && encounter <= 0)
    {
        // Scene_RunKombinatCamp owns the warp, companion sprites and later tent entrance.
        Game_SetScriptActive();
        g_ScenarioState.step = 2;
        g_ScenarioState.sub_step = 0;
        return true;
    }
    if (area == AREA_ID_DESERT_OF_DEATH_MAP && encounter <= 0)
    {
        // CAMP_ENTER_DESERT sets a heading and long-range coordinates. The map
        // overlay owns its local party placement, heading and camera pitch.
        constexpr int kDesertEntryX = 4608;
        constexpr int kDesertEntryY = 6143;
        constexpr int kDesertReturnFlag = 119;
        constexpr u8 kFullDesertReserve = 240;
        SYS_ClearFlag(g_SaveData.scene_event_flags, kDesertReturnFlag);
        Game_ClearScriptActive();
        Game_RequestAreaChange(AREA_ID_DESERT_OF_DEATH_MAP, TO_COORD(kDesertEntryX),
                               TO_COORD(kDesertEntryY), FACING_UP_RIGHT);
        g_SaveData.return_point.facing = FACING_UP_RIGHT;
        g_SaveData.desert.reserve = kFullDesertReserve;
        g_AreaWalkFlags |= AREA_WALK_ENTRY_PENDING;
        g_SaveData.desert.clock = 0;
        g_SaveData.desert.days = 0;
        g_AreaDesertThirstSteps = 0;
        g_AreaDesertDrainCounter = 0;
        g_SaveData.scene_event.mode = SCENE_EVENT_NONE;
        g_SaveData.scene_event.step = 0;
        g_ScenarioState.flags_01 |= 1U;
        return true;
    }
    if (area == AREA_ID_MYRIA_STATION_MYRIA_FIGHT && encounter <= 0)
    {
        // The room exists only during Myria's scripted encounter.
        encounter = BATTLE_ENC_MYRIA;
    }
    if (!bof3::QueueStagePreview(area, encounter))
    {
        return false;
    }
    if (area == AREA_ID_LOOP_ELEVATOR)
    {
        // The Samples landing scripts the three passengers before boarding.
        Game_RequestAreaChange(AREA_ID_MYRIA_STATION_AFTER_SAMPLES, TO_COORD(49), TO_COORD(96),
                               FACING_UP);
    }
    else if (encounter == BATTLE_ENC_WORKER_OPERATOR)
    {
        // The mine breakout and the return to the crane select the combat cast.
        for (u32 flag = 0; flag <= 7; ++flag)
        {
            SYS_SetFlag(g_SceneFlags, flag);
        }
        SYS_SetFlag(g_SceneFlags, 10U);
        Game_RequestAreaChange(AREA_ID_DAUNA_MINE_WORKER, TO_COORD(43), TO_COORD(35), FACING_RIGHT);
    }
    else if (encounter == BATTLE_ENC_BULLY)
    {
        // The gorge step trigger separates the three Bullies from the crowd.
        Game_RequestAreaChange(AREA_ID_MAEKYSS_GORGE, TO_COORD(29), TO_COORD(31), FACING_UP_RIGHT);
    }
    else if (encounter == BATTLE_ENC_GAZER)
    {
        // The generator and the first lighthouse exchange precede the second landing.
        SYS_SetFlag(g_SceneFlags, 39U);
        SYS_SetFlag(g_SceneFlags, 40U);
        SYS_SetFlag(g_SceneFlags, 41U);
        Game_RequestAreaChange(AREA_ID_LIGHTHOUSE_INSIDE, TO_COORD_HALF(27), TO_COORD(6),
                               FACING_LEFT);
    }
    else if (encounter == BATTLE_ENC_AMMONITE)
    {
        // Enter the chase after the deck introduction, before the escape trigger.
        SYS_SetFlag(g_SceneFlags, 47U);
        Game_RequestAreaChange(AREA_ID_BLACK_SHIP_AMMONITE, TO_COORD_HALF(31), TO_COORD_HALF(37),
                               FACING_RIGHT);
    }
    else if (encounter == BATTLE_ENC_DRAGON_LORD)
    {
        // Scene_RunTeepoFight uses the Eden return entrance before party script ten.
        constexpr int kEdenEntrance = 9;
        Game_RequestAreaChange(AREA_ID_EDEN_TEEPO_FIGHT, TO_COORD_HALF(32), TO_COORD_HALF(38),
                               AREA_ENTRY_MAP_LOADING | kEdenEntrance);
        g_GamePrevSelection = GAME_NONE;
    }
    else if (encounter == BATTLE_ENC_MYRIA)
    {
        // Scene_TeepoMyriaFightsRun loads party script zero before handing the
        // new room to Scene_RunMyriaBattle. Its intro builds the battle platform.
        Game_RequestAreaChange(AREA_ID_MYRIA_STATION_MYRIA_FIGHT, TO_COORD(22), TO_COORD(18),
                               AREA_ENTRY_MAP_LOADING);
        g_GameEntryMode = GAME_NONE;
        g_GameRequestType = GAME_NONE;
        g_GamePrevSelection = GAME_NONE;
        g_ScenarioState.step = 0;
        g_ScenarioState.sub_step = 0;
    }
    return true;
}

// Pause on the command panel with a single receiver. The normal battle
// renderer reads its status, stance and stat changes on every subsequent tick.
int SimPreviewAura(uint16_t status, uint16_t flags, uint8_t hint)
{
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.encounter != BATTLE_ENC_GARY_MOGU ||
        g_Battle.phase.mode != BATTLE_MODE_COMMANDS || g_Battle.phase.step < 2)
    {
        return 0;
    }
    auto& receiver = g_BattleEnemyBattlers[0];
    receiver.status |= status;
    switch (flags)
    {
    case SceneAuraWardBarrier:
        receiver.turn.damage_flags.value |= BATTLER_DAMAGE_DEFENDING;
        break;
    case SceneAuraStanceFocus:
        if (hint == 0)
        {
            receiver.focus_counter = 1;
        }
        else
        {
            constexpr uint8_t kLearningHint = 11;
            receiver.turn.damage_flags.value |=
                hint == kLearningHint ? BATTLER_DAMAGE_LEARNING : BATTLER_DAMAGE_EXAMINING;
        }
        break;
    case SceneAuraStatBuff:
        receiver.stat_multipliers[hint] = 1;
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
    core::Log::Info("sim", "Preview aura_applied status={} flags={} vblank={}", status, flags,
                    psx::VSyncCount());
    return 1;
}

void SimResolveBattleStep(int encounter)
{
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        return;
    }
    if (encounter == BATTLE_ENC_BALIO_SUNDER_CAPTURE)
    {
        if (g_Battle.phase.mode == BATTLE_MODE_COMMANDS || g_Battle.phase.mode == BATTLE_MODE_TURNS)
        {
            for (u8 i = 0; i < g_Battle.party_count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
            {
                g_Game.members[i].chr.hp = 0;
            }
        }
        return;
    }
    for (u8 i = 0; i < g_Battle.party_count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        auto& chr = g_Game.members[i].chr;
        chr.hp = chr.stats.max_hp = kMaxHp;
        chr.ap = chr.stats.max_ap = kMaxAp;
        chr.status = 0;
    }
    if (g_Battle.phase.mode == BATTLE_MODE_COMMANDS || g_Battle.phase.mode == BATTLE_MODE_TURNS)
    {
        for (auto& foe : g_BattleEnemyBattlers)
        {
            if (foe.header.flags != 0 && foe.hp > 1)
            {
                foe.hp = 1;
            }
        }
    }
    constexpr u8 kReadMenu = 2;
    constexpr u8 kRunCommand = 4;
    constexpr u8 kAutoCommand = 5;
    if (g_Battle.phase.mode == BATTLE_MODE_COMMANDS && g_Battle.phase.step == kReadMenu)
    {
        g_Battle.panel_slot = kAutoCommand;
        g_Battle.phase.step = kRunCommand;
        g_Battle.phase.sub_step = kAutoCommand;
    }
}

static bool NamedAbility(int ability)
{
    constexpr auto kReserved = std::to_array<int>(
        {ABILITY_NOTING_25, ABILITY_NOTING_80, ABILITY_NOTING_111, ABILITY_NOTING_112,
         ABILITY_NOTING_113, ABILITY_NOTING_127, ABILITY_NOTING_145, ABILITY_NOTING_146,
         ABILITY_NOTING_147, ABILITY_NOTING_148, ABILITY_NOTING_213, ABILITY_NOTING_214});
    return ability > 0 && ability < ABILITY_COUNT &&
           std::ranges::find(kReserved, ability) == kReserved.end();
}

// The miners' Whelp cannot open a different boss or transformation archive.
int SimPreviewAbilityValid(int ability)
{
    return NamedAbility(ability) && ability != ABILITY_WERETIGER &&
           ability != ABILITY_HEAD_CRACKER && ability != ABILITY_PARALYZER &&
           ability != ABILITY_RESTORE_FORM;
}

// The seven overlays without a named cast have independent battle selections.
int SimBattleEffectSelection(int magic)
{
    switch (magic)
    {
    case 2:
        return 2;
    case 80:
        return 27;
    case 111:
        return 119;
    case 113:
        return 10;
    case 145:
        return 149;
    case 146:
        return 150;
    case 213:
        return 148;
    default:
        return 0;
    }
}

// Standalone effects borrow an unused action only until the preview turn ends.
void SimRestorePreviewSelection(int* saved_selection)
{
    if (*saved_selection >= 0 &&
        (g_GameMode != GAME_MODE_BATTLE || g_Battle.phase.mode != BATTLE_MODE_TURNS ||
         g_Battle.action == nullptr || g_Battle.action->ability_id != ABILITY_NOTING_111))
    {
        g_BattleActionSelection[ABILITY_NOTING_111] = static_cast<u8>(*saved_selection);
        *saved_selection = -1;
    }
}

namespace
{
using runtime::PreviewCaster;

// The sandbox shares the game's one resident party. Keep the staging copy
// separate from the Dev Room's manual party-edit undo slot.
SaveData s_preview_save{};
constexpr std::array<u8, runtime::kPreviewCasters.size()> kCasterIDs{
    kAdult,       kAdult,       kAdult, CHAR_ID_NINA_ADULT, CHAR_ID_MOMO, CHAR_ID_REI,
    CHAR_ID_PECO, CHAR_ID_GARR, kAdult};

u8 FirstEnemy()
{
    for (u8 i = 0; i < BATTLE_ENEMY_SLOT_COUNT; ++i)
    {
        const auto& enemy = g_BattleEnemyBattlers[i];
        if (enemy.header.flags != 0 && enemy.hp != 0 && !(enemy.status & STATUS_KO))
        {
            return static_cast<u8>(i + BATTLE_PARTY_CHARACTERS_COUNT);
        }
    }
    return GAME_NONE;
}

u8 PreviewTarget(int ability, u8 actor, u8 enemy)
{
    const auto flags = g_Abilities[ability].targeting_flags;
    const bool opponent = (flags & ABILITY_TARGET_FLAG_OPPONENT) != 0;
    const bool enemy_side = opponent == BATTLER_IS_PLAYER(actor);
    if ((flags & ABILITY_TARGET_FLAG_ALL) == 0)
    {
        return enemy_side ? enemy : 0;
    }
    if ((flags & ABILITY_TARGET_FLAG_BOTH_SIDES) && !(flags & ABILITY_TARGET_FLAG_SELECT))
    {
        return BATTLE_TARGET_BOTH_SIDES;
    }
    return enemy_side ? BATTLE_TARGET_ENEMY_SIDE : BATTLE_TARGET_PARTY_SIDE;
}

bool RevivesAlly(int ability)
{
    return ability == ABILITY_RAISE_DEAD || ability == ABILITY_RESURRECT ||
           ability == ABILITY_RAISE_DEAD_SKILL || ability == ABILITY_RESURRECT_SKILL;
}

// Text and inspection panels normally wait for the player. A replay uses
// the panel's own timed close and keeps the original closing animation.
void AdvancePreviewPanels(int action, int& hold)
{
    constexpr u8 kWaitInput = 1;
    constexpr u8 kTimed = 2;
    constexpr u8 kReadFrames = 45;
    if (g_BattleMessageReadIndex != g_BattleMessageWriteIndex)
    {
        auto& message = g_BattleMessages[g_BattleMessageReadIndex];
        if ((message.flags & (kWaitInput | kTimed)) == kWaitInput)
        {
            message.flags |= kTimed;
            message.record_type = kReadFrames;
        }
    }
    if (action != ABILITY_IDENTIFY && action != ABILITY_FORETELL)
    {
        return;
    }
    constexpr u8 kInspect = 3;
    constexpr u8 kCloseTimer = 131;
    for (auto& effect : g_BattleEffects__emi_battle_battle_03)
    {
        if (effect.header.flags && effect.slot_mode == BATTLE_EFFECT_MODE_ACTION &&
            effect.effect_type == g_BattleActionSelection[action] &&
            effect.header.mode == kInspect && ++hold >= kReadFrames)
        {
            if (action == ABILITY_IDENTIFY)
            {
                effect.param.timer = kCloseTimer;
            }
            ++effect.header.mode;
        }
    }
}

void PrepareCast(int ability, int magic, int& selection)
{
    const auto actor = g_Battle.active_battler;
    const auto enemy = FirstEnemy();
    if (magic > 0 && ability == ABILITY_NOTING_111)
    {
        selection = g_BattleActionSelection[ABILITY_NOTING_111];
        g_BattleActionSelection[ABILITY_NOTING_111] =
            static_cast<u8>(SimBattleEffectSelection(magic));
    }
    u8 target = PreviewTarget(ability, actor, enemy);
    if (RevivesAlly(ability))
    {
        if (g_Battle.party_count > 1)
        {
            target = 1;
            g_Game.members[target].chr.status |= STATUS_KO;
            g_Game.members[target].chr.hp = 0;
        }
        else
        {
            target = enemy;
            ENEMY_COMBATANT(enemy).status |= STATUS_KO;
            ENEMY_COMBATANT(enemy).hp = 0;
        }
    }
    const bool party = BATTLER_IS_PLAYER(actor);
    auto& turn = party ? g_Game.members[actor].u.turn : ENEMY_COMBATANT(actor).turn;
    auto& ap = party ? g_Game.members[actor].chr.ap : ENEMY_COMBATANT(actor).ap;
    ap = std::max<u16>(ap, g_Abilities[ability].cost);
    turn.command.id = static_cast<u16>(ability);
    turn.command.type = BATTLE_COMMAND_ABILITY;
    turn.command.target = target;
    g_Battle.action_type = BATTLE_ACTION_ABILITY;
    g_Battle.target_selector = target;
    // Group selectors describe a side. Hit sounds still need a live turn record.
    const u8 receiver = (target & BATTLE_TARGET_BOTH_SIDES) == 0 ? target
                        : target == BATTLE_TARGET_ENEMY_SIDE     ? enemy
                                                                 : 0;
    g_Battle.active_turn = BATTLER_IS_PLAYER(receiver) ? &g_Game.members[receiver].u.turn
                                                       : &ENEMY_COMBATANT(receiver).turn;
    g_Battle.selected_actor = BATTLER_IS_PLAYER(receiver)
                                  ? &g_Game.members[receiver]
                                  : reinterpret_cast<PartyMember*>(&ENEMY_COMBATANT(receiver));
}

// Use the area's own graphics and let retail placement check footprints,
// reachability and camera bounds before committing to a battle.
bool StartFieldFormation(int formation)
{
    const auto& enemies = ENCOUNTER_FORMATIONS[formation].enemies;
    if (std::ranges::any_of(enemies,
                            [](u8 id) { return id != GAME_NONE && id >= ENCOUNTER_ENEMY_COUNT; }) ||
        std::ranges::all_of(enemies, [](u8 id) { return id == GAME_NONE; }))
    {
        return false;
    }
    // The game draws one of sixteen tickets across all formation weights.
    constexpr u8 kFormationWeight = 16;
    std::array<u8, runtime::kDevRoomFormationCount> weights{};
    for (int i = 0; i < runtime::kDevRoomFormationCount; ++i)
    {
        weights[i] = ENCOUNTER_FORMATIONS[i].weight;
        ENCOUNTER_FORMATIONS[i].weight = i == formation ? kFormationWeight : 0;
    }
    bool built = false;
    for (const auto offset : s_EncounterOriginNudges)
    {
        for (u8 direction = 0; direction < 4 && !built; ++direction)
        {
            g_EncounterOriginX = g_AreaCamera.scroll_x.fixed + offset.x;
            g_EncounterOriginY = g_AreaCamera.scroll_y.fixed + offset.y;
            built = Area_EncounterBuild(direction, 1) != 0;
        }
    }
    for (int i = 0; i < runtime::kDevRoomFormationCount; ++i)
    {
        ENCOUNTER_FORMATIONS[i].weight = weights[i];
    }
    if (built)
    {
        Game_BattleStartScripted(BATTLE_ENC_RANDOM);
    }
    return built;
}

bool AtTurnStart()
{
    return g_Battle.phase.mode == BATTLE_MODE_TURNS && g_Battle.phase.step == 0 &&
           g_Battle.phase.sub_step == 1 && g_Battle.action != nullptr;
}
}

// The miners script queues Whelp Breath as a reprisal. Boss-specific effect
// handlers only exist while their own encounter overlay is resident.
int SimPreviewAbility(int ability, int magic, int* saved_selection)
{
    if (magic > 0)
    {
        ability = ABILITY_NOTING_111;
    }
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.encounter != BATTLE_ENC_GARY_MOGU ||
        !AtTurnStart() || ability <= 0 || ability >= ABILITY_COUNT || FirstEnemy() == GAME_NONE)
    {
        return 0;
    }
    if (ability == ABILITY_NUE_STOMP)
    {
        if (BATTLER_IS_PLAYER(g_Battle.active_battler) ||
            g_Battle.action_type != BATTLE_ACTION_ATTACK)
        {
            return 0;
        }
        g_Battle.action_type = BATTLE_ACTION_ABILITY;
        g_Battle.action->type = BATTLE_ACTION_ABILITY;
        g_Battle.action->ability_id = ABILITY_NUE_STOMP;
        return 1;
    }
    if (g_Battle.active_battler != 0 || g_Battle.action_type != BATTLE_ACTION_ABILITY ||
        g_Battle.action->ability_id != ABILITY_WHELP_BREATH)
    {
        return 0;
    }
    // The mine begins in dragon form, bypassing Accession. Save the original
    // template and fund the replacement cast so the HUD keeps its retail AP.
    auto& caster = g_Game.members[0];
    s_BattleBattlerTemplates[0] = caster;
    g_Battle.saved_party_count = g_Battle.party_count;
    caster.chr.ap = static_cast<u16>(caster.chr.ap + g_Abilities[ability].cost);
    PrepareCast(ability, magic, *saved_selection);
    return 1;
}

namespace bof3
{
bool SimBattle::Queue(const runtime::BattlePreview& preview, std::string& error)
{
    const bool scripted = preview.encounter > 0;
    runtime::DevRoomEncounter fight{};
    if (m_phase != Phase::Idle || g_GameMode != GAME_MODE_FIELD)
    {
        error = "Start a preview from an idle field.";
        return false;
    }
    if ((preview.ability >= 0) == (preview.bmagic >= 0) || preview.ability >= ABILITY_COUNT ||
        (preview.bmagic >= 0 && !SimBattleEffectSelection(preview.bmagic)) ||
        static_cast<std::size_t>(preview.caster) >= kCasterIDs.size() ||
        (scripted ? !DevRoomServices().scripted(preview.encounter, fight)
                  : !ValidStage(preview.area, -1) || preview.formation < 0 ||
                        preview.formation >= runtime::kDevRoomFormationCount))
    {
        error = "Invalid preview action, caster or formation.";
        return false;
    }
    const bool boss = preview.caster == PreviewCaster::Boss;
    const bool dragon =
        preview.caster == PreviewCaster::Dragon || preview.caster == PreviewCaster::Whelp;
    if (preview.ability == ABILITY_HEAD_CRACKER &&
        (!boss || preview.encounter != BATTLE_ENC_SHROOM))
    {
        error = "Head Cracker requires Boss in Shroom (54).";
        return false;
    }
    if (preview.ability == ABILITY_PARALYZER && (!boss || preview.encounter != BATTLE_ENC_CHIMERA))
    {
        error = "Paralyzer requires Boss in Chimera (50).";
        return false;
    }
    if (preview.ability == ABILITY_NUE_STOMP &&
        (!boss || (preview.encounter != BATTLE_ENC_NUE_CAVE &&
                   preview.encounter != BATTLE_ENC_NUE_MOUNT_GLAUS)))
    {
        error = "Nue Stomp requires Boss in a Nue encounter.";
        return false;
    }
    if (preview.ability == ABILITY_WERETIGER && preview.caster != PreviewCaster::Rei)
    {
        error = "Select Rei for Weretiger.";
        return false;
    }
    if (preview.ability == ABILITY_RESTORE_FORM && preview.encounter == BATTLE_ENC_GARY_MOGU)
    {
        error = "Restore Form requires a non-Whelp encounter (e.g. Sample 9, 47).";
        return false;
    }
    if ((preview.ability == ABILITY_RESTORE_FORM && !dragon) ||
        (preview.ability == ABILITY_ACCESSION && !dragon && preview.caster != PreviewCaster::Ryu))
    {
        error = "Select Dragon or Whelp for this form change.";
        return false;
    }
    m_preview = preview;
    m_phase = Phase::Queued;
    return true;
}

void SimBattle::LoadParty(bool restoring)
{
    m_restoring = restoring;
    if (restoring)
    {
        std::ranges::copy(s_preview_save.party.order[PARTY_ORDER_FIELD], m_party.begin());
    }
    else
    {
        s_preview_save = g_SaveData;
        // Weretiger replaces a section of a retail party archive. Paralyzer
        // needs a surviving ally to finish the turn.
        m_party = {kCasterIDs[static_cast<std::size_t>(m_preview.caster)], kEmpty, kEmpty};
        if (m_preview.ability == ABILITY_WERETIGER)
        {
            m_party = {CHAR_ID_REI, CHAR_ID_MOMO, kAdult};
        }
        else if (m_preview.caster == PreviewCaster::Boss)
        {
            m_party = kCrew;
        }
        else if (RevivesAlly(m_preview.ability) || m_preview.ability == ABILITY_SACRIFICE)
        {
            m_party[1] = m_party[0] == kAdult ? CHAR_ID_NINA_ADULT : kAdult;
        }
    }
    // A frame boundary runs outside the game thread. The loader must be
    // allowed to advance between program, sprite and palette requests.
    EMI_PartyLoadCode(m_party[0], m_party[1], m_party[2]);
    m_phase = Phase::LoadingCode;
}

void SimBattle::Start()
{
    if (!EMI_IsReady() || g_GameMode != GAME_MODE_FIELD)
    {
        return;
    }
    const auto svc = DevRoomServices();
    const auto& p = m_preview;
    if (m_phase == Phase::Queued || m_phase == Phase::Arena)
    {
        const bool loading =
            g_GameRequest != GAME_REQUEST_IDLE || (g_Game.walk_flags & AREA_WALK_TRANSITION) != 0;
        if (p.formation >= 0 && (g_GameAreaId != p.area || loading))
        {
            if (m_phase == Phase::Queued)
            {
                m_phase = svc.warp_area(p.area) ? Phase::Arena : Phase::Idle;
            }
            return;
        }
        LoadParty(false);
        return;
    }
    if (m_phase == Phase::LoadingCode)
    {
        EMI_PartyLoad(m_party[0], m_party[1], m_party[2], EMI_FAMILY_PL);
        m_phase = Phase::LoadingSprites;
        return;
    }
    if (m_phase != Phase::LoadingSprites)
    {
        return;
    }
    if (m_restoring)
    {
        g_SaveData = s_preview_save;
        JoinStageParty(m_party);
        g_SaveData = s_preview_save;
        m_phase = m_preview.loop ? Phase::Queued : Phase::Idle;
        core::Log::Info("sim", "Restored preview party");
        return;
    }
    JoinStageParty(m_party);
    const bool ok =
        p.encounter > 0 ? svc.fight_encounter(p.encounter) : StartFieldFormation(p.formation);
    if (!ok)
    {
        core::Log::Error("sim", "Preview formation unavailable");
        Stop();
        LoadParty(true);
        return;
    }
    m_phase = Phase::Entering;
}

void SimBattle::Stop()
{
    m_preview.loop = false;
    if (m_phase == Phase::Queued || m_phase == Phase::Arena)
    {
        m_phase = Phase::Idle;
    }
    else if (m_phase == Phase::Control && g_GameMode == GAME_MODE_BATTLE)
    {
        ReturnToField();
    }
}

void SimBattle::ReturnToField()
{
    // Use the escape result to leave without awarding experience, items or
    // story progression. A terminal action needs a fresh formation to repeat.
    constexpr u8 kReturnToField = 3;
    g_Battle.flags &= ~static_cast<u16>(BATTLE_STATE_COMMAND_ARMED);
    g_Battle.outcome.result = 0;
    g_Battle.phase.mode = BATTLE_MODE_RESULT;
    g_Battle.phase.step = kReturnToField;
    g_Battle.phase.sub_step = 0;
    g_Battle.ui_step = g_Battle.ui_mode = 0;
    m_phase = Phase::Finished;
}

void SimBattle::Observe()
{
    if (m_phase == Phase::Idle)
    {
        return;
    }
    if (m_phase == Phase::Queued || m_phase == Phase::Arena || m_phase == Phase::LoadingCode ||
        m_phase == Phase::LoadingSprites)
    {
        Start();
        return;
    }
    SimRestorePreviewSelection(&m_selection);
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        if (m_phase != Phase::Entering && g_GameMode == GAME_MODE_FIELD && EMI_IsReady())
        {
            LoadParty(true);
        }
        return;
    }
    if (g_GameEntrySubstate != kBattleUpdateStep ||
        g_Battle.encounter != std::max(0, m_preview.encounter))
    {
        return;
    }
    if (m_phase == Phase::Casting)
    {
        if (g_Battle.phase.mode == BATTLE_MODE_RESULT)
        {
            core::Log::Info("sim", "Completed ability={} vblank={}", m_action, psx::VSyncCount());
            if (!m_preview.loop)
            {
                m_phase = Phase::Control;
                return;
            }
            ReturnToField();
            return;
        }
        AdvancePreviewPanels(m_action, m_hold);
    }
    if (m_phase == Phase::Control)
    {
        if (g_Battle.phase.mode == BATTLE_MODE_TURN_SETUP)
        {
            g_Battle.flags &= ~static_cast<u16>(BATTLE_STATE_COMMAND_ARMED);
            g_Battle.step_counter = 2;
        }
        return;
    }
    if (m_phase == Phase::Finished)
    {
        return;
    }
    if (m_phase == Phase::Entering)
    {
        // Slot zero and unused action records have no animation. Leave
        // their battle at the command menu as a lighting control.
        m_phase = Phase::Ready;
        if (m_preview.bmagic < 0 && !NamedAbility(m_preview.ability))
        {
            m_phase = Phase::Control;
            core::Log::Info("sim", "No animation for reserved slot {}", m_preview.ability);
            return;
        }
    }
    // The command menu prepares the caster name and the event panel used by Accession.
    // Arm the normal attack queue only after the menu has selected its first member.
    constexpr u8 kReadMenu = 2;
    constexpr u8 kRunCommand = 4;
    constexpr u8 kAutoCommand = 5;
    if (g_Battle.phase.mode == BATTLE_MODE_COMMANDS && g_Battle.phase.step == kReadMenu)
    {
        g_Battle.panel_slot = kAutoCommand;
        g_Battle.phase.step = kRunCommand;
        g_Battle.phase.sub_step = kAutoCommand;
        return;
    }
    if (g_Battle.phase.mode != BATTLE_MODE_TURNS || g_Battle.phase.step != 0)
    {
        return;
    }
    const u8 enemy = FirstEnemy();
    if (enemy == GAME_NONE || g_Battle.party_count == 0)
    {
        return;
    }
    AdvanceTurn(enemy);
}

void SimBattle::AdvanceTurn(std::uint8_t enemy)
{
    const bool boss = m_preview.caster == PreviewCaster::Boss;
    const u8 actor = boss ? enemy : 0;
    const bool dragon =
        m_preview.caster == PreviewCaster::Dragon || m_preview.caster == PreviewCaster::Whelp;
    const bool transformed =
        (g_Game.members[0].u.turn.action_flags.value & BATTLER_ACTION_DRAGON_FORM) != 0;
    const int requested =
        m_preview.bmagic > 0 ? static_cast<int>(ABILITY_NOTING_111) : m_preview.ability;
    if (g_Battle.phase.sub_step == 0)
    {
        if (m_phase == Phase::Casting)
        {
            core::Log::Info("sim", "Completed ability={} vblank={}", m_action, psx::VSyncCount());
        }
        if (m_phase == Phase::Casting && m_action == requested && !m_preview.loop)
        {
            // Hold cleanly in battle idle after the requested spell finishes so
            // transformations, damage numbers, and enemies settle without exiting
            // to the field or firing another turn.
            g_Battle.flags &= ~static_cast<u16>(BATTLE_STATE_COMMAND_ARMED);
            g_Battle.turn_cursor = g_Battle.turn_count;
            m_phase = Phase::Control;
            return;
        }
        if (m_phase == Phase::Casting && m_action == requested && g_Game.members[0].chr.hp == 0)
        {
            ReturnToField();
            return;
        }
        auto& member = g_Game.members[0].chr;
        member.hp = member.stats.max_hp = kMaxHp;
        member.ap = member.stats.max_ap = kMaxAp;
        member.status = 0;
        if (m_preview.loop)
        {
            for (auto& foe : g_BattleEnemyBattlers)
            {
                if (foe.header.flags != 0 && foe.hp != 0)
                {
                    constexpr u16 kPreviewEnemyHp = 9999;
                    foe.hp = foe.stats.max_hp = kPreviewEnemyHp;
                    foe.status = 0;
                }
            }
        }
        g_Battle.flags &= ~static_cast<u16>(BATTLE_STATE_COMMAND_ARMED);
        g_Battle.turn_cursor = 0;
        g_Battle.turn_count = 1;
        g_Battle.turn_order[0] = actor;
        m_phase = Phase::Ready;
        return;
    }
    if (!AtTurnStart() || g_Battle.active_battler != actor || m_phase != Phase::Ready)
    {
        return;
    }
    m_action = dragon && !transformed ? static_cast<int>(ABILITY_ACCESSION) : requested;
    if (m_action == ABILITY_RESTORE_FORM &&
        (s_BattleBattlerTemplates[0].header.flags & PARTY_MEMBER_FLAG_OCCUPIED) == 0)
    {
        core::Log::Error("sim", "Restore Form unavailable without a saved human battler template");
        ReturnToField();
        return;
    }
    if (m_action == ABILITY_ACCESSION)
    {
        g_Battle.genes[0] = GENE_FLAME;
        g_Battle.genes[1] = GENE_DEFENDER;
        g_Battle.gene_count = m_preview.caster == PreviewCaster::Whelp ? 1 : 2;
        g_Battle.saved_party_count = g_Battle.party_count;
    }
    PrepareCast(m_action, m_preview.bmagic, m_selection);
    core::Log::Info(
        "sim", "Cast ability={} module={} encounter={} actor={} character={} target={} vblank={}",
        m_action, m_preview.bmagic, g_Battle.encounter, actor, g_Game.members[0].chr.character_id,
        g_Battle.target_selector, psx::VSyncCount());
    m_hold = 0;
    m_phase = Phase::Casting;
}
}

int SimReadStage(int area, int encounter, SimStage* stage)
{
    if (!stage || !ValidStage(area, encounter) || g_GameAreaId != area)
    {
        return 0;
    }
    *stage = {};
    const auto visit = StageVisit(area, encounter);
    const auto order = StageLineup(visit);
    stage->area = g_GameAreaId;
    stage->chapter = static_cast<unsigned char>(g_ScenarioState.scenario_id);
    stage->level = g_SaveData.characters[CHAR_INDEX_RYU].level;
    stage->genes = g_SaveData.found_genes;
    stage->mode = g_GameMode;
    bool ok = stage->chapter == visit.chapter && stage->genes == StageGenes(area, visit) &&
              StageAbilityCount(CHAR_INDEX_RYU, ABILITY_ACCESSION) == (stage->genes != 0U) &&
              StageAbilityCount(CHAR_INDEX_REI, ABILITY_WERETIGER) ==
                  (visit.chapter >= SCENARIO_HIDDEN_FACTORY);
    // Scene_SpawnCampPair owns both follower slots during the opening conversation.
    // The stashed field and battle orders are the travelling party restored after camp.
    const bool camp = area == AREA_ID_KOMBINAT_CAMP && encounter <= 0;
    if (camp)
    {
        constexpr u8 kPartyRole = 6;
        const auto companions = std::ranges::count_if(
            std::span(g_Actors).first<ACTOR_COUNT>(), [](const auto& actor)
            { return ACTOR_IN_USE(actor) && actor.vars[3] == kPartyRole && actor.sprite_section; });
        ok &= GAME_SCRIPT_ACTIVE() && !SYS_TestFlag(g_SceneFlags, 2U);
        ok &= companions == 2 && g_Game.party_size == 1 && g_PartyFieldOrder[0] == kAdult;
    }
    for (std::size_t i = 0; i < order.size(); ++i)
    {
        stage->party[i] = camp ? g_StashedPartyIds[i] : g_PartyFieldOrder[i];
        ok &= order[i] == stage->party[i] && (!camp || order[i] == g_StashedBattleIds[i]);
    }
    if (area == AREA_ID_CLIFF_GAIST)
    {
        ok &= GaistActorsReady(encounter > 0);
    }
    if (!ok || !StageActors(order, encounter > 0))
    {
        return 0;
    }
    if (encounter > 0)
    {
        return StageFormation(encounter, *stage);
    }
    return g_GameMode == GAME_MODE_FIELD || g_GameMode == GAME_MODE_FISHING ||
           g_GameMode == GAME_MODE_MESSAGE;
}

#endif

void SimApplyCharacterLevels(int level)
{
    u8 clamped;
    int is_max;
    u16 hp;
    u16 ap;
    u16 stat;
    u32 exp;
    int i;

    if (level < 1)
    {
        clamped = 1;
    }
    else if (level > kMaxLevel)
    {
        clamped = kMaxLevel;
    }
    else
    {
        clamped = (u8)level;
    }

    is_max = clamped >= kMaxLevel;
    hp = is_max ? kMaxHp : kMinHp;
    ap = is_max ? kMaxAp : kMinAp;
    stat = is_max ? kMaxStat : kMinStat;
    exp = is_max ? (u32)kMaxExp : 0U;

    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* rec = &g_SaveData.characters[i];
        rec->level = clamped;
        rec->exp = exp;
        rec->hp = hp;
        rec->ap = ap;
        rec->stats.max_hp = hp;
        rec->stats.max_ap = ap;
        rec->stats.power = stat;
        rec->stats.defense = stat;
        rec->stats.agility = stat;
        rec->stats.intelligence = stat;
        rec->base.max_hp = hp;
        rec->base.max_ap = ap;
        rec->base.power = stat;
        rec->base.defense = stat;
        rec->base.agility = stat;
        rec->base.intelligence = stat;
    }
}

void SimApplyParty(const u8* party, size_t count)
{
    int row;
    size_t slot;
    size_t i;

    for (row = 0; row < PARTY_ORDER_COUNT; ++row)
    {
        for (slot = 0; slot < PARTY_SLOT_COUNT; ++slot)
        {
            g_SaveData.party.order[row][slot] = slot < count ? party[slot] : (u8)kPartySlotEmpty;
        }
    }
    for (i = 0; i < count; ++i)
    {
        if (party[i] < CHAR_INDEX_COUNT)
        {
            g_SaveData.characters[party[i]].party_flags |= PARTY_FLAG_JOINED;
        }
    }
}

void SimClearInventory(void)
{
    memset(g_SaveData.inventory_ids, 0, sizeof(g_SaveData.inventory_ids));
    memset(g_SaveData.inventory_counts, 0, sizeof(g_SaveData.inventory_counts));
    memset(g_SaveData.vital_item_ids, 0, sizeof(g_SaveData.vital_item_ids));
}

void SimFillInventory(void)
{
    int cat;
    int slot;
    int i;

    for (cat = 0; cat < kInvCategoryCount; ++cat)
    {
        for (slot = 0; slot < INV_SLOTS_PER_CATEGORY; ++slot)
        {
            g_SaveData.inventory_ids[cat][slot] = (u8)((slot % kSampleItemModulo) + 1);
            g_SaveData.inventory_counts[cat][slot] = kMaxItemStack;
        }
    }
    for (i = 0; i < INV_VITAL_ITEM_SLOTS; ++i)
    {
        g_SaveData.vital_item_ids[i] = (u8)(i + 1);
    }
}

void SimSetZenny(u32 zenny)
{
    g_SaveData.zenny = zenny > (u32)kMaxZenny ? (u32)kMaxZenny : zenny;
}

void SimApplyMaxCounters(void)
{
    g_SaveData.play_clock.hours = kMaxClockHours;
    g_SaveData.play_clock.minutes = kMaxClockMinSec;
    g_SaveData.play_clock.seconds = kMaxClockMinSec;
    g_SaveData.play_clock.thirtieths = kMaxClockTicks;
    g_SaveData.battle_count = kMaxCounter;
    g_SaveData.total_zenny_earned = kMaxZenny;
    g_SaveData.chests_opened = kMaxCounter;
    g_SaveData.search_spots_found = kMaxCounter;
    g_SaveData.fishing_sessions = kMaxCounter;
}

void SimApplyMagic(int magic)
{
    u32 id = (u32)magic;
    u32 word = id / (u32)kLearnedAbilityWordBits;
    u32 bit = 1U << (id % (u32)kLearnedAbilityWordBits);

    if (word < (u32)kLearnedAbilityWords)
    {
        g_SaveData.learned_abilities[word] |= bit;
    }
    g_SaveData.characters[0].abilities.healing[0] = (u8)id;
}

void SimSetScenario(int scenario)
{
    g_ScenarioState.scenario_id = (s8)scenario;
    g_ScenarioState.flags_01 = 0U;
    g_ScenarioState.mode = 0U;
}

void SimSetGameRequest(u8 request)
{
    g_GameRequest = request;
}

void SimRequestArea(uint16_t area, int32_t x, int32_t y, uint8_t facing)
{
    Game_RequestAreaChange(area, (u32)x, (u32)y, facing);
    SimSetGameRequest(GAME_REQUEST_AREA_CHANGE);
}

void SimStartBattle(uint32_t group)
{
    Game_BattleStartEncounter(kSimDefaultCoord, kSimDefaultCoord, (s32)group);
    if (group > 0U)
    {
        Game_BattleStartScripted((u8)group);
    }
}

void SimSetVideoMode(int pal)
{
    (void)SetVideoMode(pal ? MODE_PAL : MODE_NTSC);
}
