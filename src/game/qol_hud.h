#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        kQolEnemyMax = 6,
        kQolNameMax = 24,
        kQolPanelLines = 8,
        kQolPanelLineBytes = 64
    };

    typedef struct QolEnemyRow
    {
        int alive;
        char name[kQolNameMax];
        int hp;
        int max_hp;
        int level;
        int exp;
        int zenny;
        int has_steal;
        int has_drop;
        int agility;
        char steal_item[kQolNameMax];
        char drop_item[kQolNameMax];
        char elem_tag[kQolNameMax];
    } QolEnemyRow;

    typedef struct QolBattleInspect
    {
        int in_battle;
        int enemy_count;
        int dragon_trial_baseline;
        int dragon_trial_effective;
        int director_phase;
        int director_stomp_streak;
        int director_struggle_streak;
        int director_cooldown;
        int party_lead_agility;
        int ex_turn_active;
        QolEnemyRow enemies[kQolEnemyMax];
    } QolBattleInspect;

    typedef struct QolFieldTelemetry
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
    } QolFieldTelemetry;

    typedef struct QolCompletion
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
    } QolCompletion;

    typedef struct QolMasterAlert
    {
        char character[kQolNameMax];
        char master[kQolNameMax];
    } QolMasterAlert;

    int QolReadBattleInspect(QolBattleInspect* out);
    int QolReadFieldTelemetry(QolFieldTelemetry* out);
    int QolReadCompletion(QolCompletion* out);
    int QolSetMasterLessons(const uint8_t* rows, size_t size);
    int QolPollMasterAlert(QolMasterAlert* out);
    void QolResetTelemetry(void);
    void QolSetDesertCompass(int enabled);
    int QolDesertCompassEnabled(void);
    const char* QolCompassName(int dir_idx);
    const char* QolDesertTargetHint(int tile_x, int tile_y, int oasis_cleared);
    int QolFormatPanel(char lines[kQolPanelLines][kQolPanelLineBytes]);

#ifdef __cplusplus
}
#endif
