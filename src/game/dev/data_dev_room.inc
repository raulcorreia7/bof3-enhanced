// Developer Room static catalogs for dev_room_catalog.cpp.
//
// Scripted encounter areas follow the first story trigger that starts each
// scene and the area the scene enters before its Game_BattleStartScripted
// call. Angler is triggered from the Steel Beach actor script; Shroom and Huge
// Slug both run from the Hidden Factory huge-slug area.

constexpr const char* kDevAreaNames[] = {
    "McNeil", // 0
    "Dauna Mine Adult", // 1
    "Dauna Mine Worker", // 2
    "Cedar Woods Bunyan", // 3
    "Dauna Mine Intro", // 4
    "Cedar Woods House", // 5
    "Cedar Woods Ryu Found", // 6
    "McNeil (Before Nue)", // 7
    "Cedar Woods Bunyan (Before Nue)", // 8
    "Cedar Woods (Before Nue)", // 9
    "Cedar Woods House (Before Nue)", // 10
    "Cedar Woods House (Balio & Sunder)", // 11
    "Cedar Woods House (After Balio & Sunder)", // 12
    "Farm", // 13
    "Farm (Before Nue)", // 14
    "McNeil Manor Area", // 15
    "Yraall World Map", // 16
    "McNeil Manor Area (Before Nue)", // 17
    "Yraall Road", // 18
    "Yraall Road (Before Nue)", // 19
    "Yraall Battlefield", // 20
    "Syn City", // 21
    "Nue Cave", // 22
    "Mount Glaus", // 23
    "Dauna Mine Whelp", // 24
    "Dauna Mine Train", // 25
    "McNeil Manor Courtyard", // 26
    "McNeil Manor", // 27
    "McNeil Manor Roof", // 28
    "Yraall Battlefield (Before Nue)", // 29
    "Fishing Yraall", // 30
    "Dauna Mine Cage Lift", // 31
    "Dauna Mine Garr", // 32
    "Yraall World Map (Before Nue)", // 33
    "Dauna Mine Bais", // 34
    "Ogre Road", // 35
    "Yraall Portal Cottage", // 36
    "Wyndia Lower", // 37
    "Wyndia Upper", // 38
    "Wyndia Castle", // 39
    "Momo Tower First Floor", // 40
    "Wyndia Castle Basement", // 41
    "Momo Tower Outside", // 42
    "Mikba Checkpoint", // 43
    "Momo Tower Upper", // 44
    "Wyndia World Map", // 45
    "Rhapala Checkpoint", // 46
    "Wyndia Honey Balcony", // 47
    "Momo Tower Top", // 48
    "Plant", // 49
    "Genmel", // 50
    "Mount Myrneg", // 51
    "Dump", // 52
    "Camp Before Angel Tower", // 53
    "Rocket Landing", // 54
    "Yggdrasil Master", // 55
    "Wyndian Catacombs", // 56
    "Rhapala Entrance", // 57
    "Junk Town", // 58
    "Durandal", // 59
    "Checkpoint Bridge", // 60
    "Mygas", // 61
    "Bandit Hideout", // 62
    "Wyndia Central Battlefield", // 63
    "Wyndia Eastern Battlefield", // 64
    "Momo Tower World Map", // 65
    "Garr Deis Scene", // 66
    "Maekyss Gorge", // 67
    "Cafe", // 68
    "Eygnock Road", // 69
    "Mount Levett", // 70
    "Mount Boumoure Second", // 71
    "Rhapala Battlefield", // 72
    "Urkan Battlefield", // 73
    "Urkan Tapa", // 74
    "Steel Beach", // 75
    "Lighthouse Outside", // 76
    "Lighthouse Inside", // 77
    "Contest Outer", // 78
    "Contest First Fight", // 79
    "Contest Garr Fight", // 80
    "Contest Emitai Fight", // 81
    "Angel Tower Outside", // 82
    "Angel Tower Upper", // 83
    "Angel Tower Lower", // 84
    "Angel Tower Garr Fight", // 85
    "Steel Beach Freighter", // 86
    "Rhapala World Map", // 87
    "Urkan Tapa World Map", // 88
    "Fishing Rhapala", // 89
    "Camp Angel Tower", // 90
    "Scramasax Woods", // 91
    "Beyd Training", // 92
    "Rhapala Hut", // 93
    "Rhapala Dock", // 94
    "Before Mount Glaus", // 95
    "Before Mount Glaus (Before Nue)", // 96
    "Mount Zublo Entrance", // 97
    "Deis Room", // 98
    "Mount Boumoure First", // 99
    "Wyndia Basement Teleporter", // 100
    "Legendary Mariner Hut", // 101
    "Mount Zublo Early", // 102
    "Mount Zublo Gisshan", // 103
    "Tidal Caves Entrance", // 104
    "Tidal Caves Outside", // 105
    "Tidal Caves Inner", // 106
    "Tidal Caves Inner Tidal", // 107
    "Dauna Mine Zombie Dragon", // 108
    "Dauna Mine Tracks", // 109
    "Dauna Hills Battlefield", // 110
    "Relay Point A Platform", // 111
    "Relay Point A Portal", // 112
    "Giotto", // 113
    "Master Fisherman Hut", // 114
    "Dauna World Map", // 115
    "Emitai House", // 116
    "Hidden Factory Entrance", // 117
    "Hidden Factory Rooms", // 118
    "Hidden Factory Huge Slug", // 119
    "Cliff Gaist", // 120
    "Steel Beach Map", // 121
    "Yggdrasil Wyndia", // 122
    "Yggdrasil Kombinat", // 123
    "Lost Shore Battlefield", // 124
    "Desert Battlefield", // 125
    "Kombinat Arrival", // 126
    "Steel Grave", // 127
    "Machine Guild Dock", // 128
    "Fishing Dauna", // 129
    "Parch", // 130
    "Zig Boat", // 131
    "Boat From Junk Town", // 132
    "Boat After Black Ship", // 133
    "Black Ship Ammonite", // 134
    "Black Ship Early", // 135
    "Black Ship Boost Counter", // 136
    "Black Ship Cargo Hold", // 137
    "Factory Outside", // 138
    "Factory Outside Second", // 139
    "Factory Block Room", // 140
    "Ryu Dream First", // 141
    "Ryu Dream Last", // 142
    "Dragnier Surface", // 143
    "Dragnier Elder Fight", // 144
    "Colony Outside", // 145
    "Container Yard", // 146
    "Caer Xhan Honey Room", // 147
    "Caer Xhan Lift Area", // 148
    "Caer Xhan Lift Ride", // 149
    "Oasis", // 150
    "Kombinat World Map", // 151
    "Dragnier World Map", // 152
    "Camp More", // 153
    "Camp Even More", // 154
    "Kombinat", // 155
    "Zig Boat Arrival", // 156
    "Caer Xhan Lock", // 157
    "Boss Lookalike Sample 1", // 158
    "Boss Lookalike Sample 2", // 159
    "Boss Lookalike Sample 3", // 160
    "Boss Lookalike Sample 4", // 161
    "Boss Lookalike Sample 5 6", // 162
    "Boss Lookalike Sample 7", // 163
    "Boss Lookalike Sample 8", // 164
    "Boss Lookalike Sample 9", // 165
    "Boss Lookalike Sample 10 11 12", // 166
    "Myria Station Workers", // 167
    "Myria Station Main Hall", // 168
    "Myria Station Heal", // 169
    "Myria Station He Shells", // 170
    "Myria Station Plant Room", // 171
    "Eden Teepo Fight", // 172
    "Myria Station After Samples", // 173
    "Myria Station Myria Room", // 174
    "Fairy Village Dolphin", // 175
    "Fairy Village 176", // 176
    "Fairy Village 177", // 177
    "Fairy Village 178", // 178
    "Fairy Village 179", // 179
    "Fairy Village 180", // 180
    "Fairy Village 181", // 181
    "Fairy Village 182", // 182
    "Fairy Village 183", // 183
    "Fairy Village 184", // 184
    "Fairy Village 185", // 185
    "Myria Station Elevator", // 186
    "Adult Camp", // 187
    "Black Ship", // 188
    "Desert of Death Map", // 189
    "Dev Room World", // 190 (reused unused slot; runtime-patched field map)
    "Desert Camp First", // 191
    "Desert Camp Second", // 192
    "Desert Entrance Camp", // 193
    "Kombinat Camp", // 194
    "Mount Zublo Entrance Adult", // 195
    "Desert Manmo", // 196
    "Myria Station Chimera", // 197
    "Myria Station Myria Fight", // 198
    "End Game Save", // 199
};

