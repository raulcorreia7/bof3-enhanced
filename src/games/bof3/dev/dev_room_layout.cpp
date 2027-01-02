#include "games/bof3/dev/dev_room_layout.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bof3::detail
{
static bool ValidSandboxAbility(const runtime::SandboxStage& stage) noexcept
{
    constexpr int kStomp = 1;
    constexpr int kAccession = 151;
    constexpr int kRestoreForm = 217;
    constexpr int kRyu = 0;
    constexpr int kAdult = 7;
    constexpr int kWhelp = 10;
    return runtime::SandboxAbility(stage.effect) &&
           (stage.effect != kStomp || stage.caster == runtime::kSandboxEnemy) &&
           (stage.effect != kAccession ||
            (!stage.loop && (stage.caster == kRyu || stage.caster == kAdult))) &&
           (stage.effect != kRestoreForm || stage.caster == kWhelp);
}

static bool ValidSandboxCaster(const runtime::SandboxStage& stage) noexcept
{
    constexpr int kWhelp = 10;
    constexpr int kUnusedCaster = 9;
    constexpr int kAccession = 151;
    constexpr int kFirstForm = 4;
    constexpr int kLastForm = 14;
    constexpr int kUnusedForm = 10;
    if (stage.caster < runtime::kSandboxEnemy || stage.caster > kWhelp ||
        stage.caster == kUnusedCaster)
    {
        return false;
    }
    return stage.dragon == -1 ||
           (stage.kind == runtime::SandboxKind::Ability && stage.effect == kAccession &&
            stage.dragon >= kFirstForm && stage.dragon <= kLastForm && stage.dragon != kUnusedForm);
}

static bool ValidDummyAction(const runtime::SandboxStage& stage) noexcept
{
    if (stage.effect == -1)
    {
        return stage.caster == runtime::kSandboxParty && !stage.loop;
    }
    return ValidSandboxAbility(stage);
}

static bool ValidSandboxAction(const runtime::SandboxStage& stage) noexcept
{
    using enum runtime::SandboxKind;
    switch (stage.kind)
    {
    case Dummy:
        return ValidDummyAction(stage);
    case Ability:
        return ValidSandboxAbility(stage);
    case Aura:
        return stage.effect >= 0 &&
               static_cast<std::size_t>(stage.effect) < runtime::kPreviewAuras.size();
    case EffectModule:
        return runtime::SandboxEffectModuleSelection(stage.effect) > 0;
    case Field:
    case Menu:
    case Shop:
    case Battle:
        return true;
    }
    return false;
}

static bool ValidSandboxLocation(const runtime::SandboxStage& stage, int areas,
                                 int encounters) noexcept
{
    using enum runtime::SandboxKind;
    const bool field = stage.area >= 0 && stage.area < areas && stage.area != kAreaID;
    const bool unbound = stage.encounter == -1 && stage.formation == -1;
    switch (stage.kind)
    {
    case Dummy:
    case Menu:
    case Shop:
        return stage.area == -1 && unbound;
    case Field:
        return field && unbound;
    default:
        if (stage.encounter > 0)
        {
            return stage.encounter < encounters && stage.formation == -1;
        }
        return field && stage.encounter == -1 && stage.formation >= 0 &&
               stage.formation < runtime::kDevRoomFormationCount;
    }
}

bool ValidSandboxStage(const runtime::SandboxStage& stage, int areas, int encounters) noexcept
{
    return ValidSandboxCaster(stage) && ValidSandboxAction(stage) &&
           ValidSandboxLocation(stage, areas, encounters);
}

namespace
{

// Connected 3x3 grand sanctuary loop: central hub, four cardinal halls, and
// four corner labs linked by outer corridors so every wing is reachable with
// zero dead ends.
constexpr std::array<RoomRect, 17> kRoomsData = {{
    {42, 34, 58, 46, kTileWingBase + 0, 0, "Dark Chrysm Lab", kColorControlBlue},
    {42, 14, 58, 26, kTileWingBase + 1, 1, "World Hall", kColorWorldEmerald},
    {66, 32, 84, 48, kTileWingBase + 2, 2, "Bestiary Hall", kColorCombatRed},
    {16, 32, 34, 48, kTileWingBase + 3, 3, "Inventory Hall", kColorArmoryAmber},
    {42, 54, 58, 68, kTileWingBase + 4, 4, "Training Hall", kColorTrainingGreen},
    {16, 14, 34, 26, kTileWingBase + 5, 5, "Visual Lab", kColorVisualViolet},
    {66, 14, 84, 26, kTileWingBase + 6, 6, "Audio Lab", kColorAudioTeal},
    {66, 54, 84, 68, kTileWingBase + 7, 7, "Scenario Lab", kColorScenarioOchre},
    {16, 54, 34, 68, kTileWingBase + 8, 8, "Modder Wing", kColorModderCyan},
    {47, 26, 53, 34, kTileCorridor, -1, "North Corridor", kColorCorridorSlate},
    {58, 37, 66, 43, kTileCorridor, -1, "East Corridor", kColorCorridorSlate},
    {34, 37, 42, 43, kTileCorridor, -1, "West Corridor", kColorCorridorSlate},
    {47, 46, 53, 54, kTileCorridor, -1, "South Corridor", kColorCorridorSlate},
    {34, 18, 42, 22, kTileCorridor, -1, "Northwest Corridor", kColorCorridorSlate},
    {58, 18, 66, 22, kTileCorridor, -1, "Northeast Corridor", kColorCorridorSlate},
    {22, 26, 28, 32, kTileCorridor, -1, "West Ring", kColorCorridorSlate},
    {72, 26, 78, 32, kTileCorridor, -1, "East Ring", kColorCorridorSlate},
}};

constexpr std::array<RoomRect, 4> kOuterSouthCorridorsData = {{
    {22, 48, 28, 54, kTileCorridor, -1, "Southwest Ring", kColorCorridorSlate},
    {72, 48, 78, 54, kTileCorridor, -1, "Southeast Ring", kColorCorridorSlate},
    {34, 59, 42, 63, kTileCorridor, -1, "Southwest Corridor", kColorCorridorSlate},
    {58, 59, 66, 63, kTileCorridor, -1, "Southeast Corridor", kColorCorridorSlate},
}};

using Act = runtime::DevRoomNpcAction;
using Choice = DevRoomNpcChoiceSpec;

constexpr Choice kLightTest{"Cycle lamp banks", Act::CycleStageWeather, kLightBankCycle};
constexpr std::array kMonitorActions{kLightTest,
                                     Choice{"Visit observatory", Act::EnterSubRoom, kRoomDarkLab}};
constexpr std::array kGateActions{
    Choice{"Preview retail areas", Act::EnterSubRoom, kRoomRetailPreview}};
constexpr Choice kRevenge{"Balio & Sunder: Reverse Story", Act::StartDummy, 0};
constexpr std::array kArenaActions{
    kRevenge, Choice{"Enter story coliseum", Act::EnterSubRoom, kRoomCombatLab},
    Choice{"Enter superboss sanctum", Act::EnterSubRoom, kRoomSpellVfxLab}};
constexpr std::array kVaultActions{Choice{"Visit armory", Act::EnterSubRoom, kRoomPartyArmoryLab}};
constexpr std::array kGeneActions{Choice{"Visit dragon dojo", Act::EnterSubRoom, kRoomDojo}};
constexpr std::array kMusicActions{
    Choice{"Visit audio studio", Act::EnterSubRoom, kRoomAudioReverbLab},
    Choice{"Next track", Act::CycleBgm, 1}, Choice{"Stop music", Act::StopBgm, 0}};
constexpr std::array kCalibrationActions{
    kLightTest, Choice{"Toggle chrysm pulse", Act::CycleStageWeather, kChrysmPulse},
    Choice{"Visit weather stage", Act::EnterSubRoom, kRoomRenderCameraLab}};

constexpr auto kPlazaStations = std::to_array<StationSpec>({
    {"control", 50, 36, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
     "Stress/Benchmark Console", "Check diagnostics under the reactor lights.", kColorControlAccent,
     kMonitorActions},
    {"world", 50, 20, 1, static_cast<int>(runtime::DevRoomTab::Areas), "Area Warp Gate",
     "Choose a destination from the area catalog.", kColorWorldAccent, kGateActions},
    {"bestiary", 75, 40, 2, static_cast<int>(runtime::DevRoomTab::Bosses), "Boss & Dummy Arena",
     "Fight a boss or spar with Balio and Sunder.", kColorCombatAccent, kArenaActions},
    {"inventory", 25, 40, 3, static_cast<int>(runtime::DevRoomTab::Items), "Item & Shop Vault",
     "Items, equipment, and shop stocks.", kColorArmoryAccent, kVaultActions},
    {"training", 50, 61, 4, static_cast<int>(runtime::DevRoomTab::Party),
     "Character & Dragon Chamber", "Party, abilities, master lessons and genes.",
     kColorTrainingAccent, kGeneActions},
    {"visual_lab", 25, 20, 4, static_cast<int>(runtime::DevRoomTab::Abilities),
     "Lighting/VFX Calibration Bay", "Compare lamp banks, pulses and abilities.",
     kColorVisualAccent, kCalibrationActions},
    {"audio_lab", 75, 20, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics), "Audio Lab",
     "Audition music and sound effects.", kColorAudioAccent, kMusicActions},
    {"scenario_lab", 75, 61, 0, static_cast<int>(runtime::DevRoomTab::Flags), "Scenario Lab",
     "Scenario steps, chests, search spots, and flags.", kColorScenarioAccent},
    {"mod_wing", 25, 61, 1, static_cast<int>(runtime::DevRoomTab::Extensions), "Modder Wing",
     "Luau and native extension rows and stations.", kColorModderAccent},
});

static_assert(kPlazaStations.size() == kBuiltInWingCount);
static_assert(
    std::ranges::all_of(kPlazaStations, [](const auto& station)
                        { return station.shortcuts.size() < runtime::kDevRoomMaxNpcChoices; }));

constexpr std::array<DoorwaySpec, kBuiltInContentRoomCount> kGrandHallDoorwaysData = {{
    {kRoomSpriteGallery,
     0,
     {44, 40},
     {46, 40},
     kFacingEast,
     "Sprite Gallery",
     kColorControlBlue,
     false},
    {kRoomRetailPreview,
     1,
     {50, 15},
     {50, 17},
     kFacingSouth,
     "Retail Area Preview",
     kColorWorldEmerald,
     true},
    {kRoomCombatLab,
     2,
     {82, 40},
     {80, 40},
     kFacingWest,
     "Story Boss Coliseum",
     kColorCombatRed,
     false},
    {kRoomPartyArmoryLab,
     3,
     {18, 40},
     {20, 40},
     kFacingEast,
     "Armory & Shops",
     kColorArmoryAmber,
     false},
    {kRoomSpellVfxLab,
     4,
     {50, 66},
     {50, 64},
     kFacingNorth,
     "Superboss Sanctum",
     kColorTrainingGreen,
     false},
    {kRoomRenderCameraLab,
     5,
     {25, 15},
     {25, 17},
     kFacingSouth,
     "Visual & Weather Stage",
     kColorVisualViolet,
     false},
    {kRoomAudioReverbLab,
     6,
     {75, 15},
     {75, 17},
     kFacingSouth,
     "Audio & Reverb Studio",
     kColorAudioTeal,
     false},
    {kRoomLocalizationUILab,
     7,
     {75, 66},
     {75, 64},
     kFacingNorth,
     "Localization & UI Lab",
     kColorScenarioOchre,
     false},
    {kRoomModderSandbox,
     8,
     {17, 61},
     {19, 61},
     kFacingEast,
     "Modder Sandbox",
     kColorModderCyan,
     false},
    {kRoomEnemyMenagerie,
     2,
     {82, 45},
     {80, 45},
     kFacingWest,
     "Enemy Menagerie",
     kColorMenagerieMagenta,
     false},
    {kRoomDojo,
     4,
     {55, 66},
     {55, 64},
     kFacingNorth,
     "Master & Dragon Gene Dojo",
     kColorTrainingAccent,
     false},
    {kRoomDarkLab, 5, {30, 15}, {30, 17}, kFacingSouth, "Dark Lab", kColorAudioAccent, false},
}};

constexpr std::array<GridPoint, 8> kModderPedestalSlotsData = {{
    {19, 57},
    {23, 57},
    {27, 57},
    {31, 57},
    {19, 65},
    {23, 65},
    {27, 65},
    {31, 65},
}};

constexpr std::array<GridPoint, 8> kSubRoomCustomSlotsData = {{
    {36, 44},
    {44, 44},
    {56, 44},
    {64, 44},
    {36, 28},
    {44, 28},
    {56, 28},
    {64, 28},
}};

constexpr std::array<RoomSpec, kBuiltInContentRoomCount> kContentRoomsData = {{
    {kRoomCombatLab,
     "combat",
     "Story Boss Coliseum",
     "McNeil spirits and story duels",
     2,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     kColorCombatRed,
     kSwatchCombat,
     false,
     {{
         {"combat_bosses", 38, 32, 2, static_cast<int>(runtime::DevRoomTab::Bosses),
          "Boss Encounters", "Talk to challengers to spar in-arena", kColorCombatAccent},
         {"combat_enemies", 50, 32, 2, static_cast<int>(runtime::DevRoomTab::Enemies),
          "Enemy Catalog", "Inspect stats, drops, and formations", kColorCombatAccent},
         {"combat_live", 62, 32, 0, static_cast<int>(runtime::DevRoomTab::Battle),
          "Battle Controls", "Toggle battle reveal, HP, and party state", kColorCombatRed},
         {},
     }},
     3},
    {kRoomSpellVfxLab,
     "vfx",
     "Endgame & Superboss Sanctum",
     "Huge Slug, Shroom and the final trials",
     4,
     4,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     kColorTrainingGreen,
     kSwatchTraining,
     false,
     {{
         {"vfx_abilities", 38, 32, 4, static_cast<int>(runtime::DevRoomTab::Abilities),
          "Spells & Skills", "Browse, learn, and equip abilities and breaths",
          kColorTrainingAccent},
         {"vfx_masters", 50, 32, 4, static_cast<int>(runtime::DevRoomTab::Masters),
          "Masters & Lessons", "Assign masters and grant skill lessons", kColorTrainingAccent},
         {"vfx_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "VFX Diagnostics", "Radiance Cascades, lighting & camera shake", kColorTrainingGreen},
         {},
     }},
     3},
    {kRoomPartyArmoryLab,
     "armory",
     "Armory & Shops",
     "Gear, shop stock and party setups",
     3,
     3,
     static_cast<int>(runtime::DevRoomTab::Items),
     kColorArmoryAmber,
     kSwatchArmory,
     false,
     {{
         {"armory_party", 38, 32, 4, static_cast<int>(runtime::DevRoomTab::Party), "Party & Genes",
          "Swap party, edit levels, unlock dragon genes", kColorArmoryAccent},
         {"armory_items", 50, 32, 3, static_cast<int>(runtime::DevRoomTab::Items), "Items & Gear",
          "Grant or clear items, weapons, and armor", kColorArmoryAccent},
         {"armory_shops", 62, 32, 3, static_cast<int>(runtime::DevRoomTab::Shops), "Shop Stocks",
          "Inspect shop inventories and copy to bag", kColorArmoryAmber},
         {},
     }},
     3},
    {kRoomSpriteGallery,
     "sprites",
     "Sprite & Animation Gallery",
     "Characters, poses and palettes",
     0,
     0,
     static_cast<int>(runtime::DevRoomTab::Sprites),
     kColorControlBlue,
     kSwatchControl,
     false,
     {{
         {"gallery_sprites", 38, 32, 0, static_cast<int>(runtime::DevRoomTab::Sprites),
          "Sprite Inspector", "Cycle sheet page, row, CLUT, mirror & facing", kColorControlAccent},
         {"gallery_actors", 50, 32, 0, static_cast<int>(runtime::DevRoomTab::Actors),
          "Actors & NPCs", "Inspect, hide, summon, and interact with actors", kColorControlAccent},
         {"gallery_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "HFR & PBR Info", "Motion smoothing and material diagnostics", kColorControlBlue},
         {},
     }},
     3},
    {kRoomRenderCameraLab,
     "render",
     "Visual & Weather Stage",
     "Light, weather and camera tests",
     5,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     kColorVisualViolet,
     kSwatchVisual,
     false,
     {{
         {"render_camera", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Camera & Display", "Inspect camera coordinates, angle & aspect", kColorVisualAccent},
         {"render_flags", 50, 32, 0, static_cast<int>(runtime::DevRoomTab::Flags),
          "World Occluders", "Toggle scene state and visual flags", kColorVisualAccent},
         {"render_sprites", 62, 32, 0, static_cast<int>(runtime::DevRoomTab::Sprites),
          "Sprite Shading", "Compare sheets, palettes & scalers", kColorVisualViolet},
         {},
     }},
     3},
    {kRoomAudioReverbLab,
     "audio",
     "Audio & Reverb Studio",
     "Music, sound effects and reverb",
     6,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     kColorAudioTeal,
     kSwatchAudio,
     false,
     {{
         {"audio_bgm", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "BGM & SFX Deck", "Play, step, and stop BGM tracks live", kColorAudioAccent},
         {"audio_assets", 50, 32, 1, static_cast<int>(runtime::DevRoomTab::Assets),
          "Audio Archives", "Browse scanned disc area archives", kColorAudioAccent},
         {"audio_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Reverb Console", "Hardware vs StudioHd diagnostics", kColorAudioTeal},
         {},
     }},
     3},
    {kRoomLocalizationUILab,
     "ui",
     "Localization & UI Lab",
     "Dialog, fonts and interface themes",
     7,
     0,
     static_cast<int>(runtime::DevRoomTab::Flags),
     kColorScenarioOchre,
     kSwatchScenario,
     false,
     {{
         {"ui_flags", 38, 32, 0, static_cast<int>(runtime::DevRoomTab::Flags), "Text & Flags",
          "Inspect scenario text and puzzle flags", kColorScenarioAccent},
         {"ui_diag", 50, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics), "Font & Skins",
          "Verify UI font, HUD scaling & locale reload", kColorScenarioAccent},
         {"ui_assets", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Assets), "Locale Assets",
          "Review area data and text resources", kColorScenarioOchre},
         {},
     }},
     3},
    {kRoomModderSandbox,
     "mods",
     "Modder Sandbox",
     "Custom rooms and mod stations",
     8,
     1,
     static_cast<int>(runtime::DevRoomTab::Extensions),
     kColorModderCyan,
     kSwatchModder,
     false,
     {{
         {"mods_registry", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Extensions),
          "Extensions List", "Inspect registered mod rows & custom rooms", kColorModderAccent},
         {"mods_diag", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Sandbox State", "Inspect FSM phase, room ID & runtime info", kColorModderCyan},
         {},
         {},
     }},
     2},
    {kRoomRetailPreview,
     "retail",
     "Retail Area Preview",
     "Visit any of the 200 field maps",
     1,
     1,
     static_cast<int>(runtime::DevRoomTab::Areas),
     kColorWorldEmerald,
     kSwatchWorld,
     true,
     {{
         {"retail_areas", 38, 32, 1, static_cast<int>(runtime::DevRoomTab::Areas),
          "Retail Area Warp", "Warp to any of 200 areas (keeps return bookmark)",
          kColorWorldAccent},
         {"retail_battles", 50, 32, 1, static_cast<int>(runtime::DevRoomTab::Battles),
          "Local Formations", "Launch current area encounter formations", kColorWorldAccent},
         {"retail_assets", 62, 32, 1, static_cast<int>(runtime::DevRoomTab::Assets),
          "Area Archives", "Browse disc EMI archives and jump in", kColorWorldEmerald},
         {},
     }},
     3},
    {kRoomEnemyMenagerie,
     "menagerie",
     "Enemy Menagerie",
     "Goos, Gonghead, Ripper and rare groups",
     2,
     2,
     static_cast<int>(runtime::DevRoomTab::Enemies),
     kColorMenagerieMagenta,
     kSwatchMenagerie,
     false,
     {{
         {"menagerie_wilds", 38, 32, 2, static_cast<int>(runtime::DevRoomTab::Enemies),
          "Wild Formations", "Talk to handlers to spar area formations in-arena",
          kColorMenagerieAccent},
         {"menagerie_rare", 62, 32, 2, static_cast<int>(runtime::DevRoomTab::Battles),
          "Rare Encounters", "Test late-game and rare mob formations", kColorMenagerieMagenta},
         {},
         {},
     }},
     2},
    {kRoomDojo,
     "dojo",
     "Master & Dragon Gene Dojo",
     "Masters, skills and dragon forms",
     4,
     4,
     static_cast<int>(runtime::DevRoomTab::Masters),
     kColorTrainingGreen,
     kSwatchTraining,
     false,
     {{
         {"dojo_masters", 38, 32, 4, static_cast<int>(runtime::DevRoomTab::Masters), "Masters",
          "Choose a master and study lessons", kColorTrainingAccent},
         {"dojo_abilities", 50, 32, 4, static_cast<int>(runtime::DevRoomTab::Abilities),
          "Abilities", "Teach skills to the party", kColorTrainingAccent},
         {"dojo_genes", 62, 32, 4, static_cast<int>(runtime::DevRoomTab::Party), "Dragon Genes",
          "Inspect genes and party builds", kColorTrainingAccent},
     }},
     3},
    {kRoomDarkLab,
     "dark_lab",
     "Dark Lab",
     "Chrysm Observatory and twin-reactor catwalk",
     5,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     kColorAudioAccent,
     kSwatchVisual,
     false,
     {{
         {"dark_sprites", 38, 39, 0, static_cast<int>(runtime::DevRoomTab::Sprites), "Sprite Bench",
          "Inspect sprite colors against steel.", kColorVisualAccent},
         {"dark_camera", 50, 31, 1, static_cast<int>(runtime::DevRoomTab::Diagnostics),
          "Camera Console", "Check the camera position and angle.", kColorAudioAccent},
         {"dark_assets", 62, 39, 1, static_cast<int>(runtime::DevRoomTab::Assets), "Asset Console",
          "Browse the files on your disc.", kColorControlAccent},
     }},
     3},
}};

constexpr DevRoomNpcSpec Exhibit(const char* name, int room, GridPoint pos, int slot, int challenge,
                                 std::uint8_t idle = 0)
{
    const bool boss = room != kRoomEnemyMenagerie;
    return {name,
            name,
            boss ? "Boss Arena" : "Bestiary",
            "Inspect this opponent or challenge it here.",
            room,
            pos.x,
            pos.y,
            0,
            idle,
            2,
            static_cast<int>(runtime::DevRoomTab::Enemies),
            {{{"Inspect stats", Act::InspectStats, 0},
              {"Inspect drops", Act::InspectDrops, 0},
              {"Inspect resistances", Act::InspectResistances, 0},
              {boss ? "Challenge boss" : "Battle formation",
               boss ? Act::FightBoss : Act::FightAreaFormation, challenge}}},
            4,
            slot};
}

constexpr auto kSanctuaryRoster = std::to_array<DevRoomNpcSpec>({
    // Grand Hall (Sanctuary Plaza)
    {"bunyan",
     "Sanctuary Guide",
     "Sanctuary Host",
     "Welcome to the Dark Chrysm Lab. Read the lit terminals to find your station.",
     kGrandHallID,
     45,
     36,
     282,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{
         {"Safe Return to Game", Act::SafeReturn, 0},
         {"Restore Original Party", Act::RestorePartySnapshot, 0},
         {"Full Heal Party", Act::FullHeal, 0},
         {"Enter World Gate", Act::EnterWorldGate, 0},
     }},
     4},
    {"momo",
     "Quartermaster",
     "Supplies & Support",
     "Need supplies for testing? I can patch up your party or fill your bag in a snap!",
     kGrandHallID,
     55,
     36,
     270,
     0U,
     3,
     static_cast<int>(runtime::DevRoomTab::Items),
     {{
         {"Full Heal + Refill AP", Act::FullHeal, 0},
         {"Quick Test Kit", Act::QuickTestKit, 0},
         {"Grant Max Zenny", Act::MaxZenny, 0},
         {"Unlock All Dragon Genes", Act::UnlockGenes, 0},
     }},
     4},
    {"garr",
     "Dummy Arena",
     "Balio & Sunder",
     "You can't lose. Escape or F10 to return.",
     kGrandHallID,
     kDummyArena.x,
     kDummyArena.y,
     201U,
     0U,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         kRevenge,
         {"Enter Story Boss Coliseum", Act::EnterBossColiseum, 0},
         {"Enter Superboss Sanctum", Act::EnterSubRoom, kRoomSpellVfxLab},
         {"Enter Enemy Menagerie", Act::EnterSubRoom, kRoomEnemyMenagerie},
     }},
     4,
     -1,
     7},

    // Room 1: Story Boss Coliseum (kRoomCombatLab)
    {"early_boss_challenger",
     "Early Boss Challenger",
     "Act 1 Bosses",
     "Choose a duel or visit the four spirits through the side doors.",
     kRoomCombatLab,
     46,
     36,
     201,
     1,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Gary & Mogu (#1)", Act::FightBoss, 1},
         {"Nue (Cave) (#3)", Act::FightBoss, 3},
         {"Amalgam (#12)", Act::FightBoss, 12},
         {"Balio & Sunder (#13)", Act::FightBoss, 13},
     }},
     4,
     -1,
     7},
    {"mid_boss_challenger",
     "Mid-Game Challenger",
     "Act 2 Bosses",
     "Test mid-game bosses directly on this Coliseum floor.",
     kRoomCombatLab,
     46,
     42,
     202,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Balio & Sunder Rescue (#16)", Act::FightBoss, 16},
         {"Mutant (#17)", Act::FightBoss, 17},
         {"Mikba (#34)", Act::FightBoss, 34},
         {"Contest Garr (#22)", Act::FightBoss, 22},
     }},
     4,
     -1,
     7},
    {"tower_sea_challenger",
     "Tower & Sea Challenger",
     "Angel Tower & Sea",
     "Face Angel Tower and high-seas bosses right in-arena.",
     kRoomCombatLab,
     54,
     42,
     66,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Garr Angel Tower (#31)", Act::FightBoss, 31},
         {"Dolphin (#29)", Act::FightBoss, 29},
         {"Gisshan (#30)", Act::FightBoss, 30},
         {"Dragon Zombie (#32)", Act::FightBoss, 32},
     }},
     4},
    {"arena_nurse",
     "Arena Nurse",
     "Recovery & Support",
     "Need a quick recovery between bouts?",
     kRoomCombatLab,
     54,
     36,
     219,
     0,
     0,
     static_cast<int>(runtime::DevRoomTab::Battle),
     {{
         {"Full Heal Party", Act::FullHeal, 0},
         {"Refill AP", Act::RefillAp, 0},
         {"Restore Original Party", Act::RestorePartySnapshot, 0},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
     }},
     4},

    // Room 2: Endgame & Superboss Sanctum (kRoomSpellVfxLab)
    {"guardian_challenger",
     "Book of Guardians",
     "Guardians & Elders",
     "Challenge the guardians of Angel Tower and Urkan.",
     kRoomSpellVfxLab,
     46,
     36,
     0,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Weretiger (#33)", Act::FightBoss, 33},
         {"Gaist (#35)", Act::FightBoss, 35},
         {"Angler (#36)", Act::FightBoss, 36},
         {"Elder (#37)", Act::FightBoss, 37},
     }},
     4},
    {"beast_boss_challenger",
     "Book of Beasts",
     "Superbosses",
     "Hunt the giants of the laboratory and the desert.",
     kRoomSpellVfxLab,
     46,
     42,
     0,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Ammonite (#38)", Act::FightBoss, 38},
         {"Manmo (#49)", Act::FightBoss, 49},
         {"Chimera (#50)", Act::FightBoss, 50},
         {"Huge Slug (#53)", Act::FightBoss, 53},
     }},
     4},
    {"final_boss_challenger",
     "Final Record",
     "Myria Station",
     "Revisit Arwan, Dragon Lord, or Myria.",
     kRoomSpellVfxLab,
     54,
     42,
     0,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Bosses),
     {{
         {"Arwan (#51)", Act::FightBoss, 51},
         {"Dragon Lord (#52)", Act::FightBoss, 52},
         {"Myria (#55)", Act::FightBoss, 55},
         {"Full Heal Party", Act::FullHeal, 0},
     }},
     4},
    {"dragon_trialmaster",
     "Dragon Trialmaster",
     "Tiers & Loadouts",
     "Tune Dragon Tier scaling or equip endgame builds before sparring.",
     kRoomSpellVfxLab,
     54,
     36,
     723,
     1,
     4,
     static_cast<int>(runtime::DevRoomTab::Party),
     {{
         {"Cycle Dragon Tier (+1)", Act::CycleDragonTier, 1},
         {"Unlock All Dragon Genes", Act::UnlockGenes, 0},
         {"Endgame Heroes Lv 50", Act::ApplyLoadout, 2},
         {"Kaiser Master Lv 99", Act::ApplyLoadout, 3},
     }},
     4,
     -1,
     7},

    // Room 10: Enemy Menagerie (kRoomEnemyMenagerie)
    {"early_wilds_handler",
     "Early Wilds Handler",
     "Act 1 Formations",
     "Launch early-game wild enemy formations right here in-arena.",
     kRoomEnemyMenagerie,
     46,
     36,
     2,
     1,
     2,
     static_cast<int>(runtime::DevRoomTab::Enemies),
     {{
         {"Cedar Woods Formation", Act::FightAreaFormation, EncodeAreaFormationParam(9, 0)},
         {"Mt. Glaus Formation", Act::FightAreaFormation, EncodeAreaFormationParam(23, 0)},
         {"Yraall Road Formation", Act::FightAreaFormation, EncodeAreaFormationParam(18, 0)},
         {"Yraall Battlefield", Act::FightAreaFormation, EncodeAreaFormationParam(20, 0)},
     }},
     4,
     -1,
     2},
    {"mid_game_handler",
     "Wyndia Field Guide",
     "Act 2 Formations",
     "Meet creatures from Wyndia, Rhapala, Urkan and Angel Tower.",
     kRoomEnemyMenagerie,
     46,
     42,
     0,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Enemies),
     {{
         {"Wyndia Central Formation", Act::FightAreaFormation, EncodeAreaFormationParam(63, 0)},
         {"Rhapala Battlefield", Act::FightAreaFormation, EncodeAreaFormationParam(72, 0)},
         {"Urkan Battlefield", Act::FightAreaFormation, EncodeAreaFormationParam(73, 0)},
         {"Angel Tower Formation", Act::FightAreaFormation, EncodeAreaFormationParam(84, 0)},
     }},
     4},
    {"late_game_handler",
     "Desert Field Guide",
     "Act 3 Formations",
     "Visit the Kombinat, Desert and Caer Xhan formations.",
     kRoomEnemyMenagerie,
     54,
     42,
     0,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Enemies),
     {{
         {"Kombinat Formation", Act::FightAreaFormation, EncodeAreaFormationParam(151, 0)},
         {"Desert Battlefield", Act::FightAreaFormation, EncodeAreaFormationParam(125, 0)},
         {"Caer Xhan Lift", Act::FightAreaFormation, EncodeAreaFormationParam(148, 0)},
         {"Steel Grave Formation", Act::FightAreaFormation, EncodeAreaFormationParam(127, 0)},
     }},
     4},
    {"rare_mob_handler",
     "Rare Field Guide",
     "Rare Formations",
     "Fight rare creatures from the Container Yard, Myria Station and the factory.",
     kRoomEnemyMenagerie,
     54,
     36,
     0,
     0,
     2,
     static_cast<int>(runtime::DevRoomTab::Enemies),
     {{
         {"Container Yard Rare", Act::FightAreaFormation, EncodeAreaFormationParam(146, 1)},
         {"Myria Station Hall", Act::FightAreaFormation, EncodeAreaFormationParam(168, 1)},
         {"Hidden Factory Rare", Act::FightAreaFormation, EncodeAreaFormationParam(118, 1)},
         {"Myria Plant Room", Act::FightAreaFormation, EncodeAreaFormationParam(171, 1)},
     }},
     4},

    // Room 3: Armory & Shops (kRoomPartyArmoryLab)
    {"recruiter_rei",
     "Recruiter",
     "Test Loadouts",
     "Swap in a test squad anytime. Your original save party stays safely backed up!",
     kRoomPartyArmoryLab,
     42,
     38,
     202U,
     0U,
     4,
     static_cast<int>(runtime::DevRoomTab::Party),
     {{
         {"Endgame Heroes Lv 50", Act::ApplyLoadout, 2},
         {"Kaiser Master Lv 99", Act::ApplyLoadout, 3},
         {"Restore Original Party", Act::RestorePartySnapshot, 0},
         {"Full Heal Party", Act::FullHeal, 0},
     }},
     4,
     -1,
     7},
    {"armorer",
     "Armorer",
     "Gear & Supplies",
     "Stock up on every item, weapon, and piece of armor right from this counter.",
     kRoomPartyArmoryLab,
     50,
     38,
     58U,
     0U,
     3,
     static_cast<int>(runtime::DevRoomTab::Items),
     {{
         {"Grant All Items & Gear", Act::GrantAllItems, 0},
         {"Grant Max Zenny", Act::MaxZenny, 0},
         {"Quick Test Kit", Act::QuickTestKit, 0},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
     }},
     4,
     -1,
     7},
    {"master_tutor",
     "Master Tutor",
     "Skills & Genes",
     "Unlock Dragon Genes, refill AP, or equip the Status & Buff Lab kit.",
     kRoomPartyArmoryLab,
     58,
     38,
     269,
     0U,
     4,
     static_cast<int>(runtime::DevRoomTab::Masters),
     {{
         {"Unlock All Dragon Genes", Act::UnlockGenes, 0},
         {"Refill Party AP", Act::RefillAp, 0},
         {"Status & Buff Lab Kit", Act::ApplyLoadout, 5},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
     }},
     4},

    // Rooms 4..9: Specialized Labs
    {"stage_director_sprites",
     "Stage Director",
     "Sprites & Visuals",
     "Inspect character sheets, animation rows, palettes, and camera framing here.",
     kRoomSpriteGallery,
     50,
     38,
     345,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Sprites),
     {{
         {"Open Sprite Inspector", Act::OpenWorkbench, 0},
         {"Enter Visual & Weather Stage", Act::EnterSubRoom, kRoomRenderCameraLab},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
         {"Safe Return to Game", Act::SafeReturn, 0},
     }},
     4},
    {"stage_director_render",
     "Stage Director",
     "Camera & Visuals",
     "Compare lighting, camera angles, widescreen framing, and scene diagnostics.",
     kRoomRenderCameraLab,
     50,
     38,
     326U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{
         {"Open Display Diagnostics", Act::OpenWorkbench, 0},
         {"Change weather", Act::CycleStageWeather, kWeatherCycle},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
         {"Enter Audio Studio", Act::EnterSubRoom, kRoomAudioReverbLab},
     }},
     4},
    {"sound_engineer",
     "Sound Engineer",
     "BGM & SFX Jukebox",
     "Cycle background music tracks live or silence playback here.",
     kRoomAudioReverbLab,
     50,
     38,
     278U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{
         {"Next BGM Track", Act::CycleBgm, 1},
         {"Stop BGM", Act::StopBgm, 0},
         {"Open Audio Deck", Act::OpenWorkbench, 0},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
     }},
     4,
     -1,
     1},
    {"scribe",
     "Scribe",
     "Localization & Flags",
     "Verify localized strings, Unicode pixel fonts, Dragon Tier, and scenario flags.",
     kRoomLocalizationUILab,
     50,
     38,
     282U,
     0U,
     0,
     static_cast<int>(runtime::DevRoomTab::Flags),
     {{
         {"Open Flags & Text", Act::OpenWorkbench, 0},
         {"Cycle Dragon Tier (+1)", Act::CycleDragonTier, 1},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
         {"Safe Return to Game", Act::SafeReturn, 0},
     }},
     4},
    {"cartographer",
     "Cartographer",
     "Safe Retail Warp",
     "Warp to any retail area while keeping your original return bookmark safely stored.",
     kRoomRetailPreview,
     50,
     38,
     725U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Areas),
     {{
         {"Open Area Explorer", Act::OpenWorkbench, 0},
         {"Enter Story Boss Coliseum", Act::EnterBossColiseum, 0},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
         {"Safe Return to Game", Act::SafeReturn, 0},
     }},
     4,
     -1,
     7},
    {"mod_steward",
     "Mod Steward",
     "Custom Rooms & Mods",
     "Inspect registered mod extensions, custom stations, and sandbox rooms here.",
     kRoomModderSandbox,
     50,
     38,
     204U,
     0U,
     1,
     static_cast<int>(runtime::DevRoomTab::Extensions),
     {{
         {"Open Extensions List", Act::OpenWorkbench, 0},
         {"Enter Enemy Menagerie", Act::EnterSubRoom, kRoomEnemyMenagerie},
         {"Return to Plaza", Act::ReturnToPlaza, 0},
         {"Safe Return to Game", Act::SafeReturn, 0},
     }},
     4,
     -1,
     7},
    {"dojo_teacher",
     "Dragon Master",
     "Training",
     "Choose a master or practice with a complete set of genes.",
     kRoomDojo,
     50,
     40,
     326,
     0,
     4,
     static_cast<int>(runtime::DevRoomTab::Masters),
     {{{"Masters and lessons", Act::OpenWorkbench, 0},
       {"Unlock Dragon Genes", Act::UnlockGenes, 0},
       {"Restore AP", Act::RefillAp, 0},
       {"Enter Superboss Sanctum", Act::EnterSubRoom, kRoomSpellVfxLab}}},
     4},
    Exhibit("Eye Goo", kRoomEnemyMenagerie, {37, 39}, 3, EncodeAreaFormationParam(9, 0)),
    Exhibit("Mage Goo", kRoomEnemyMenagerie, {37, 50}, 4, EncodeAreaFormationParam(9, 1)),
    Exhibit("Gonghead", kRoomEnemyMenagerie, {63, 39}, 1, EncodeAreaFormationParam(9, 3)),
    Exhibit("Ripper", kRoomEnemyMenagerie, {63, 50}, 0, EncodeAreaFormationParam(9, 4)),
    Exhibit("Torast", kRoomCombatLab, {37, 39}, 2, 8),
    Exhibit("Kassen", kRoomCombatLab, {37, 50}, 3, 9),
    Exhibit("Galtel", kRoomCombatLab, {63, 39}, 4, 10),
    Exhibit("Doksen", kRoomCombatLab, {63, 50}, 5, 11),
    Exhibit("Huge Slug", kRoomSpellVfxLab, {37, 41}, 4, 53, 1),
    Exhibit("Shroom", kRoomSpellVfxLab, {63, 41}, 5, 54),
    {"lab_technician",
     "Lab Technician",
     "Lighting",
     "Compare the amber pools with the cyan pylons. Turn the camera on the bridge.",
     kRoomDarkLab,
     50,
     41,
     282,
     0,
     1,
     static_cast<int>(runtime::DevRoomTab::Diagnostics),
     {{{"Check the camera", Act::OpenWorkbench, 0},
       {"Visit the Visual & Weather Stage", Act::EnterSubRoom, kRoomRenderCameraLab},
       {"Visit the Sprite Gallery", Act::EnterSubRoom, kRoomSpriteGallery},
       {"Return to Plaza", Act::ReturnToPlaza, 0}}},
     4},
});

