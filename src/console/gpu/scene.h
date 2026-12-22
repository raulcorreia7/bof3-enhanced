#pragma once

#include <stdint.h>

typedef enum
{
    SceneDefault,
    SceneMine,
    SceneWoods,
    SceneRoad,
    SceneCamp,
    SceneWater,
    SceneDesert,
    SceneBattle,
    SceneMap,
    SceneOutdoor,
    SceneOutdoorBattle
} SceneEnvironment;

enum
{
    SceneEnvFlagPaused = 1 << 0,
    SceneEnvFlagHasClock = 1 << 1,
    SceneEnvFlagChrysm = 1 << 2,
    SceneEnvFlagNoEffectLight = 1 << 3
};

typedef struct
{
    SceneEnvironment region;
    uint32_t frame;
    int16_t foot_x;
    int16_t foot_y;
    int walking;
    float cam_x;
    float cam_y;
    float cam_yaw;
    uint32_t clock_tick;
    uint8_t flags;
    uint16_t area_id;
    uint16_t active_bmagic_id;
} FieldEnvironment;