struct FieldView
{
    int area;
    int x;
    int y;
    bool scene = false;
};

// Stills need a clear view of the last party member. These overlooks never
// change a warp, an entrance scene or the coordinates of a scripted fight.
constexpr FieldView kStageOverlooks[]{
    {AREA_ID_MCNEIL, 32, 22},
    {AREA_ID_MCNEIL_BEFORE_NUE, 32, 22},
    {AREA_ID_DAUNA_MINE_BAIS, 46, 32},
    {AREA_ID_LIGHTHOUSE_OUTSIDE, 37, 46},
    {AREA_ID_CONTEST_FIRST_FIGHT, 206, 24},
};

// One archive often holds unrelated interiors or a cinematic backdrop.
// Prefer the story entrance or a nearby clearing with an unobstructed view of the party.
constexpr FieldView kFieldViews[]{
    {AREA_ID_DAUNA_MINE_INTRO, 62, 5, true},
    {AREA_ID_CEDAR_WOODS_HOUSE, 81, 8},
    {AREA_ID_CEDAR_WOODS_HOUSE_BEFORE_NUE, 79, 5},
    {AREA_ID_CEDAR_WOODS_HOUSE_BALIO_SUNDER, 34, 17},
    {AREA_ID_CEDAR_WOODS_HOUSE_AFTER_BALIO_SUNDER, 81, 8},
    {AREA_ID_FARM, 36, 33},
    {AREA_ID_FARM_BEFORE_NUE, 15, 31},
    {AREA_ID_MCNEIL_MANOR_AREA, 38, 22},
    {AREA_ID_MCNEIL_MANOR_AREA_BEFORE_NUE, 36, 25},
    {AREA_ID_NO_TEXT_25, 11, 90, true},
    {AREA_ID_MCNEIL_MANOR, 34, 38},
    {AREA_ID_MCNEIL_MANOR_ROOF, 56, 7},
    {AREA_ID_TITLE_INTRO, 4, 36, true},
    {AREA_ID_NO_SCRIPT_36, 20, 24},
    {AREA_ID_WYNDIA_LOWER, 45, 40},
    {AREA_ID_WYNDIA_UPPER, 38, 40},
    {AREA_ID_WYNDIA_CASTLE, 27, 34},
    {AREA_ID_WYNDIA_CASTLE_BASEMENT, 63, 41},
    {AREA_ID_MOMO_TOWER_OUTSIDE, 30, 36},
    {AREA_ID_RHAPALA_CHECKPOINT, 13, 35},
    {AREA_ID_WYNDIA_HONEY_BALCONY, 113, 9},
    {AREA_ID_MOMO_TOWER_TOP, 133, 8},
    {AREA_ID_PLANT, 45, 25},
    {AREA_ID_GENMEL, 11, 40},
    {AREA_ID_MOUNT_MYRNEG, 23, 31},
    {AREA_ID_CAMP_BEFORE_ANGEL_TOWER, 21, 22},
    {AREA_ID_WYNDIAN_CATACOMBS, 23, 27},
    {AREA_ID_JUNK_TOWN, 26, 36},
    {AREA_ID_DURANDAL, 24, 19},
    {AREA_ID_CHECKPOINT_BRIDGE, 47, 83},
    {AREA_ID_BANDIT_HIDEOUT, 30, 20},
    {AREA_ID_CAFE, 22, 90},
    {AREA_ID_URKAN_TAPA, 25, 28},
    {AREA_ID_STEEL_BEACH, 25, 24},
    {AREA_ID_CONTEST_FIRST_FIGHT, 195, 14},
    {AREA_ID_CONTEST_GARR_FIGHT, 198, 15},
    {AREA_ID_CONTEST_EMITAI_FIGHT, 197, 14},
    {AREA_ID_ANGEL_TOWER_LOWER, 13, 60},
    // The sea is traversable by boat, so the grid center is not a walking entrance.
    {AREA_ID_RHAPALA_WORLD_MAP, 49, 46},
    {AREA_ID_URKAN_TAPA_WORLD_MAP, 53, 35},
    {AREA_ID_CAMP_ANGEL_TOWER, 21, 22},
    {AREA_ID_SCRAMASAX_WOODS, 29, 37},
    {AREA_ID_BEYD_TRAINING, 21, 61},
    {AREA_ID_BEFORE_MOUNT_GLAUS, 43, 36},
    {AREA_ID_BEFORE_MOUNT_GLAUS_BEFORE_NUE, 43, 36},
    // Stand just above the arrival pad at (70, 52). This archive also contains a fishing shore.
    {AREA_ID_WYNDIA_BASEMENT_TELEPORTER, 70, 50},
    {AREA_ID_LEGENDARY_MARINER_HUT, 33, 32},
    {AREA_ID_MOUNT_ZUBLO_EARLY, 41, 78},
    {AREA_ID_TIDAL_CAVES_INNER, 23, 23},
    {AREA_ID_TIDAL_CAVES_INNER_TIDAL, 26, 39},
    {AREA_ID_MASTER_FISHERMAN_HUT, 31, 38},
    // Use the entrance from (21, 27) to (75, 6), on the house side of the door.
    {AREA_ID_EMITAI_HOUSE, 70, 6},
    {AREA_ID_YGGDRASIL_KOMBINAT, 33, 17},
    {AREA_ID_PARCH, 18, 34},
    {AREA_ID_BOAT_FROM_JUNK_TOWN, 83, 27},
    {AREA_ID_BOAT_AFTER_BLACK_SHIP, 36, 30},
    {AREA_ID_BLACK_SHIP_BOOST_COUNTER, 12, 89},
    {AREA_ID_BLACK_SHIP_NO_TEXT, 130, 11},
    {AREA_ID_FACTORY_OUTSIDE_SECOND, 30, 18},
    {AREA_ID_FACTORY_BLOCK_ROOM, 80, 24},
    {AREA_ID_DRAGNIER_SURFACE, 30, 31},
    {AREA_ID_COLONY_OUTSIDE, 24, 28},
    {AREA_ID_CAER_XHAN_HONEY_ROOM, 75, 33},
    {AREA_ID_CAER_XHAN_LIFT_AREA, 10, 25},
    {AREA_ID_OASIS, 21, 35},
    {AREA_ID_KOMBINAT, 42, 46},
    {AREA_ID_BOSS_LOOKALIKE_SAMPLE_7, 34, 12},
    {AREA_ID_MYRIA_STATION_WORKERS, 40, 99},
    {AREA_ID_MYRIA_STATION_MAIN_HALL, 20, 18},
    {AREA_ID_MYRIA_STATION_HEAL, 27, 7},
    {AREA_ID_LOOP_ELEVATOR, 4, 10, true},
    {AREA_ID_BLACK_SHIP, 9, 90},
    {AREA_ID_DESERT_CAMP_FIRST, 31, 21},
    {AREA_ID_MYRIA_STATION_MYRIA_FIGHT, 22, 18},
    {AREA_ID_END_GAME_SAVE, 180, 21},
};

