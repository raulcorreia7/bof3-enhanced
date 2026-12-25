// Developer Room static catalogs. Included only by game/dev_room.cpp.
//
// Scripted encounter areas follow the first story trigger that starts each
// scene and the area the scene enters before its Game_BattleStartScripted
// call. Angler is triggered from the Steel Beach actor script; Shroom and Huge
// Slug both run from the Hidden Factory huge-slug area.

static const char* const kDevAreaNames[AREA_COUNT] = {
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
    "Yraal World Map", // 16
    "McNeil Manor Area (Before Nue)", // 17
    "Yraal Road", // 18
    "Yraal Road (Before Nue)", // 19
    "Yraal Battlefield", // 20
    "Syn City", // 21
    "Nue Cave", // 22
    "Mount Glaus", // 23
    "Dauna Mine Whelp", // 24
    "No Text 25", // 25
    "McNeil Manor Courtyard", // 26
    "McNeil Manor", // 27
    "McNeil Manor Roof", // 28
    "Yraal Battlefield (Before Nue)", // 29
    "Fishing Yraal", // 30
    "Title Intro", // 31
    "Dauna Mine Garr", // 32
    "Yraal World Map (Before Nue)", // 33
    "Dauna Mine Bais", // 34
    "Ogre Road", // 35
    "No Script 36", // 36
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
    "Dauna Mine No Text", // 109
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
    "Black Ship No Text", // 137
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
    "Loop Elevator", // 186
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

struct DevScriptedCatalog
{
    int id;
    int area;
    const char* label;
};

static const DevScriptedCatalog kDevScriptedEncounters[BATTLE_ENC_COUNT - 1] = {
    {1, 24, "Gary & Mogu"},
    {2, 23, "Nue (Mount Glaus)"},
    {3, 22, "Nue (Cave)"},
    {4, 24, "Miner & Engineer"},
    {5, 24, "Engineer & Foreman"},
    {6, 24, "Miner & Foreman"},
    {7, 2, "Worker Operator"},
    {8, 27, "Torast"},
    {9, 27, "Kassen"},
    {10, 27, "Galtel"},
    {11, 27, "Doksen"},
    {12, 28, "Amalgam"},
    {13, 11, "Balio & Sunder (Capture)"},
    {14, 26, "Rocky"},
    {15, 26, "Pooch"},
    {16, 41, "Balio & Sunder (Rescue)"},
    {17, 52, "Mutant"},
    {18, 79, "Contest Claw"},
    {19, 79, "Contest Cawer"},
    {20, 79, "Contest Patrio"},
    {21, 81, "Contest Emitai"},
    {22, 80, "Contest Garr"},
    {23, 67, "Bully"},
    {24, 67, "Stallion"},
    {25, 92, "Beyd Training 1"},
    {26, 92, "Beyd Training 2"},
    {27, 92, "Beyd Zig Duel"},
    {28, 77, "Gazer"},
    {29, 175, "Dolphin"},
    {30, 103, "Gisshan"},
    {31, 85, "Garr (Angel Tower)"},
    {32, 108, "Dragon Zombie"},
    {33, 35, "Weretiger"},
    {34, 43, "Mikba"},
    {35, 120, "Gaist"},
    {36, 75, "Angler"},
    {37, 144, "Elder"},
    {38, 134, "Ammonite"},
    {39, 158, "Sample 1"},
    {40, 159, "Sample 2"},
    {41, 160, "Sample 3"},
    {42, 161, "Sample 4"},
    {43, 162, "Sample 5"},
    {44, 162, "Sample 6"},
    {45, 163, "Sample 7"},
    {46, 164, "Sample 8"},
    {47, 165, "Sample 9"},
    {48, 166, "Sample 10"},
    {49, 196, "Manmo"},
    {50, 197, "Chimera"},
    {51, 142, "Arwan"},
    {52, 172, "Dragon Lord"},
    {53, 119, "Huge Slug"},
    {54, 119, "Shroom"},
    {55, 198, "Myria"},
};

static const char* const kDevShopNames[SHOP_COUNT] = {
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
    int bonus[6];
    int skill_level[kDevRoomMasterSkillCount];
    int skill_ability[kDevRoomMasterSkillCount];
};

static const DevMasterCatalog kDevMasters[MASTER_COUNT] = {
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
