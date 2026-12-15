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

typedef struct
{
    SceneEnvironment region;
    uint32_t frame;
    int16_t foot_x;
    int16_t foot_y;
    int walking;
} FieldEnvironment;