constexpr std::array<DevRoomTestLoadoutSpec, 6> kTestLoadoutsData = {{
    {"Early Story Trio Lv 15", 15, 160, 80, false, false},
    {"Mid-Game Squad Lv 35", 35, 360, 160, true, false},
    {"Endgame Heroes Lv 50", 50, 560, 260, true, false},
    {"Kaiser Master Lv 99", 99, 999, 500, true, false},
    {"Unlocked Legend Lv 255", 255, 999, 999, true, false},
    {"Status & Buff Lab", 50, 600, 400, true, true},
}};

} // namespace

// ---- Static table accessors --------------------------------------------------

std::span<const RoomRect> Rooms() noexcept
{
    return kRoomsData;
}

std::span<const RoomRect> OuterSouthCorridors() noexcept
{
    return kOuterSouthCorridorsData;
}

std::span<const StationSpec> BuiltInStations() noexcept
{
    return kPlazaStations;
}

std::span<const DoorwaySpec> GrandHallDoorways() noexcept
{
    return kGrandHallDoorwaysData;
}

std::span<const GridPoint> ModderPedestalSlots() noexcept
{
    return kModderPedestalSlotsData;
}

std::span<const GridPoint> SubRoomCustomSlots() noexcept
{
    return kSubRoomCustomSlotsData;
}

