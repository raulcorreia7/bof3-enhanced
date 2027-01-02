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

#ifdef __cplusplus
namespace psx
{
// Sheltered camps and interiors retain their authored light cycle.
[[nodiscard]] constexpr bool ReceivesSunlight(SceneEnvironment region) noexcept
{
    return region == SceneWoods || region == SceneRoad || region == SceneWater ||
           region == SceneDesert || region == SceneMap || region == SceneOutdoor ||
           region == SceneOutdoorBattle;
}
} // namespace psx
#endif

enum
{
    SceneEnvFlagPaused = 1 << 0,
    SceneEnvFlagHasClock = 1 << 1,
    SceneEnvFlagChrysm = 1 << 2,
    SceneEnvFlagNoEffectLight = 1 << 3,
    SceneEnvFlagWidescreenScene = 1 << 4,
    SceneEnvFlagStandard4x3Scene = 1 << 5,
    SceneEnvFlagBoundedStage = 1 << 6,
    SceneEnvFlagLeftStage = 1 << 7
};

// Field atlases share texture pages, palettes and cell coordinates. The
// active family selects native sources without granting light to other maps.
enum
{
    SceneAtlasCommon = 0,
    SceneAtlasCamp = 1,
    SceneAtlasManor = 2,
    SceneAtlasHearth = 3,
    SceneAtlasMagma = 4,
    SceneAtlasStation = 5,
    SceneAtlasDream = 6,
    SceneAtlasWhelp = 7,
    SceneAtlasVolcano = 8,
    SceneAtlasMarket = 9,
    SceneAtlasLock = 10,
    SceneAtlasBridge = 11,
    SceneAtlasTidal = 12,
    SceneAtlasSanctuary = 13,
    SceneAtlasPlant = 14,
    SceneAtlasWyndia = 15,
    SceneAtlasTableLights = 16,
    SceneAtlasRelay = 17,
    SceneAtlasOilLamp = 18,
    SceneAtlasForge = 19,
    SceneAtlasAngelTower = 20,
    SceneAtlasFishing = 21,
    SceneAtlasSea = 22,
    SceneAtlasCount
};

#define SCENE_MAX_BATTLE_COMBATANTS 11
#define SCENE_MAX_EMITTER_RULES 32

// Neutral emitter rule match flags (stored in SceneEmitterRule.match[2]).
enum
{
    SceneRuleFlagExactTexel = 1 << 0,
    SceneRuleFlagBattleOnly = 1 << 1,
    SceneRuleFlagFieldOnly = 1 << 2,
    SceneRuleFlagRequireSemi = 1 << 3,
    SceneRuleFlagRequireOpaque = 1 << 4,
    SceneRuleFlagUiSuppress = 1 << 5,
    SceneRuleFlagOverlayDiscard = 1 << 6,
    SceneRuleFlagGlintSuppress = 1 << 7,
    SceneRuleFlagPageMaskLow5 = 1 << 8,
    SceneRuleFlagAuthoredMask = 1 << 9,
    SceneRuleFlagExactBounds = 1 << 10,
    SceneRuleFlagFlicker = 1 << 11,
    SceneRuleFlagSpellAtlas = 1 << 12,
    SceneRuleFlagGlassFacet = 1 << 13,
    SceneRuleFlagWaterSheet = 1 << 14
};

// Neutral emitter chroma classifier modes (stored in SceneEmitterRule.match[3]).
enum
{
    SceneRuleChromaDirect = 0,
    SceneRuleChromaWarmAmber = 1,
    SceneRuleChromaRedLed = 2,
    SceneRuleChromaGreenLed = 3,
    SceneRuleChromaCyanBlue = 4,
    SceneRuleChromaCrystal = 5,
    SceneRuleChromaMolten = 6,
    SceneRuleChromaWick = 7,
    SceneRuleChromaSpellStrip = 8,
    SceneRuleChromaHotPeak = 9
};

// Neutral data-driven emitter rule populated by the game layer and uploaded to the GPU.
// Layout matches platform::gfx::EmitterRuleEntry (64 bytes).
typedef struct
{
    int32_t match[4]; // materialKey, paletteKey, regionSelector/flags, chromaMode
    int32_t uv_rect[4]; // u0, v0, u1, v1 inclusive texel bounds
    float emit[4]; // linear RGB emission or tint, intensity gain
    float extra[4]; // minPeak, maxPeak/knee, chromaMin/flickerRate, radius/param
} SceneEmitterRule;