// Scripted origins and scroll modes follow Game_BattleStartEncounter in the scenario
// triggers and g_SampleEncounters. Leader-relative fights use representative positions.
// The final encounters reuse the camera direction of Elder or Mikba.
static constexpr ScriptedEncounterRef kDevScriptedEncounters[BATTLE_ENC_COUNT - 1] = {
    {1, 24, "Gary & Mogu", 100, 13},
    {2, 23, "Nue (Mount Glaus)", 30, 26},
    {3, 22, "Nue (Cave)", 63, 50},
    {4, 24, "Miner & Engineer", 22, 20},
    {5, 24, "Engineer & Foreman", 145.5, 27},
    {6, 24, "Miner & Foreman", 166, 21.5},
    {7, 2, "Worker & Operator", 44, 35},
    {8, 27, "Torast", 32, 38},
    {9, 27, "Kassen", 5, 55},
    {10, 27, "Galtel", 16, 7},
    {11, 27, "Doksen", 59, 72.5},
    {12, 28, "Amalgam", 28, 91},
    {13, 11, "Balio & Sunder (Capture)", 30, 17},
    {14, 26, "Rocky", 7, 14},
    {15, 26, "Pooch", 64, 39.5},
    {16, 41, "Balio & Sunder (Rescue)", 92, 7},
    {17, 52, "Mutant", 62, 32},
    {18, 79, "Contest Claw", 195, 14, 100},
    {19, 79, "Contest Cawer", 195, 14, 100},
    {20, 79, "Contest Patrio", 195, 14, 100},
    {21, 81, "Contest Emitai", 197, 14, 100},
    {22, 80, "Contest Garr", 198, 15.5},
    {23, 67, "Bully", 29, 29},
    {24, 67, "Stallion", 29, 29},
    {25, 92, "Beyd Training 1", 25, 65},
    {26, 92, "Beyd Training 2", 25, 65},
    {27, 92, "Beyd Zig Duel", 29, 62},
    {28, 77, "Gazer", 46, 6, 229},
    {29, 175, "Dolphin", 36, 28.5},
    {30, 103, "Gisshan", 74, 34, 142},
    {31, 85, "Garr (Angel Tower)", 37.5, 65},
    {32, 108, "Dragon Zombie", 28.5, 65.5},
    {33, 35, "Weretiger", 67, 56},
    {34, 43, "Mikba", 21, 25},
    {35, 120, "Gaist", 37, 116.5, 96},
    {36, 75, "Angler", 34, 26.5, 45},
    {37, 144, "Elder", 40.5, 29.5, 48},
    {38, 134, "Ammonite", 52.5, 37.5, 180},
    {39, 158, "Sample 1", 7.5, 24},
    {40, 159, "Sample 2", 7, 24},
    {41, 160, "Sample 3", 33, 10, 40},
    {42, 161, "Sample 4", 35.5, 12},
    {43, 162, "Sample 5", 12, 19.5},
    {44, 162, "Sample 6", 36, 10, 132},
    {45, 163, "Sample 7", 7, 22},
    {46, 164, "Sample 8", 7, 22},
    {47, 165, "Sample 9", 38, 7.5, 126},
    {48, 166, "Sample 10", 7.5, 24, 30},
    {49, 196, "Manmo", 24.5, 22.5, 45},
    {50, 197, "Chimera", 11.5, 114.5, 0, BATTLE_ENC_ELDER},
    {51, 142, "Arwan", 44.5, 39.5, 62, BATTLE_ENC_ELDER},
    {52, 172, "Dragon Lord", 37.5, 39.5, 0, BATTLE_ENC_MIKBA},
    {53, 119, "Huge Slug", 13.5, 52.5},
    {54, 119, "Shroom", 14.5, 14.5, 33},
    {55, 198, "Myria", 23, 18, 230, BATTLE_ENC_MIKBA},
};