std::span<const RoomSpec> ContentRooms() noexcept
{
    return kContentRoomsData;
}

std::span<const DevRoomNpcSpec> SanctuaryNpcs() noexcept
{
    return kSanctuaryRoster;
}

std::span<const DevRoomTestLoadoutSpec> TestLoadouts() noexcept
{
    return kTestLoadoutsData;
}

// ---- Geometry and catalog lookup helpers -------------------------------------

const RoomRect* RoomAt(int x, int y) noexcept
{
    for (const auto rooms : {Rooms(), OuterSouthCorridors()})
    {
        for (const auto& room : rooms)
        {
            if (InRect(x, y, room.x0, room.y0, room.x1, room.y1))
            {
                return &room;
            }
        }
    }
    return nullptr;
}

const RoomSpec* FindRoomSpec(int room_id) noexcept
{
    static_assert(
        []
        {
            int id = 1;
            for (const auto& room : kContentRoomsData)
            {
                if (room.id != id++ || room.station_count < 0 ||
                    room.station_count > kMaxRoomStations)
                {
                    return false;
                }
            }
            return true;
        }());
    return room_id > kGrandHallID && room_id <= kBuiltInContentRoomCount
               ? &kContentRoomsData[static_cast<std::size_t>(room_id - 1)]
               : nullptr;
}