// Neutral biome water-mask and 3-band Oklab grading profile populated by the game layer.
typedef struct
{
    float water_mask_range[4]; // minBlue, minCyanExcess, minChroma, tealWeight
    float oklab_grade_shadow[4]; // dL, dA, dB, weight
    float oklab_grade_mid[4]; // dL, dA, dB, weight
    float oklab_grade_high[4]; // dL, dA, dB, weight
    float sky_grade_params[4]; // dayFactor, cloudCover, warmHorizon, skyMix
    float indoor_default_dir[4]; // dirX, dirY, elevation, indoorWeight
    uint8_t valid;
} SceneBiomeGrade;

// Scenery beyond the retail viewport, in logical columns. The low nibble
// describes the left wing, the high nibble the right. Zero leaves a wing open.
enum
{
    SceneWingUnit = 24,
    SceneWingBits = 4,
    SceneWingMask = (1 << SceneWingBits) - 1
};

enum
{
    SceneBattleVisActiveActor = 1 << 0,
    SceneBattleVisTargetActor = 1 << 1,
    SceneBattleVisBoss = 1 << 2,
    SceneBattleVisSpellActive = 1 << 3
};

enum
{
    SceneAuraActive = 1 << 0,
    SceneAuraDragonForm = 1 << 1,
    SceneAuraWeretiger = 1 << 2,
    SceneAuraStanceFocus = 1 << 3,
    SceneAuraWardBarrier = 1 << 4,
    SceneAuraStatBuff = 1 << 5,
    SceneAuraStatDebuff = 1 << 6,
    SceneAuraVulnCurse = 1 << 7,
    SceneAuraVulnFire = 1 << 8,
    SceneAuraRegen = 1 << 9
};

enum
{
    SceneCombatantHintMask = 0x7F,
    SceneCombatantEnemyFlag = 0x80
};

// Projected footprint of a walkable sprite. Zero axes indicate an ordinary actor.
typedef struct
{
    uint8_t half_width;
    uint8_t half_height;
    uint8_t depth_delta;
} SceneSpriteSurface;

typedef struct
{
    int16_t screen_x;
    int16_t screen_y;
    uint16_t status_flags;
    uint16_t aura_flags;
    uint8_t form_or_stat_hint;
    SceneSpriteSurface surface;
    float view_z;
    uint8_t slot_id;
    uint8_t body_height_px;
    uint16_t clearance_px;
    uint32_t instance_key;
} BattleCombatantVisual;

// A flush edge spends both widescreen margins on the opposite side of the arena.
enum
{
    SceneAnchorCenter = 0,
    SceneAnchorLeft = -1,
    SceneAnchorRight = 1,
    SceneFullMargin = INT8_MAX
};

// Inverse rigid view transform in scene units. Zero focus depth denotes a painted backdrop.
typedef struct
{
    float world_from_view[3][4];
    float focus_depth;
    float water_level;
    float water_tolerance;
    float world_scale;
    // Horizontal right vector and vertical tilt at rest, for airborne particles.
    float air_basis[4];
} SceneCamera;

typedef struct
{
    SceneEnvironment region;
    uint32_t frame;
    int16_t foot_x;
    int16_t foot_y;
    float foot_view_z;
    int walking;
    float cam_x;
    float cam_y;
    float cam_yaw;
    uint32_t clock_tick;
    uint8_t flags;
    uint8_t scenery_limits;
    uint16_t area_id;
    uint16_t active_bmagic_id;
    int16_t active_actor_x;
    int16_t active_actor_y;
    uint16_t light_atlas;
    float active_actor_view_z;
    int16_t target_actor_x;
    int16_t target_actor_y;
    float target_actor_view_z;
    uint16_t active_ability_id;
    uint16_t active_element_mask;
    uint8_t battle_visual_flags;
    // Live actors lead the array. Walkable scenery, if any, follows them
    // and ends at the first entry without a surface.
    uint8_t combatant_count;
    // Signed pan in pixels. The two limits reserve an entire visible margin.
    int8_t stage_anchor;
    uint8_t stage_top;
    BattleCombatantVisual combatants[SCENE_MAX_BATTLE_COMBATANTS];
    SceneCamera camera;
    uint8_t emitter_rule_count;
    SceneEmitterRule emitter_rules[SCENE_MAX_EMITTER_RULES];
    SceneBiomeGrade biome_grade;
} FieldEnvironment;