constexpr const char* kDevShopNames[] = {
    "McNeil Equipment",
    "McNeil General",
    "Wyndia Lower Weapons",
    "Wyndia Lower Armor",
    "Wyndia Lower Accessories",
    "Wyndia Lower Items",
    "Genmel Equipment",
    "Genmel Items",
    "Momo Tower Outside General",
    "Shop 9",
    "Contest Weapons",
    "Contest Items",
    "Contest Armor",
    "Rhapala Entrance Equipment",
    "Rhapala Entrance General",
    "Urkan Tapa Equipment",
    "Urkan Tapa General",
    "Shop 17",
    "Shop 18",
    "Shop 19",
    "Shop 20",
    "Shop 21",
    "Shop 22",
    "Syn City Equipment",
    "Syn City General",
    "Junk Town Weapons",
    "Junk Town General",
    "Dauna Mine Adult Items",
    "Cliff Gaist General",
    "Kombinat Equipment",
    "Kombinat General",
    "Dragnier Surface Items",
    "Oasis General",
    "Caer Xhan Honey Room Equipment",
    "Shop 34",
    "Parch Equipment",
    "Parch General",
    "Rhapala Checkpoint Items",
    "Wyndia Upper Items",
    "Syn City Equipment 2",
};

struct DevMasterCatalog
{
    const char* name;
    struct Growth
    {
        int hp, ap, power, defense, agility, intelligence;
    } bonus;
    int skill_level[kDevRoomMasterSkillCount];
    int skill_ability[kDevRoomMasterSkillCount];
};

