#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        kBof3QolEnemyMax = 6,
        kBof3QolNameMax = 24,
        kBof3QolPanelLines = 8,
        kBof3QolPanelLineBytes = 64
    };

    typedef struct Bof3QolEnemyRow
    {
        int alive;
        char name[kBof3QolNameMax];
        int hp;
        int max_hp;
        int level;
        int exp;
        int zenny;
        int has_steal;
        int has_drop;
        char steal_item[kBof3QolNameMax];
        char drop_item[kBof3QolNameMax];
    } Bof3QolEnemyRow;

    typedef struct Bof3QolBattleInspect
    {
        int in_battle;
        int enemy_count;
        Bof3QolEnemyRow enemies[kBof3QolEnemyMax];
    } Bof3QolBattleInspect;

    typedef struct Bof3QolFieldTelemetry
    {
        int in_field;
        int area_id;
        int encounter_steps;
        int encounter_threshold;
        int in_desert;
        int desert_water;
        int desert_water_max;
        int desert_clock;
        int desert_days;
        int desert_night;
        int desert_heading_idx;
        int desert_tile_x;
        int desert_tile_y;
        int desert_oasis_cleared;
        int chests_opened;
        int search_spots_found;
    } Bof3QolFieldTelemetry;

    typedef struct Bof3QolCompletion
    {
        int bestiary_seen;
        int bestiary_total;
        int genes_found;
        int genes_total;
        int skills_learned;
        int masters_met;
        int masters_total;
        int fish_caught;
        int fish_total;
        int chests_opened;
        int search_spots_found;
        int battle_count;
    } Bof3QolCompletion;

    typedef struct Bof3QolMasterAlert
    {
        char character[kBof3QolNameMax];
        char master[kBof3QolNameMax];
    } Bof3QolMasterAlert;

    int Bof3QolReadBattleInspect(Bof3QolBattleInspect* out);
    int Bof3QolReadFieldTelemetry(Bof3QolFieldTelemetry* out);
    int Bof3QolReadCompletion(Bof3QolCompletion* out);
    int Bof3QolSetMasterLessons(const uint8_t* rows, size_t size);
    int Bof3QolPollMasterAlert(Bof3QolMasterAlert* out);
    void Bof3QolResetTelemetry(void);
    void Bof3QolSetDesertCompass(int enabled);
    int Bof3QolDesertCompassEnabled(void);
    const char* Bof3QolCompassName(int dir_idx);
    const char* Bof3QolDesertTargetHint(int tile_x, int tile_y, int oasis_cleared);
    int Bof3QolFormatPanel(char lines[kBof3QolPanelLines][kBof3QolPanelLineBytes]);

#ifdef __cplusplus
}
#endif