const DoorwaySpec* FindDoorwayForWing(int wing_index) noexcept
{
    for (const DoorwaySpec& doorway : kGrandHallDoorwaysData)
    {
        if (doorway.home_wing == wing_index)
        {
            return &doorway;
        }
    }
    return nullptr;
}

const DoorwaySpec* FindDoorwayForRoom(int room_id) noexcept
{
    for (const DoorwaySpec& doorway : kGrandHallDoorwaysData)
    {
        if (doorway.target_room_id == room_id)
        {
            return &doorway;
        }
    }
    return nullptr;
}

const DoorwaySpec* FindDoorwayAt(int x, int y) noexcept
{
    for (const DoorwaySpec& doorway : kGrandHallDoorwaysData)
    {
        if (DoorwayContains(doorway, x, y))
        {
            return &doorway;
        }
    }
    return nullptr;
}

GridPoint ResolveModderSlot(int auto_index) noexcept
{
    const std::size_t idx =
        static_cast<std::size_t>(auto_index < 0 ? 0 : auto_index) % kModderPedestalSlotsData.size();
    return kModderPedestalSlotsData[idx];
}

GridPoint ResolveSubRoomModderSlot(int auto_index) noexcept
{
    const std::size_t idx =
        static_cast<std::size_t>(auto_index < 0 ? 0 : auto_index) % kSubRoomCustomSlotsData.size();
    return kSubRoomCustomSlotsData[idx];
}