constexpr DevMasterCatalog kDevMasters[] = {
    {"Bunyan", {2, -2, 2, 1, 0, -3}, {2, 5, 8, 10, 0, 0}, {170, 39, 3, 20, 0, 0}},
    {"Mygas", {0, 1, -1, -1, 0, 2}, {1, 4, 6, 8, 0, 0}, {196, 163, 172, 203, 0, 0}},
    {"Yggdrasil", {-1, 1, -2, 1, 0, 2}, {2, 5, 8, 0, 0, 0}, {58, 36, 185, 0, 0, 0}},
    {"D'lonzo", {-1, -2, 1, 0, 1, 0}, {2, 3, 4, 0, 0, 0}, {166, 173, 216, 0, 0, 0}},
    {"Fahl", {4, 0, 1, 3, -3, -3}, {2, 4, 6, 0, 0, 0}, {15, 26, 153, 0, 0, 0}},
    {"Durandal", {0, 0, 0, 0, 0, 0}, {1, 2, 3, 0, 0, 0}, {10, 164, 165, 0, 0, 0}},
    {"Giotto", {4, 3, -1, -1, -1, -1}, {2, 5, 8, 0, 0, 0}, {140, 41, 63, 0, 0, 0}},
    {"Hondara", {0, 1, -2, 0, 0, 1}, {2, 5, 8, 0, 0, 0}, {179, 207, 169, 0, 0, 0}},
    {"Emitai", {0, 4, -2, -2, 0, 4}, {2, 4, 6, 0, 0, 0}, {188, 6, 40, 0, 0, 0}},
    {"Deis", {-3, 3, 1, -3, 1, 3}, {2, 5, 8, 11, 15, 0}, {195, 198, 201, 206, 62, 0}},
    {"Hachio", {2, -2, 2, 1, -1, -1}, {2, 4, 0, 0, 0, 0}, {154, 157, 0, 0, 0, 0}},
    {"Bais", {0, 0, 1, 0, 0, 0}, {5, 8, 12, 0, 0, 0}, {170, 39, 3, 0, 0, 0}},
    {"Lang", {0, 0, 0, 1, 0, 0}, {5, 8, 12, 0, 0, 0}, {170, 39, 3, 0, 0, 0}},
    {"Lee", {0, 0, 0, 0, 0, 1}, {5, 8, 12, 0, 0, 0}, {170, 39, 3, 0, 0, 0}},
    {"Wynn", {1, 0, 0, 0, 0, 0}, {5, 8, 12, 0, 0, 0}, {170, 39, 3, 0, 0, 0}},
    {"Ladon", {-6, -6, 2, 2, 1, 2}, {3, 5, 7, 9, 0, 0}, {42, 156, 43, 19, 0, 0}},
    {"Meryleep", {-1, 0, -1, -1, 2, 0}, {2, 5, 8, 0, 0, 0}, {158, 171, 38, 0, 0, 0}},
};