int BuiltInStationNear(int x, int y, int radius) noexcept
{
    for (std::size_t i = 0; i < kPlazaStations.size(); ++i)
    {
        const StationSpec& st = kPlazaStations[i];
        if (x >= st.x - radius && x <= st.x + radius && y >= st.y - radius && y <= st.y + radius)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const DevRoomNpcSpec* FindNpcSpec(int index) noexcept
{
    if (index < 0 || static_cast<std::size_t>(index) >= kSanctuaryRoster.size())
    {
        return nullptr;
    }
    return &kSanctuaryRoster[static_cast<std::size_t>(index)];
}

int FindNearbyNpc(int room_id, int px, int py, int radius) noexcept
{
    int best = -1;
    int best_dist = (2 * radius * radius) + 1;
    for (std::size_t i = 0; i < kSanctuaryRoster.size(); ++i)
    {
        const DevRoomNpcSpec& npc = kSanctuaryRoster[i];
        if (npc.room_id != room_id)
        {
            continue;
        }
        const int dx = px - npc.x;
        const int dy = py - npc.y;
        const int dist_sq = (dx * dx) + (dy * dy);
        if (dx >= -radius && dx <= radius && dy >= -radius && dy <= radius && dist_sq < best_dist)
        {
            best = static_cast<int>(i);
            best_dist = dist_sq;
        }
    }
    return best;
}

// Stations share the field confirm prompt with actors. The interaction index
// includes the room so a stale dialog cannot activate a different workbench.
int SanctuaryInteraction(int room_id, int x, int y, DevRoomNpcSpec& out) noexcept
{
    const int npc = FindNearbyNpc(room_id, x, y);
    if (const auto* spec = FindNpcSpec(npc))
    {
        out = *spec;
        return npc;
    }
    const auto* room = FindRoomSpec(room_id);
    if (!room && room_id != kGrandHallID)
    {
        return -1;
    }
    const auto stations = room ? room->Stations() : BuiltInStations();
    for (std::size_t i = 0; i < stations.size(); ++i)
    {
        const auto& st = stations[i];
        if (!StationPadContains(st, x, y))
        {
            continue;
        }
        out = {st.id,
               st.label,
               "Workbench",
               st.detail,
               room_id,
               st.x,
               st.y,
               0,
               0,
               st.workbench_room,
               st.default_tab,
               {{{"Open workbench", Act::OpenWorkbench, 0}}},
               1};
        for (const auto& shortcut : st.shortcuts)
        {
            out.choices[static_cast<std::size_t>(out.choice_count++)] = shortcut;
        }
        const int offset =
            room ? static_cast<int>(BuiltInStations().size()) + room_id * kMaxRoomStations : 0;
        return static_cast<int>(SanctuaryNpcs().size() + i) + offset;
    }
    return -1;
}

FieldLine ClearStageLine(FieldLine line, int count, FieldSample floor, FieldSample height) noexcept
{
    if (count < 2 || line.lead.x < 0)
    {
        return line;
    }
    const auto base = floor(line.lead.x, line.lead.y);
    if (!base)
    {
        return line;
    }
    // A tile center can be walkable even when a boot extends over a buttress.
    // Keep the entire row on this landing or retain the original narrow path.
    const auto fits = [&](GridPoint lead, GridPoint step)
    {
        // A wall or prop on flat ground is not a drop. Only displace a
        // valid party line for a ledge, then demand full clearance at its new position.
        const bool original = lead == line.lead && step == line.step;
        const auto neighbor = original ? height : floor;
        int z = *base;
        for (int i = 0; i < count; ++i)
        {
            const GridPoint p{lead.x + i * step.x, lead.y + i * step.y};
            const auto next = floor(p.x, p.y);
            if (!next || std::abs(*next - z) > kMaxFieldStep)
            {
                return false;
            }
            z = *next;
            for (const GridPoint side : kCardinalSteps)
            {
                const auto edge = neighbor(p.x + side.x, p.y + side.y);
                if (original ? (edge && z - *edge > kMaxFieldStep)
                             : (!edge || std::abs(*edge - z) > kMaxFieldStep))
                {
                    return false;
                }
            }
        }
        return true;
    };
    // Preserve the camera anchor where possible. One walkable step bounds
    // the correction even when a different room shares the same map.
    for (const GridPoint offset : {GridPoint{}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}})
    {
        const GridPoint lead{line.lead.x + offset.x, line.lead.y + offset.y};
        for (const GridPoint step : {line.step, {-line.step.x, -line.step.y}})
        {
            if (fits(lead, step))
            {
                return {lead, step};
            }
        }
    }
    return line;
}

GridPoint ClampToWalkableRoomCell(int room_id, int x, int y) noexcept
{
    if (room_id > kGrandHallID)
    {
        return {std::clamp(x, kSubRoomX0, kSubRoomX1 - 1),
                std::clamp(y, kSubRoomY0, kSubRoomY1 - 1)};
    }
    if (RoomAt(x, y) != nullptr)
    {
        return {x, y};
    }
    const auto is_walkable = [](int cx, int cy) noexcept { return RoomAt(cx, cy) != nullptr; };
    const auto is_exit = [](int, int) noexcept { return false; };
    return SearchSafeRing(std::clamp(x, 0, kMapWidth - 1), std::clamp(y, 0, kMapHeight - 1),
                          kMapWidth, kMapHeight, false, false, is_walkable, is_exit);
}

// ---- Explicit Dev Room state machine -----------------------------------------

bool Fsm::IsInDevRoom() const noexcept
{
    return phase == Phase::GrandHall || phase == Phase::SubRoom;
}

bool Fsm::CanTransitionTo(Phase target) const noexcept
{
    if (phase == target)
    {
        return false;
    }
    switch (phase)
    {
    case Phase::Inactive:
    case Phase::GrandHall:
    case Phase::SubRoom:
    case Phase::BattlePreview:
        return target == Phase::Transitioning;
    case Phase::Transitioning:
        return target != Phase::Transitioning;
    }
    return false;
}

bool Fsm::TransitionTo(Phase target) noexcept
{
    if (!CanTransitionTo(target))
    {
        return false;
    }
    if (target == Phase::Transitioning)
    {
        prev_phase = phase;
        phase = Phase::Transitioning;
        return true;
    }
    phase = target;
    next_phase = target;
    return true;
}

void Fsm::Reset() noexcept
{
    phase = Phase::Inactive;
    next_phase = Phase::Inactive;
    prev_phase = Phase::Inactive;
    ctx = {};
}

bool Fsm::BeginEnterGrandHall(int field_area, int fx, int fy, int fz, std::uint8_t facing) noexcept
{
    if (phase != Phase::Inactive || !TransitionTo(Phase::Transitioning))
    {
        return false;
    }
    next_phase = Phase::GrandHall;
    ctx.target_room_id = kGrandHallID;
    ctx.return_field_area = field_area;
    ctx.return_field_x = fx;
    ctx.return_field_y = fy;
    ctx.return_field_z = fz;
    ctx.return_field_facing = facing;
    ctx.return_pad_armed = false;
    return true;
}

bool Fsm::BeginEnterSubRoom(int room_id, int wing_index, GridPoint return_pos,
                            std::uint8_t return_facing) noexcept
{
    if (room_id <= kGrandHallID || (phase != Phase::GrandHall && phase != Phase::SubRoom) ||
        !TransitionTo(Phase::Transitioning))
    {
        return false;
    }
    next_phase = Phase::SubRoom;
    ctx.target_room_id = room_id;
    if (prev_phase == Phase::GrandHall)
    {
        ctx.return_wing = wing_index;
        ctx.return_position = return_pos;
        ctx.return_facing = return_facing;
    }
    ctx.return_pad_armed = false;
    return true;
}

bool Fsm::BeginReturnToHall() noexcept
{
    if (phase != Phase::SubRoom || !TransitionTo(Phase::Transitioning))
    {
        return false;
    }
    next_phase = Phase::GrandHall;
    ctx.target_room_id = kGrandHallID;
    ctx.return_pad_armed = false;
    return true;
}

bool Fsm::BeginBattlePreview(GridPoint current_pos, std::uint8_t facing) noexcept
{
    if (!IsInDevRoom() || !TransitionTo(Phase::Transitioning))
    {
        return false;
    }
    next_phase = Phase::BattlePreview;
    ctx.battle_return_room_id = ctx.active_room_id;
    ctx.battle_return_position = current_pos;
    ctx.battle_return_facing = facing;
    ctx.target_room_id = ctx.active_room_id;
    ctx.return_pad_armed = false;
    return true;
}

bool Fsm::BeginReturnFromBattle() noexcept
{
    if (phase != Phase::BattlePreview || !TransitionTo(Phase::Transitioning))
    {
        return false;
    }
    const bool to_sub_room = ctx.battle_return_room_id > kGrandHallID;
    next_phase = to_sub_room ? Phase::SubRoom : Phase::GrandHall;
    ctx.target_room_id = to_sub_room ? ctx.battle_return_room_id : kGrandHallID;
    ctx.return_pad_armed = false;
    return true;
}

bool Fsm::BeginExitToField() noexcept
{
    if ((phase != Phase::GrandHall && phase != Phase::SubRoom && phase != Phase::BattlePreview) ||
        !TransitionTo(Phase::Transitioning))
    {
        return false;
    }
    next_phase = Phase::Inactive;
    ctx.target_room_id = kGrandHallID;
    ctx.return_pad_armed = false;
    return true;
}

bool Fsm::CompleteTransition() noexcept
{
    if (phase != Phase::Transitioning || next_phase == Phase::Transitioning)
    {
        return false;
    }
    const Phase dest = next_phase;
    if (!TransitionTo(dest))
    {
        return false;
    }
    switch (dest)
    {
    case Phase::Inactive:
        ctx = {};
        break;
    case Phase::GrandHall:
        ctx.active_room_id = kGrandHallID;
        ctx.return_wing = -1;
        ctx.preview_area = -1;
        break;
    case Phase::SubRoom:
        ctx.active_room_id = ctx.target_room_id;
        break;
    case Phase::BattlePreview:
        break;
    case Phase::Transitioning:
        return false;
    }
    return true;
}

bool Fsm::RollbackPending(bool in_dev_area) noexcept
{
    if (phase != Phase::Transitioning)
    {
        if (!in_dev_area && phase != Phase::Inactive)
        {
            Reset();
            return true;
        }
        return false;
    }
    if (!in_dev_area || prev_phase == Phase::Inactive || prev_phase == Phase::Transitioning)
    {
        Reset();
        return true;
    }
    phase = prev_phase;
    next_phase = prev_phase;
    ctx.target_room_id = ctx.active_room_id;
    return true;
}

bool Fsm::InvariantsHold() const noexcept
{
    switch (phase)
    {
    case Phase::Inactive:
        return ctx.active_room_id == kGrandHallID && ctx.return_wing == -1;
    case Phase::GrandHall:
        return ctx.active_room_id == kGrandHallID && ctx.return_wing == -1;
    case Phase::SubRoom:
        return ctx.active_room_id > kGrandHallID;
    case Phase::BattlePreview:
        return ctx.battle_return_room_id >= kGrandHallID;
    case Phase::Transitioning:
        return next_phase != Phase::Transitioning && prev_phase != Phase::Transitioning;
    }
    return false;
}

bool DevRoomStateMachine::IsEntryAuthorized() const noexcept
{
    return menu_transition_armed || fsm.IsInDevRoom() || fsm.phase == Phase::BattlePreview ||
           fsm.phase == Phase::Transitioning || pending_kind == PendingActionKind::Return;
}

bool DevRoomStateMachine::RollbackPending(bool in_dev_area) noexcept
{
    const bool had_blockers = entry_blockers.captured;
    const bool was_transition = fsm.phase == Phase::Transitioning ||
                                pending_kind == PendingActionKind::Return ||
                                pending_kind == PendingActionKind::Warp || menu_transition_armed;
    pending_kind = PendingActionKind::None;
    menu_transition_armed = false;
    (void)fsm.RollbackPending(in_dev_area);
    return had_blockers || (was_transition && !in_dev_area);
}

bool DevRoomStateMachine::CanEnterAreaFromWorld(int area_id) const noexcept
{
    return area_id != kAreaID || menu_transition_armed;
}

DevRoomLifecyclePhase DevRoomStateMachine::LifecyclePhase() const noexcept
{
    switch (fsm.phase)
    {
    case Phase::Inactive:
        return enabled ? DevRoomLifecyclePhase::Idle : DevRoomLifecyclePhase::Disabled;
    case Phase::Transitioning:
        return fsm.next_phase == Phase::Inactive ? DevRoomLifecyclePhase::Returning
                                                 : DevRoomLifecyclePhase::Entering;
    case Phase::GrandHall:
        return DevRoomLifecyclePhase::GrandHall;
    case Phase::SubRoom:
        return DevRoomLifecyclePhase::SubRoom;
    case Phase::BattlePreview:
        return DevRoomLifecyclePhase::BattlePreview;
    }
    return DevRoomLifecyclePhase::Disabled;
}

bool DevRoomStateMachine::CanTransitionTo(DevRoomLifecyclePhase target) const noexcept
{
    const DevRoomLifecyclePhase current = LifecyclePhase();
    if (current == target)
    {
        return false;
    }
    switch (current)
    {
    case DevRoomLifecyclePhase::Disabled:
        return target == DevRoomLifecyclePhase::Idle;
    case DevRoomLifecyclePhase::Idle:
        return target == DevRoomLifecyclePhase::Disabled ||
               target == DevRoomLifecyclePhase::Entering;
    case DevRoomLifecyclePhase::Entering:
        return target == DevRoomLifecyclePhase::GrandHall ||
               target == DevRoomLifecyclePhase::SubRoom ||
               target == DevRoomLifecyclePhase::BattlePreview ||
               target == DevRoomLifecyclePhase::Idle;
    case DevRoomLifecyclePhase::GrandHall:
    case DevRoomLifecyclePhase::SubRoom:
    case DevRoomLifecyclePhase::BattlePreview:
        return target == DevRoomLifecyclePhase::Entering ||
               target == DevRoomLifecyclePhase::Returning;
    case DevRoomLifecyclePhase::Returning:
        return target == DevRoomLifecyclePhase::Idle || target == DevRoomLifecyclePhase::Disabled;
    }
    return false;
}

bool DevRoomStateMachine::TransitionTo(DevRoomLifecyclePhase target) noexcept
{
    if (!CanTransitionTo(target))
    {
        return false;
    }
    if (target == DevRoomLifecyclePhase::Disabled)
    {
        enabled = false;
        ResetWorldRoom();
        return true;
    }
    if (target == DevRoomLifecyclePhase::Idle)
    {
        enabled = true;
        ResetWorldRoom();
        return true;
    }
    return true;
}

void DevRoomStateMachine::ResetWorldRoom() noexcept
{
    fsm.Reset();
    menu_transition_armed = false;
    pending_kind = PendingActionKind::None;
    map_state = MapBuildState::Unbuilt;
    battle_preview_state = BattlePreviewState::Inactive;
    battle_preview_ticks = 0;
    station_latch.Clear();
    entry_blockers.Clear();
}

void DevRoomStateMachine::ResetAll() noexcept
{
    ResetWorldRoom();
    workbench_request.Reset();
}

} // namespace bof3::detail
