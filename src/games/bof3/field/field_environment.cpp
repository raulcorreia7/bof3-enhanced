#include "games/bof3/field/field_environment.h"

#include "compat/psx/gpu/video.h"
#include "games/bof3/field/combatant_visuals.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/field/tailored_auras.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

extern "C"
{
#include "game/game.h"
#include "game/state.h"

#include "area/area.h"
#include "area/map.h"
#include "battle/records.h"
#include "compat/psx/gpu/scene.h"
#include "engine/area/map/map.h"
#include "engine/slus/slus.h"
#include "engine/state/mode/mode.h"
#include "games/bof3/port.h"
#include "games/bof3/qol/auto_battle.h"
#include "gfx/prim.h"
#include "overlays/battle/battle.h"
#include "slus/data.h"
#include "slus/system.h"
#include "sys/actor.h"
#include "sys/math.h"
#include "sys/sched.h"

#include <game/ability.h>
#include <game/character.h>
#include <game/enemy.h>
#include <game/item.h>
#include <game/records.h>
#include <libgpu.h>
#include <libgte.h>
#include <match/bss_aliases.h>
#include <platform/native/types.h>

    uint32_t NativeActiveBattleMagicModuleID(void);
    uint16_t NativeActiveBattleMagicAbilityID(void);

    // The local battle/15 header contains a C-only volatile typedef. These two
    // overlay tables share the layout used by Battle_SetDragonBreathOffset.
    constexpr std::size_t kBreathFormCount = 28U;
    constexpr std::size_t kBreathGroupCount = 7U;

    struct BattleLocalOffsets
    {
        Pos2 values[BATTLE_SCROLL_DIR_COUNT];
    };

    extern BattleLocalOffsets g_BattleDragonBreathOffsets[kBreathGroupCount];
    extern u8 g_BattleDragonBreathGroups[kBreathFormCount];

    constexpr u32 kMaxWeatherFrameDelta = 8U;
    constexpr double kPitchScreenScale = 180.0;

    static constexpr FieldViewState InitialFieldView()
    {
        FieldViewState state{};
        state.host_cols = -1;
        state.visible_cols = -1;
        return state;
    }

    static FieldViewState s_field_view = InitialFieldView();

    void ResetFieldEnvironmentCache(void)
    {
        s_field_view = InitialFieldView();
        bof3::ResetTailoredAuraTracker();
    }

    constexpr double kFullTurn = 6.283185307179586;
    constexpr double kYawWrapLimit = kFullTurn * 512.0;

    FieldViewState CaptureFieldView(void)
    {
        return s_field_view;
    }

    int ValidateFieldView(const FieldViewState* state)
    {
        // These offsets enter the shader as floats. A valid yaw also bounds
        // the work in WrapYaw when the camera first moves after a restore.
        constexpr double kMaxMotion = std::numeric_limits<float>::max();
        return state && state->valid <= 1 && state->had_camera <= 1 &&
               std::abs(state->accum_x) <= kMaxMotion && std::abs(state->accum_y) <= kMaxMotion &&
               std::abs(state->accum_yaw) <= kYawWrapLimit && state->host_cols >= -1 &&
               state->host_cols <= psx::kMaxWidescreenRenderExtraCols &&
               state->visible_cols >= -1 && state->visible_cols <= psx::kMaxWidescreenExtraCols &&
               ((state->host_cols < 0) == (state->visible_cols < 0));
    }

    void RestoreFieldView(const FieldViewState* state)
    {
        s_field_view = *state;
    }

    static double WrapYaw(double yaw)
    {
        const double k_yaw_wrap_step = kFullTurn * 256.0;
        while (yaw > kYawWrapLimit)
        {
            yaw -= k_yaw_wrap_step;
        }
        while (yaw < -kYawWrapLimit)
        {
            yaw += k_yaw_wrap_step;
        }
        return yaw;
    }

    constexpr float kFieldFocal = 1000.0F;
    constexpr float kFocusDepth = 4500.0F;

    static void AccumulateWeatherCameraMotion()
    {
        const double k_min_depth = 512.0;
        const double k_fixed_scale = 1.0 / 4096.0;
        const double k_scroll_to_gte = 1.0 / 512.0;
        const double k_max_world_step = 4096.0;
        // Camera_Update smoothly glides g_AreaCamera.x/y toward scroll_x/y; the Desert map
        // bypasses Camera_Update so track continuous 16.16 scroll_x/y there.
        const double dc_x = (static_cast<double>(g_AreaCamera.x) - s_field_view.cam_x) * 0.5;
        const double dc_y = (double)(s32)(g_AreaCamera.y - s_field_view.cam_y) * 0.5;
        const double ds_x =
            -(static_cast<double>(g_AreaCamera.scroll_x.fixed) - s_field_view.scroll_x) *
            k_scroll_to_gte;
        const double ds_y =
            -(static_cast<double>(g_AreaCamera.scroll_y.fixed) - s_field_view.scroll_y) *
            k_scroll_to_gte;
        const int use_scroll = g_GameArea.area_id == AREA_ID_DESERT_OF_DEATH_MAP;
        const double dx_w = use_scroll ? ds_x : dc_x;
        const double dy_w = use_scroll ? ds_y : dc_y;
        const double dz_w =
            (static_cast<double>(g_AreaCamera.height) - s_field_view.cam_height) * 0.5;
        if (dx_w < -k_max_world_step || dx_w > k_max_world_step || dy_w < -k_max_world_step ||
            dy_w > k_max_world_step || dz_w < -k_max_world_step || dz_w > k_max_world_step)
        {
            return;
        }
        const double m00 = (double)g_AreaCamera.matrix.m[0][0] * k_fixed_scale;
        const double m01 = (double)g_AreaCamera.matrix.m[0][1] * k_fixed_scale;
        const double m02 = (double)g_AreaCamera.matrix.m[0][2] * k_fixed_scale;
        const double m10 = (double)g_AreaCamera.matrix.m[1][0] * k_fixed_scale;
        const double m11 = (double)g_AreaCamera.matrix.m[1][1] * k_fixed_scale;
        const double m12 = (double)g_AreaCamera.matrix.m[1][2] * k_fixed_scale;
        const double dcam_x = (m00 * dx_w) + (m01 * dy_w) + (m02 * dz_w) +
                              (double)(g_AreaCameraOffsetX - s_field_view.off_x);
        const double dcam_y = (m10 * dx_w) + (m11 * dy_w) + (m12 * dz_w) +
                              (double)(g_AreaCameraOffsetY - s_field_view.off_y);
        // True target depth in Camera_Update is 0x1194 + offset_z (matrix.t[2] includes
        // the large rotated view origin offset and varies wildly with yaw/position).
        const double z = std::max(kFocusDepth + (double)g_AreaCameraOffsetZ, k_min_depth);
        const double proj = kFieldFocal / z;
        const int dyaw_u =
            ((g_AreaCamera.angle.vz - s_field_view.yaw + ANGLE_180) & ANGLE_MASK) - ANGLE_180;
        const int dpitch_u =
            ((g_AreaCamera.angle.vx - s_field_view.pitch + ANGLE_180) & ANGLE_MASK) - ANGLE_180;
        const double dyaw = (double)dyaw_u * (kFullTurn * k_fixed_scale);
        const double dpitch = (double)dpitch_u * (kFullTurn * k_fixed_scale);
        s_field_view.accum_x += dcam_x * proj;
        s_field_view.accum_y += dcam_y * proj + dpitch * kPitchScreenScale;
        s_field_view.accum_yaw = WrapYaw(s_field_view.accum_yaw + dyaw);
    }

    static void StoreWeatherCameraState(uint32_t frame, int has_camera)
    {
        s_field_view.last_frame = frame;
        s_field_view.last_area = g_GameArea.area_id;
        s_field_view.had_camera = (u8)(has_camera != 0);
        s_field_view.scroll_x = g_AreaCamera.scroll_x.fixed;
        s_field_view.scroll_y = g_AreaCamera.scroll_y.fixed;
        s_field_view.cam_x = g_AreaCamera.x;
        s_field_view.cam_y = g_AreaCamera.y;
        s_field_view.cam_height = g_AreaCamera.height;
        s_field_view.off_x = g_AreaCameraOffsetX;
        s_field_view.off_y = g_AreaCameraOffsetY;
        s_field_view.yaw = g_AreaCamera.angle.vz;
        s_field_view.pitch = g_AreaCamera.angle.vx;
        s_field_view.valid = 1;
    }

    static void AdvanceWeatherClock(SceneEnvironment region, uint32_t dt, int paused,
                                    int has_camera, int same_area)
    {
        if (dt == 0U || dt > kMaxWeatherFrameDelta)
        {
            return;
        }
        if (psx::ReceivesSunlight(region) && !paused)
        {
            s_field_view.clock_tick += dt;
        }
        if (has_camera && same_area && s_field_view.had_camera)
        {
            AccumulateWeatherCameraMotion();
        }
    }

    static bool IsSeaMap(int area)
    {
        return area == AREA_ID_RHAPALA_WORLD_MAP || area == AREA_ID_TIDAL_CAVES_ENTRANCE ||
               area == AREA_ID_STEEL_BEACH_MAP;
    }

    static uint16_t FieldLightAtlas(int area, SceneEnvironment region)
    {
        if (region == SceneMap && IsSeaMap(area))
        {
            return SceneAtlasSea;
        }
        switch (area)
        {
        case AREA_ID_MCNEIL_MANOR:
            return SceneAtlasManor;
        case AREA_ID_PLANT:
            return SceneAtlasPlant;
        case AREA_ID_WYNDIA_LOWER:
        case AREA_ID_WYNDIA_CASTLE:
        case AREA_ID_RHAPALA_CHECKPOINT:
        case AREA_ID_BANDIT_HIDEOUT:
        case AREA_ID_EYGNOCK_ROAD:
        case AREA_ID_MOUNT_BOUMORE_FIRST:
        case AREA_ID_MASTER_FISHERMAN_HUT:
        case AREA_ID_PARCH:
        case AREA_ID_OASIS:
        case AREA_ID_KOMBINAT:
            return SceneAtlasTableLights;
        case AREA_ID_MOMO_TOWER_TOP:
            return SceneAtlasOilLamp;
        case AREA_ID_DURANDAL:
        case AREA_ID_RELAY_POINT_A_PORTAL:
        case AREA_ID_EMITAI_HOUSE:
        case AREA_ID_COLONY_OUTSIDE:
        case AREA_ID_CONTAINER_YARD:
            return SceneAtlasRelay;
        case AREA_ID_WYNDIA_CASTLE_BASEMENT:
        case AREA_ID_WYNDIA_BASEMENT_TELEPORTER:
            return SceneAtlasWyndia;
        case AREA_ID_MCNEIL:
        case AREA_ID_MCNEIL_BEFORE_NUE:
        case AREA_ID_CEDAR_WOODS_HOUSE:
        case AREA_ID_CEDAR_WOODS_HOUSE_BEFORE_NUE:
        case AREA_ID_CEDAR_WOODS_HOUSE_BALIO_SUNDER:
        case AREA_ID_CEDAR_WOODS_HOUSE_AFTER_BALIO_SUNDER:
        case AREA_ID_NO_SCRIPT_36:
        case AREA_ID_GARR_DEIS_SCENE:
            return SceneAtlasHearth;
        case AREA_ID_CLIFF_GAIST:
            return SceneAtlasForge;
        case AREA_ID_ANGEL_TOWER_OUTSIDE:
            return region == SceneDefault ? SceneAtlasAngelTower : SceneAtlasCommon;
        case AREA_ID_DUMP:
        case AREA_ID_CONTEST_OUTER:
        case AREA_ID_CONTEST_FIRST_FIGHT:
        case AREA_ID_CONTEST_GARR_FIGHT:
        case AREA_ID_CONTEST_EMITAI_FIGHT:
            return SceneAtlasMagma;
        case AREA_ID_MYRIA_STATION_WORKERS:
        case AREA_ID_MYRIA_STATION_MAIN_HALL:
        case AREA_ID_MYRIA_STATION_HEAL:
        case AREA_ID_MYRIA_STATION_HE_SHELLS:
        case AREA_ID_MYRIA_STATION_PLANT_ROOM:
        case AREA_ID_MYRIA_STATION_AFTER_SAMPLES:
        case AREA_ID_MYRIA_STATION_MYRIA_ROOM:
        case AREA_ID_MYRIA_STATION_CHIMERA:
        case AREA_ID_MYRIA_STATION_MYRIA_FIGHT:
            return SceneAtlasStation;
        case AREA_ID_UNUSED_190:
            return SceneAtlasSanctuary;
        case AREA_ID_RYU_DREAM_FIRST:
        case AREA_ID_RYU_DREAM_LAST:
            return SceneAtlasDream;
        case AREA_ID_DAUNA_MINE_INTRO:
        case AREA_ID_DAUNA_MINE_WORKER:
        case AREA_ID_DAUNA_MINE_WHELP:
        case AREA_ID_DAUNA_MINE_GARR:
        case AREA_ID_DAUNA_MINE_BAIS:
        case AREA_ID_DAUNA_MINE_ZOMBIE_DRAGON:
        case AREA_ID_DAUNA_MINE_NO_TEXT:
            return SceneAtlasWhelp;
        case AREA_ID_MOUNT_ZUBLO_EARLY:
        case AREA_ID_MOUNT_ZUBLO_GISSHAN:
            return SceneAtlasVolcano;
        case AREA_ID_SYN_CITY:
            return SceneAtlasMarket;
        case AREA_ID_CAER_XHAN_HONEY_ROOM:
        case AREA_ID_CAER_XHAN_LIFT_AREA:
        case AREA_ID_CAER_XHAN_LOCK:
            return SceneAtlasLock;
        case AREA_ID_BLACK_SHIP_EARLY:
        case AREA_ID_BLACK_SHIP:
        case AREA_ID_BLACK_SHIP_AMMONITE:
        case AREA_ID_BLACK_SHIP_BOOST_COUNTER:
        case AREA_ID_BLACK_SHIP_NO_TEXT:
            return SceneAtlasBridge;
        case AREA_ID_TIDAL_CAVES_OUTSIDE:
        case AREA_ID_TIDAL_CAVES_INNER:
        case AREA_ID_TIDAL_CAVES_INNER_TIDAL:
            return SceneAtlasTidal;
        default:
            return SceneAtlasCommon;
        }
    }

    static void UpdateWeatherAndClock(FieldEnvironment* env, int paused, int has_camera)
    {
        constexpr double kFixedScale = 1.0 / 4096.0;
        const uint32_t frame = g_FrameCount;
        const int same_area = s_field_view.valid && s_field_view.last_area == g_GameArea.area_id;
        const int monotonic = s_field_view.valid && frame >= s_field_view.last_frame;
        const uint32_t dt = monotonic ? (frame - s_field_view.last_frame) : 0U;

        if (!same_area || !monotonic)
        {
            s_field_view.accum_x = 0.0;
            s_field_view.accum_y = 0.0;
            s_field_view.accum_yaw =
                (double)(g_AreaCamera.angle.vz & ANGLE_MASK) * (kFullTurn * kFixedScale);
        }
        AdvanceWeatherClock(env->region, dt, paused, has_camera, same_area);
        StoreWeatherCameraState(frame, has_camera);

        env->cam_x = (float)s_field_view.accum_x;
        env->cam_y = (float)s_field_view.accum_y;
        env->cam_yaw = (float)s_field_view.accum_yaw;
        env->clock_tick = s_field_view.clock_tick;
        env->area_id = (uint16_t)g_GameArea.area_id;
        env->light_atlas = FieldLightAtlas(g_GameArea.area_id, env->region);
        env->flags = bof3::FieldEnvironmentFlags(paused != 0);
    }

    enum : std::uint16_t
    {
        kBmagicChlorine = 0x149U, // magic009
        kBmagicSnap = 0x14CU, // magic013
        kBmagicDisembowel = 0x150U, // magic020
        kBmagicBonebreak = 0x151U, // magic021
        kBmagicCounter = 0x156U, // magic042
        kBmagicEvilEye = 0x158U, // magic044
        kBmagicDreamBreath = 0x15BU, // magic048
        kBmagicPollen = 0x15CU, // magic050
        kBmagicTornado = 0x164U, // magic059
        kBmagicIdentify = 0x165U, // magic060
        kBmagicSuddenDeath = 0x167U, // magic063
        kBmagicTsunami = 0x16AU, // magic066
        kBmagicInfluence = 0x16DU, // magic069
        kBmagicSilence = 0x17BU, // magic087
        kBmagicMolasses = 0x17CU, // magic088
        kBmagicCyclone = 0x186U, // magic100
        kBmagicTyphoon = 0x187U, // magic101
        kBmagicDeath = 0x18CU, // magic106
        kBmagicSleep = 0x18DU, // magic107
        kBmagicHypnotize = 0x18EU, // magic108
        kBmagicNoting = 0x192U, // magic113
        kBmagicUtmostAttack = 0x195U, // magic116
        kBmagicShadowBreath = 0x19EU, // magic126
        kBmagicVenom = 0x1A0U, // magic130
        kBmagicDoomBreath = 0x1A2U, // magic132
        kBmagicMightyChop = 0x1ABU, // magic154
        kBmagicGloom = 0x1ADU, // magic159
        kBmagicTimedBlow = 0x1AEU, // magic161
        kBmagicIntimidate = 0x1B5U, // magic173
        kBmagicTempest = 0x1BCU, // magic223
    };

    static constexpr std::array<uint32_t, 30> kNonLuminousBattleMagicModules = {
        // Targeting, scanning, mental, status, and taunt effects.
        kBmagicDreamBreath,
        kBmagicIdentify,
        kBmagicInfluence,
        kBmagicSilence,
        kBmagicSleep,
        kBmagicHypnotize,
        kBmagicNoting,
        kBmagicIntimidate,
        // Poison, gas, spores, and sticky/slowing effects.
        kBmagicChlorine,
        kBmagicPollen,
        kBmagicMolasses,
        kBmagicVenom,
        // Non-emitting wind and water effects.
        kBmagicTornado,
        kBmagicTsunami,
        kBmagicCyclone,
        kBmagicTyphoon,
        kBmagicTempest,
        // Darkness, shadow, curse, and death effects.
        kBmagicEvilEye,
        kBmagicSuddenDeath,
        kBmagicDeath,
        kBmagicShadowBreath,
        kBmagicDoomBreath,
        kBmagicGloom,
        // Physical strikes and stances.
        kBmagicSnap,
        kBmagicDisembowel,
        kBmagicBonebreak,
        kBmagicCounter,
        kBmagicUtmostAttack,
        kBmagicMightyChop,
        kBmagicTimedBlow,
    };

    static bool IsNonLuminousBattleMagicModule(uint32_t module_id)
    {
        const std::span<const uint32_t> table{kNonLuminousBattleMagicModules};
        return std::ranges::find(table, module_id) != table.end();
    }

    static bool ValidBattleScreenPos(int16_t x, int16_t y) noexcept
    {
        constexpr int16_t kMinBattleScreenX =
            static_cast<int16_t>(-(psx::kMaxWidescreenExtraCols + 64));
        constexpr int16_t kMaxBattleScreenX =
            static_cast<int16_t>(320 + psx::kMaxWidescreenExtraCols + 64);
        constexpr int16_t kMaxBattleScreenY = 260;
        return (x != 0 || y != 0) && x > kMinBattleScreenX && x < kMaxBattleScreenX && y > 0 &&
               y < kMaxBattleScreenY;
    }

    static bool IsFieldEnvironmentPaused() noexcept
    {
        return g_GameMode != GAME_MODE_FIELD ||
               ((g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) != 0) ||
               ((g_Game.walk_flags &
                 (AREA_WALK_MENU_ACTIVE | AREA_WALK_TRANSITION | AREA_WALK_MAP_LOADING)) != 0);
    }

    static bool IsAnyPartyMemberPoisoned() noexcept
    {
        return std::ranges::any_of(g_Game.members,
                                   [](const PartyMember& pm)
                                   {
                                       return (pm.header.flags & PARTY_MEMBER_FLAG_OCCUPIED) !=
                                                  0U &&
                                              (pm.chr.status & STATUS_KO) == 0U &&
                                              (pm.chr.status & STATUS_POISONED) != 0U;
                                   });
    }

    static MATRIX CopyVolatileMatrixLocal(const volatile MATRIX& src) noexcept
    {
        MATRIX out{};
        for (int r = 0; r < 3; ++r)
        {
            for (int c = 0; c < 3; ++c)
            {
                out.m[r][c] = src.m[r][c];
            }
            out.t[r] = src.t[r];
        }
        return out;
    }

    static float ComputeWorldPosViewZ(int32_t x_fixed, int32_t y_fixed, int32_t z_fixed) noexcept
    {
        const MATRIX m = CopyVolatileMatrixLocal(g_CameraMatrix);
        return bof3::ComputeViewZFromCameraRow(
            m.m[2][0], m.m[2][1], m.m[2][2], m.t[2], 1.0 / static_cast<double>(ONE),
            static_cast<double>(AREA_CELL_ORIGIN), static_cast<double>(ReadGeomScreen()), x_fixed,
            y_fixed, z_fixed);
    }

    static void PopulateFieldLeaderAura(FieldEnvironment* environment) noexcept
    {
        constexpr uint8_t kPoisonHint = 3U;
        const bool poisoned = IsAnyPartyMemberPoisoned();
        if (!poisoned)
        {
            return;
        }
        environment->combatants[0] = {
            .screen_x = environment->foot_x,
            .screen_y = environment->foot_y,
            .status_flags = static_cast<uint16_t>(STATUS_POISONED),
            .aura_flags = static_cast<uint16_t>(SceneAuraActive),
            .form_or_stat_hint = kPoisonHint,
            .surface = {},
            .view_z = environment->foot_view_z,
            .slot_id = 1U,
            .body_height_px = 30U,
            .clearance_px = 0U,
            .instance_key =
                0x1001U | (static_cast<uint32_t>(g_Game.members[0].chr.character_id) << 16U),
        };
        environment->combatant_count = 1U;
    }

    static SceneCamera FieldCamera()
    {
        constexpr float kRotationUnit = 1.0F / 4096.0F;
        const auto matrix = CopyVolatileMatrixLocal(g_CameraMatrix);
        SceneCamera camera{};
        if (matrix.m[0][0] == 0 && matrix.m[0][1] == 0 && matrix.m[0][2] == 0)
        {
            return camera;
        }
        camera.focus_depth = kFocusDepth + g_AreaCameraOffsetZ;
        camera.world_scale = kFieldFocal / kFocusDepth;
        // The field opens at a 45 degree yaw and a downward pitch of 682 angle units.
        constexpr double kRestYaw = ANGLE_45 * kFullTurn / ONE;
        constexpr double kRestPitch = 682.0 * kFullTurn / ONE;
        camera.air_basis[0] = static_cast<float>(std::cos(kRestYaw));
        camera.air_basis[1] = static_cast<float>(-std::sin(kRestYaw));
        camera.air_basis[2] = static_cast<float>(std::cos(kRestPitch));
        camera.air_basis[3] = static_cast<float>(std::sin(kRestPitch));
        for (int axis = 0; axis < 3; ++axis)
        {
            auto& row = camera.world_from_view[axis];
            for (int i = 0; i < 3; ++i)
            {
                row[i] = static_cast<float>(matrix.m[i][axis]) * kRotationUnit;
                row[3] -= row[i] * static_cast<float>(matrix.t[i]);
            }
        }
        // The dark surf shares its palette with the wreckage above the tide line.
        if (g_GameArea.area_id == AREA_ID_STEEL_BEACH)
        {
            camera.water_level = -160.0F;
            camera.water_tolerance = 16.0F;
        }
        return camera;
    }

    static const void* PopulateFieldEnvironment(FieldEnvironment* environment, bool world_menu_fade)
    {
        const PartyMember* leader = &g_Game.members[0];
        const int paused = IsFieldEnvironmentPaused();
        environment->region = bof3::FieldRegion();
        environment->frame = g_FrameCount;
        environment->active_bmagic_id = 0U;
        UpdateWeatherAndClock(environment, paused, !world_menu_fade);
        environment->camera = FieldCamera();
        if (environment->region == SceneMap)
        {
            environment->foot_view_z = 0.0F;
            return &g_GfxCurrentBuffer->ot[GFX_LAYER_SCENE_BACK];
        }
        environment->scenery_limits = bof3::FieldSceneryLimits(psx::WidescreenVisibleExtraCols());
        environment->foot_x = leader->screen_x.signed_value;
        environment->foot_y = leader->screen_y.signed_value;
        environment->foot_view_z =
            ValidBattleScreenPos(environment->foot_x, environment->foot_y)
                ? ComputeWorldPosViewZ(leader->pos.x.fixed, leader->pos.y.fixed,
                                       leader->pos.z.fixed)
                : 0.0F;
        environment->combatant_count = 0U;
        if (ValidBattleScreenPos(environment->foot_x, environment->foot_y))
        {
            environment->walking = !paused && leader->header.mode == 1 &&
                                   leader->header.step == 2 &&
                                   leader->u.field.mode.unsigned_value == 1;
            if (!paused)
            {
                PopulateFieldLeaderAura(environment);
            }
        }
        else
        {
            environment->walking = 0;
        }
        return &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
    }

    static uint16_t ComputeBattlerAuraFlags(uint8_t slot, uint32_t action_flags,
                                            uint32_t damage_flags, uint8_t focus_cnt,
                                            uint8_t med_cnt, const s8* stat_mults,
                                            uint8_t& out_hint) noexcept
    {
        constexpr uint8_t kExamineHint = 10U;
        constexpr uint8_t kLearningHint = 11U;
        out_hint = 0U;
        const uint8_t char_id =
            slot < BATTLE_PARTY_CHARACTERS_COUNT ? g_Game.members[slot].chr.character_id : 0U;
        auto aura = static_cast<uint16_t>(
            SceneAuraActive |
            bof3::ComputeBattlerFormAura(
                slot, action_flags, g_Battle.dragon_form, char_id, BATTLE_PARTY_CHARACTERS_COUNT,
                CHAR_ID_REI, BATTLER_ACTION_DRAGON_FORM,
                BATTLER_ACTION_CHARGING | BATTLER_ACTION_DRAGON_FORM_BERSERK, out_hint));
        if ((damage_flags & (BATTLER_DAMAGE_IMMUNE | BATTLER_DAMAGE_DEFENDING)) != 0U ||
            (action_flags & BATTLER_ACTION_DAMAGE_HALVED) != 0U)
        {
            aura |= SceneAuraWardBarrier;
        }
        const bool has_stance =
            focus_cnt > 0U || med_cnt > 0U ||
            (action_flags & (BATTLER_ACTION_POWER_BOOST | BATTLER_ACTION_MEDITATION |
                             BATTLER_ACTION_CHARGING | BATTLER_ACTION_ALWAYS_HITS)) != 0U ||
            (damage_flags &
             (BATTLER_DAMAGE_REPRISAL | BATTLER_DAMAGE_EXAMINING | BATTLER_DAMAGE_LEARNING)) != 0U;
        if (has_stance)
        {
            aura |= SceneAuraStanceFocus;
            if ((aura & SceneAuraDragonForm) == 0U &&
                (damage_flags & (BATTLER_DAMAGE_EXAMINING | BATTLER_DAMAGE_LEARNING)) != 0U)
            {
                out_hint =
                    (damage_flags & BATTLER_DAMAGE_LEARNING) != 0U ? kLearningHint : kExamineHint;
            }
        }
        if ((action_flags & BATTLER_ACTION_FIRE_RESIST_ZERO) != 0U)
        {
            aura |= SceneAuraVulnFire;
        }
        if ((action_flags & BATTLER_ACTION_HOLY_RESIST_ZERO) != 0U)
        {
            aura |= SceneAuraVulnCurse;
        }
        uint8_t stat_hint = 0U;
        aura |= bof3::ComputeBattlerStatAura(stat_mults, stat_hint);
        if ((aura & (SceneAuraDragonForm | SceneAuraWeretiger | SceneAuraStanceFocus)) == 0U)
        {
            out_hint = stat_hint;
        }
        return aura;
    }

    static bool IsActivePartyCombatant(const PartyMember& pm) noexcept
    {
        return (pm.header.flags & PARTY_MEMBER_FLAG_OCCUPIED) != 0U &&
               (pm.chr.status & STATUS_KO) == 0U &&
               ValidBattleScreenPos(pm.screen_x.signed_value, pm.screen_y.signed_value);
    }

    static bool IsActiveEnemyCombatant(const EnemyBattler& eb) noexcept
    {
        return (eb.header.flags & ACTOR_FLAG_IN_USE) != 0U && eb.type != GAME_NONE &&
               (eb.status & STATUS_KO) == 0U && ValidBattleScreenPos(eb.screen_x, eb.screen_y);
    }

    // The contest's floor belongs to the carrier sprite. Its standing,
    // lowered and collapsed frames share the same 78 by 38 stone slab.
    // The riders and the collision grid change elevation together.
    static void PopulateContestSurfaces(FieldEnvironment& field) noexcept
    {
        constexpr int kCoordScale = 1 << 16;
        constexpr int kStanding = 512;
        constexpr int kLowered = 320;
        constexpr int kCollapsed = 192;
        std::size_t slot = field.combatant_count;
        for (const EnemyBattler& enemy : g_BattleEnemyBattlers)
        {
            const auto id = enemy.enemy_id.byte.type;
            if ((id != ENEMY_ID_DODAI_1 && id != ENEMY_ID_DODAI_2) ||
                (enemy.header.flags & (ACTOR_FLAG_IN_USE | ACTOR_FLAG_HIDDEN)) !=
                    ACTOR_FLAG_IN_USE ||
                !ValidBattleScreenPos(enemy.screen_x, enemy.screen_y))
            {
                continue;
            }

            const auto x = enemy.pos.x.fixed;
            const auto y = enemy.pos.y.fixed;
            const auto height = Area_HeightSample(x, y);
            if (height != kStanding && height != kLowered && height != kCollapsed)
            {
                continue;
            }
            const float base = ComputeWorldPosViewZ(x, y, enemy.pos.z.fixed);
            const float top = ComputeWorldPosViewZ(x, y, height * kCoordScale);
            const float dz = base - top;
            if (top <= 0.0F || dz < 1.0F || dz > UINT8_MAX)
            {
                continue;
            }

            // Defeat removes a combatant, but the platform stays under its rider.
            // Spare visual slots hold scenery separately from the live roster.
            if (slot >= SCENE_MAX_BATTLE_COMBATANTS)
            {
                break;
            }
            const bool mirror =
                reinterpret_cast<const unsigned char*>(&enemy)[offsetof(Actor, mirror)] != 0;
            const int dx = height == kLowered ? 5 : 4;
            const int rise = height == kStanding ? 53 : (height == kLowered ? 33 : 20);
            field.combatants[slot] = {
                .screen_x = static_cast<int16_t>(enemy.screen_x + (mirror ? dx : -dx)),
                .screen_y = static_cast<int16_t>(enemy.screen_y - rise),
                .status_flags = 0U,
                .aura_flags = 0U,
                .form_or_stat_hint = 0U,
                .surface = {.half_width = 37,
                            .half_height = 18,
                            .depth_delta = static_cast<uint8_t>(std::lround(dz))},
                .view_z = base,
            };
            ++slot;
        }
    }

    static void PopulateBattleCombatants(FieldEnvironment* environment) noexcept
    {
        constexpr int kPartyStatSlotCount = 8;
        uint8_t out_count = 0U;
        for (uint8_t i = 0U; i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
        {
            const PartyMember& pm = g_Game.members[i];
            if (!IsActivePartyCombatant(pm))
            {
                continue;
            }
            s8 mults[kPartyStatSlotCount]{};
            for (int k = 0; k < kPartyStatSlotCount; ++k)
            {
                mults[k] = static_cast<s8>(pm.status.stat_multipliers[k]);
            }
            uint8_t hint = 0U;
            uint16_t aura = ComputeBattlerAuraFlags(i, pm.u.turn.action_flags.value,
                                                    pm.u.turn.damage_flags.value, pm.focus_counter,
                                                    pm.meditation_counter, mults, hint);
            if ((pm.chr.status & STATUS_REGEN_HALF) != 0U)
            {
                aura |= static_cast<uint16_t>(SceneAuraActive | SceneAuraRegen);
            }
            const float pm_vz =
                ComputeWorldPosViewZ(pm.pos.x.fixed, pm.pos.y.fixed, pm.pos.z.fixed);
            const uint8_t body_h = (aura & SceneAuraDragonForm) != 0U ? 42U : 30U;
            environment->combatants[out_count++] = {
                .screen_x = pm.screen_x.signed_value,
                .screen_y = pm.screen_y.signed_value,
                .status_flags = pm.chr.status,
                .aura_flags = aura,
                .form_or_stat_hint = static_cast<uint8_t>(hint & SceneCombatantHintMask),
                .surface = {},
                .view_z =
                    pm_vz > 0.0F ? pm_vz : bof3::FallbackDepthViewZ(static_cast<s16>(pm.depth)),
                .slot_id = static_cast<uint8_t>(1U + i),
                .body_height_px = body_h,
                .clearance_px = 0U,
                .instance_key = 0x2000U | static_cast<uint32_t>(i) |
                                (static_cast<uint32_t>(pm.chr.character_id) << 16U),
            };
        }
        for (uint8_t i = 0U; i < BATTLE_ENEMY_SLOT_COUNT && out_count < SCENE_MAX_BATTLE_COMBATANTS;
             ++i)
        {
            const EnemyBattler& eb = g_BattleEnemyBattlers[i];
            if (!IsActiveEnemyCombatant(eb))
            {
                continue;
            }
            uint8_t hint = 0U;
            uint16_t aura = ComputeBattlerAuraFlags(
                static_cast<uint8_t>(i + BATTLE_PARTY_CHARACTERS_COUNT), eb.turn.action_flags.value,
                eb.turn.damage_flags.value, eb.focus_counter, eb.meditation_counter,
                eb.stat_multipliers, hint);
            if ((eb.status & STATUS_REGEN_HALF) != 0U)
            {
                aura |= static_cast<uint16_t>(SceneAuraActive | SceneAuraRegen);
            }
            const float eb_vz =
                ComputeWorldPosViewZ(eb.pos.x.fixed, eb.pos.y.fixed, eb.pos.z.fixed);
            environment->combatants[out_count++] = {
                .screen_x = eb.screen_x,
                .screen_y = eb.screen_y,
                .status_flags = eb.status,
                .aura_flags = aura,
                .form_or_stat_hint =
                    static_cast<uint8_t>((hint & SceneCombatantHintMask) | SceneCombatantEnemyFlag),
                .surface = {},
                .view_z = eb_vz > 0.0F ? eb_vz : bof3::FallbackDepthViewZ(eb.depth),
                .slot_id = static_cast<uint8_t>(1U + BATTLE_PARTY_CHARACTERS_COUNT + i),
                .body_height_px = 34U,
                .clearance_px = 0U,
                .instance_key = 0x3000U | static_cast<uint32_t>(i) |
                                (static_cast<uint32_t>(eb.enemy_id.value) << 16U),
            };
        }
        environment->combatant_count = out_count;
        for (auto& scenery : std::span{environment->combatants}.subspan(out_count))
        {
            scenery.surface = {};
        }
        if (environment->area_id == AREA_ID_CONTEST_FIRST_FIGHT)
        {
            PopulateContestSurfaces(*environment);
        }
    }

    static uint16_t ResolveActiveAbilityId(uint32_t active_bmagic) noexcept
    {
        if (g_Battle.action_type == BATTLE_ACTION_ABILITY && g_Battle.action_id < ABILITY_COUNT)
        {
            return static_cast<uint16_t>(g_Battle.action_id);
        }
        return active_bmagic != 0U ? NativeActiveBattleMagicAbilityID() : 0U;
    }

    static uint16_t ResolveActiveElementMask(uint16_t active_ability_id) noexcept
    {
        if (active_ability_id != 0U && active_ability_id < ABILITY_COUNT)
        {
            const volatile Ability& ab = g_Abilities[active_ability_id];
            const uint32_t death_bit = (ab.ability_flags & ABILITY_ELEMENT_DEATH) != 0
                                           ? static_cast<uint32_t>(ELEM_DEATH)
                                           : 0U;
            return static_cast<uint16_t>(static_cast<uint32_t>(ab.element) | death_bit);
        }
        if (g_Battle.action_type == BATTLE_ACTION_ATTACK &&
            g_Battle.active_battler < BATTLE_PARTY_CHARACTERS_COUNT)
        {
            const uint8_t wid = g_Game.members[g_Battle.active_battler].chr.equip.weapon;
            if (wid < WEAPON_COUNT)
            {
                return static_cast<uint16_t>(g_Weapons[wid].element);
            }
        }
        return 0U;
    }

    static bool ResolveBattleTargetCenter(u8 selector, int16_t& out_x, int16_t& out_y) noexcept
    {
        int sum_x = 0;
        int sum_y = 0;
        int count = 0;
        if ((selector & BATTLE_TARGET_ENEMY_SIDE) != 0U)
        {
            for (const EnemyBattler& eb : g_BattleEnemyBattlers)
            {
                if (IsActiveEnemyCombatant(eb))
                {
                    sum_x += eb.screen_x;
                    sum_y += eb.screen_y;
                    ++count;
                }
            }
        }
        if ((selector & BATTLE_TARGET_PARTY_SIDE) != 0U)
        {
            for (const PartyMember& pm : g_Game.members)
            {
                if (IsActivePartyCombatant(pm))
                {
                    sum_x += pm.screen_x.signed_value;
                    sum_y += pm.screen_y.signed_value;
                    ++count;
                }
            }
        }
        if (count == 0)
        {
            return false;
        }
        out_x = static_cast<int16_t>(sum_x / count);
        out_y = static_cast<int16_t>(sum_y / count);
        return true;
    }

    static bool ResolveBattleSlotScreenPos(int slot, int16_t& out_x, int16_t& out_y) noexcept
    {
        if (slot == BATTLE_TARGET_PARTY_SIDE || slot == BATTLE_TARGET_ENEMY_SIDE ||
            slot == BATTLE_TARGET_BOTH_SIDES)
        {
            return ResolveBattleTargetCenter(static_cast<u8>(slot), out_x, out_y);
        }
        if (slot >= 0 && slot < BATTLE_PARTY_CHARACTERS_COUNT)
        {
            const PartyMember& pm = g_Game.members[slot];
            if (IsActivePartyCombatant(pm))
            {
                out_x = pm.screen_x.signed_value;
                out_y = pm.screen_y.signed_value;
                return true;
            }
            return false;
        }
        const int enemy_idx = slot - BATTLE_PARTY_CHARACTERS_COUNT;
        if (enemy_idx >= 0 && enemy_idx < BATTLE_ENEMY_SLOT_COUNT)
        {
            const EnemyBattler& eb = g_BattleEnemyBattlers[enemy_idx];
            if (IsActiveEnemyCombatant(eb))
            {
                out_x = eb.screen_x;
                out_y = eb.screen_y;
                return true;
            }
        }
        return false;
    }

    static bool ResolveFirstPartyCombatantPos(const FieldEnvironment& environment, int16_t& out_x,
                                              int16_t& out_y) noexcept
    {
        for (uint8_t i = 0U; i < environment.combatant_count; ++i)
        {
            const BattleCombatantVisual& c = environment.combatants[i];
            if ((c.form_or_stat_hint & SceneCombatantEnemyFlag) == 0U &&
                ValidBattleScreenPos(c.screen_x, c.screen_y))
            {
                out_x = c.screen_x;
                out_y = c.screen_y;
                return true;
            }
        }
        return false;
    }

    static void ResolveBattleFocusAnchors(FieldEnvironment* environment) noexcept
    {
        environment->active_actor_view_z = 0.0F;
        environment->target_actor_view_z = 0.0F;
        if (!ValidBattleScreenPos(environment->active_actor_x, environment->active_actor_y))
        {
            (void)ResolveFirstPartyCombatantPos(*environment, environment->active_actor_x,
                                                environment->active_actor_y);
        }
        if (ValidBattleScreenPos(environment->active_actor_x, environment->active_actor_y))
        {
            environment->battle_visual_flags |= SceneBattleVisActiveActor;
            const float vz = bof3::ResolveNearestCombatantViewZ(
                *environment, environment->active_actor_x, environment->active_actor_y);
            environment->active_actor_view_z =
                vz > 0.0F
                    ? vz
                    : bof3::FallbackDepthViewZ(static_cast<s16>(g_Battle.active_screen_depth));
        }
        if (ValidBattleScreenPos(environment->target_actor_x, environment->target_actor_y))
        {
            environment->battle_visual_flags |= SceneBattleVisTargetActor;
            const float vz = bof3::ResolveNearestCombatantViewZ(
                *environment, environment->target_actor_x, environment->target_actor_y);
            environment->target_actor_view_z =
                vz > 0.0F ? vz : bof3::FallbackDepthViewZ(g_Battle.target_screen_depth);
        }
    }

    // Battle commands cache panel positions. Whelp through Thunder Breath instead
    // use Battle_SetDragonBreathOffset at the caster's current projection.
    static void ResolveDragonBreathSource(FieldEnvironment& environment) noexcept
    {
        const auto form = g_Battle.dragon_form;
        const auto slot = g_Battle.active_battler;
        if (environment.active_ability_id < ABILITY_WHELP_BREATH ||
            environment.active_ability_id > ABILITY_THUNDER_BREATH ||
            slot >= BATTLE_PARTY_CHARACTERS_COUNT || form >= std::size(g_BattleDragonBreathGroups))
        {
            return;
        }
        const auto group = g_BattleDragonBreathGroups[form];
        const auto& actor = g_Game.members[slot];
        if (group >= std::size(g_BattleDragonBreathOffsets) || !IsActivePartyCombatant(actor))
        {
            return;
        }
        const auto& offsets = g_BattleDragonBreathOffsets[group].values;
        const auto& offset = offsets[actor.facing % std::size(offsets)];
        environment.active_actor_x = static_cast<int16_t>(actor.screen_x.signed_value + offset.vx);
        environment.active_actor_y = static_cast<int16_t>(actor.screen_y.signed_value + offset.vy);
    }

    static const void* PopulateBattleEnvironment(FieldEnvironment* environment)
    {
        constexpr u16 kActiveSpell = BATTLE_STATE_EFFECT_LOADING | BATTLE_STATE_AP_PAID;
        environment->frame = g_FrameCount;
        environment->region =
            psx::ReceivesSunlight(bof3::FieldRegion()) ? SceneOutdoorBattle : SceneBattle;
        UpdateWeatherAndClock(environment, 0, 1);
        // The encounter turn, walk-in and return scroll share the battle camera.
        // Only Battle_Update owns the overlay's combatants and spell records.
        if (g_GameEntrySubstate != kBattleUpdateStep)
        {
            return &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
        }
        // The effect overlay can remain resident through the results screen.
        // Battle_RunTurnEffect marks completion with EFFECT_PLAYING before unload.
        constexpr u8 kTurnEffectStep = 2;
        const bool spell_fx =
            g_Battle.phase.mode == BATTLE_MODE_TURNS && g_Battle.phase.step == kTurnEffectStep &&
            (g_Battle.action_type == BATTLE_ACTION_ABILITY ||
             g_Battle.action_type == BATTLE_ACTION_ITEM) &&
            (g_Battle.flags & (kActiveSpell | BATTLE_STATE_EFFECT_PLAYING)) == kActiveSpell;
        const uint32_t active_bmagic = spell_fx ? NativeActiveBattleMagicModuleID() : 0U;
        environment->active_bmagic_id = static_cast<uint16_t>(active_bmagic);
        // Command panels include character-specific offsets and can trail a lunge.
        // Prefer live feet, retaining script coordinates for non-combatant effects.
        if (!ResolveBattleSlotScreenPos(g_Battle.active_battler, environment->active_actor_x,
                                        environment->active_actor_y))
        {
            environment->active_actor_x = g_Battle.active_screen_x;
            environment->active_actor_y = g_Battle.active_screen_y;
        }
        // The damage cursor still names the previous hit during a cast and advances
        // through individual defenders during a side-wide effect.
        const u8 target = spell_fx ? g_Battle.target_selector : g_Battle.target;
        if (!ResolveBattleSlotScreenPos(target, environment->target_actor_x,
                                        environment->target_actor_y))
        {
            environment->target_actor_x = g_Battle.target_screen_x;
            environment->target_actor_y = g_Battle.target_screen_y;
        }
        environment->active_ability_id = spell_fx ? ResolveActiveAbilityId(active_bmagic) : 0U;
        environment->active_element_mask = ResolveActiveElementMask(environment->active_ability_id);
        uint8_t vis_flags = (g_Battle.boss_flags != 0U || g_Battle.boss_event_hook != nullptr)
                                ? SceneBattleVisBoss
                                : 0U;
        if (active_bmagic != 0U)
        {
            ResolveDragonBreathSource(*environment);
            if (IsNonLuminousBattleMagicModule(active_bmagic))
            {
                environment->flags |= SceneEnvFlagNoEffectLight;
            }
            else
            {
                vis_flags |= SceneBattleVisSpellActive;
            }
        }
        environment->battle_visual_flags = vis_flags;
        PopulateBattleCombatants(environment);
        ResolveBattleFocusAnchors(environment);
        return &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
    }

    bool QueryOrderingTableBuckets(const void* root, psx::OrderingTableBuckets* out)
    {
        if (!out || !g_GfxCurrentBuffer || root != &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP])
        {
            return false;
        }
        for (std::size_t i = 0; i < psx::kDrawBucketCount; ++i)
        {
            out->heads[i] = &g_GfxCurrentBuffer->ot[i];
        }
        out->valid = true;
        return true;
    }

    static const void* PopulateFishingEnvironment(FieldEnvironment* environment)
    {
        environment->region = SceneWater;
        environment->frame = g_FrameCount;
        environment->active_bmagic_id = 0U;
        UpdateWeatherAndClock(environment, 0, 0);
        environment->light_atlas = SceneAtlasFishing;
        return &g_GfxCurrentBuffer->ot[GFX_LAYER_BATTLE_SCENE];
    }

    static bool HasFieldPackets()
    {
        if (g_GfxBufferIndex >= GFX_BUFFER_COUNT)
        {
            return false;
        }
        // SYS_PrepareFrame seeds empty buckets with a link for this draw page.
        const auto submitted = [](int layer)
        {
            return g_GfxOTHeads[layer] &&
                   g_GfxOTHeads[layer] != &g_GfxLayerLinks[g_GfxBufferIndex][layer];
        };
        if ((g_GameArea.request_flags & AREA_LOAD_FLAG_WORLD_MAP) == 0)
        {
            return submitted(GFX_LAYER_FIELD_SCENE);
        }
        // Sea tiles also draw on the field layer when there is no backdrop gradient.
        return submitted(GFX_LAYER_BACKDROP) ||
               (IsSeaMap(g_GameArea.area_id) && submitted(GFX_LAYER_FIELD_SCENE));
    }

    static const void* PopulateGameplayEnvironment(FieldEnvironment* environment)
    {
        switch (g_GameMode)
        {
        case GAME_MODE_BATTLE:
            return PopulateBattleEnvironment(environment);
        case GAME_MODE_FISHING:
            return PopulateFishingEnvironment(environment);
        case GAME_MODE_NEW_GAME:
            return nullptr;
        default:
            break;
        }
        // Only a submitted map owns the camera and weather. Menu fades can
        // redraw that map while the camera and actors remain suspended.
        if (!HasFieldPackets())
        {
            return nullptr;
        }
        const bool menu = g_GameMode == GAME_MODE_MENU || g_GameMode == GAME_MODE_ABILITY_MENU ||
                          g_GameMode == GAME_MODE_SHISU;
        return PopulateFieldEnvironment(environment, menu);
    }

    int FieldViewportChanged(void)
    {
        return s_field_view.host_cols != psx::WidescreenHostExtraCols() ||
               s_field_view.visible_cols != psx::WidescreenVisibleExtraCols();
    }

    static void RefreshAreaCameraOnWidescreenChange() noexcept
    {
        if (!FieldViewportChanged())
        {
            return;
        }
        s_field_view.host_cols = psx::WidescreenHostExtraCols();
        s_field_view.visible_cols = psx::WidescreenVisibleExtraCols();
        const AreaMapBundle* bundle = AREA_MAP_BUNDLE;
        if (bundle != nullptr && bundle->width != 0U && bundle->height != 0U)
        {
            constexpr u8 kWidescreenRefreshFrames = 3U;
            if (g_AreaCameraRefreshCount < kWidescreenRefreshFrames)
            {
                g_AreaCameraRefreshCount = kWidescreenRefreshFrames;
            }
        }
    }

    static void PushEmitterRule(FieldEnvironment& env, int32_t page, int32_t clut, int32_t flags,
                                int32_t chroma_mode, int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                                float r, float g, float b, float gain, float p0 = 0.0F,
                                float p1 = 1.0F, float p2 = 0.0F, float p3 = 0.0F) noexcept
    {
        if (env.emitter_rule_count >= SCENE_MAX_EMITTER_RULES)
        {
            return;
        }
        SceneEmitterRule& dst = env.emitter_rules[env.emitter_rule_count++];
        dst.match[0] = page;
        dst.match[1] = clut;
        dst.match[2] = flags;
        dst.match[3] = chroma_mode;
        dst.uv_rect[0] = u0;
        dst.uv_rect[1] = v0;
        dst.uv_rect[2] = u1;
        dst.uv_rect[3] = v1;
        dst.emit[0] = r;
        dst.emit[1] = g;
        dst.emit[2] = b;
        dst.emit[3] = gain;
        dst.extra[0] = p0;
        dst.extra[1] = p1;
        dst.extra[2] = p2;
        dst.extra[3] = p3;
    }

    static void PushWaterRules(FieldEnvironment& env) noexcept
    {
        // Middle Sea translucent cloud pair overlay discard + water glint suppress.
        PushEmitterRule(env, 0x3B, 0x78CB, SceneRuleFlagFieldOnly | SceneRuleFlagOverlayDiscard,
                        SceneRuleChromaDirect, 0, 160, 127, 239, 0.0F, 0.0F, 0.0F, 0.0F);
        PushEmitterRule(env, 0x5B, 0x78CB, SceneRuleFlagFieldOnly | SceneRuleFlagOverlayDiscard,
                        SceneRuleChromaDirect, 0, 160, 127, 239, 0.0F, 0.0F, 0.0F, 0.0F);
        // The fountain, gorge and oasis share the tidal sheet over ordinary terrain.
        const bool sheet = env.region == SceneWater || env.light_atlas == SceneAtlasTidal ||
                           env.area_id == AREA_ID_WYNDIA_LOWER ||
                           env.area_id == AREA_ID_MAEKYSS_GORGE || env.area_id == AREA_ID_OASIS;
        PushEmitterRule(env, 0x7B, 0x78C6,
                        SceneRuleFlagFieldOnly | SceneRuleFlagRequireSemi |
                            SceneRuleFlagGlintSuppress | (sheet ? SceneRuleFlagWaterSheet : 0),
                        SceneRuleChromaDirect, 96, 16, 191, 63, 0.0F, 0.0F, 0.0F, 0.0F);
        // The bridge sky shares the river's blue ramp on another texture page.
        if (env.area_id == AREA_ID_CHECKPOINT_BRIDGE)
        {
            PushEmitterRule(env, 0x95, 0x7900,
                            SceneRuleFlagFieldOnly | SceneRuleFlagRequireOpaque |
                                SceneRuleFlagWaterSheet,
                            SceneRuleChromaDirect, 0, 0, -1, -1, 0.0F, 0.0F, 0.0F, 0.0F);
        }
    }

    static void PopulateSceneEmitterRulesAndBiome(FieldEnvironment& env) noexcept
    {
        env.emitter_rule_count = 0U;
        const bool battle = env.region == SceneBattle || env.region == SceneOutdoorBattle;
        const uint16_t atlas =
            env.region == SceneCamp ? static_cast<uint16_t>(SceneAtlasCamp) : env.light_atlas;

        // Font page and battle selection panel UI suppression rules.
        PushEmitterRule(env, 0x0F, -1, SceneRuleFlagPageMaskLow5 | SceneRuleFlagUiSuppress,
                        SceneRuleChromaDirect, 0, 0, -1, -1, 0.0F, 0.0F, 0.0F, 0.0F);
        if (battle)
        {
            PushEmitterRule(env, 0x1E, 0x7E81,
                            SceneRuleFlagPageMaskLow5 | SceneRuleFlagBattleOnly |
                                SceneRuleFlagUiSuppress,
                            SceneRuleChromaDirect, 0, 0, -1, -1, 0.0F, 0.0F, 0.0F, 0.0F);
        }
        else
        {
            // Field reactions share one atlas row. The opaque punctuation (0x8B) and
            // additive white fade (0xAB) sit over the actor without replacing its light mask.
            PushEmitterRule(env, 0x0B, 0x7C40,
                            SceneRuleFlagFieldOnly | SceneRuleFlagPageMaskLow5 |
                                SceneRuleFlagExactTexel | SceneRuleFlagOverlayDiscard,
                            SceneRuleChromaDirect, 0, 224, 47, 231, 0.0F, 0.0F, 0.0F, 0.0F);
            PushWaterRules(env);
        }

        // Chrysm crystal facets: hue-locked violet/amethyst glow via evalHueLockedCrystalEmission.
        if ((env.flags & SceneEnvFlagChrysm) != 0U)
        {
            for (int32_t clut = 0x78C3; clut <= 0x78C5; ++clut)
            {
                PushEmitterRule(env, 0x3B, clut,
                                SceneRuleFlagRequireSemi | SceneRuleFlagGlassFacet |
                                    SceneRuleFlagFlicker,
                                SceneRuleChromaCrystal, 0, 0, 223, 255, 1.0F, 1.0F, 1.0F, 0.42F,
                                0.25F, 0.74F, 0.052F);
            }
            PushEmitterRule(env, 0xBB, 0x7B00,
                            SceneRuleFlagRequireSemi | SceneRuleFlagGlassFacet |
                                SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 168, 0, 239, 47, 1.0F, 1.0F, 1.0F, 0.50F, 0.25F,
                            0.74F, 0.052F);
            if (!battle || atlas == SceneAtlasWhelp)
            {
                const float thr_chrysm = battle ? 0.52F : 0.45F;
                PushEmitterRule(env, 0x97, 0x7A00,
                                SceneRuleFlagRequireOpaque | SceneRuleFlagGlassFacet |
                                    SceneRuleFlagFlicker,
                                SceneRuleChromaCrystal, 0, 80, 255, 127, 1.0F, 1.0F, 1.0F,
                                thr_chrysm, 0.42F, 0.92F, 0.12F);
            }
        }

        if (!battle)
        {
            PushEmitterRule(env, 0x3B, 0x78C5,
                            SceneRuleFlagFieldOnly | SceneRuleFlagRequireSemi |
                                SceneRuleFlagExactBounds,
                            SceneRuleChromaSpellStrip, 224, 48, 255, 79, 1.0F, 1.0F, 1.0F, 0.72F,
                            0.12F, 0.48F, 0.0F);
        }
        // Active field atlas emitter rules (replacing hardcoded bof3_light_sources.slang ladders).
        const float thr = battle ? 0.72F : 0.62F;
        switch (atlas)
        {
        case SceneAtlasCamp:
            PushEmitterRule(env, 0x9B, 0x7A40,
                            SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds |
                                SceneRuleFlagFlicker,
                            SceneRuleChromaWick, 128, 216, 143, 255, 1.0F, 0.54F, 0.14F, 0.95F,
                            0.77F, 0.96F, 0.193F);
            PushEmitterRule(env, 0x97, 0x7980, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaWarmAmber, 144, 96, 159, 127, 1.0F, 0.62F, 0.20F, 0.38F,
                            0.75F, 0.96F, 0.193F);
            break;
        case SceneAtlasManor:
            PushEmitterRule(env, 0x9B, 0x7A40, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaWick, 64, 96, 80, 120, 1.0F, 0.63F, 0.21F, 0.90F, 0.45F,
                            0.88F, 0.211F);
            break;
        case SceneAtlasHearth:
        case SceneAtlasForge:
            PushEmitterRule(env, 0x95, 0x7A00, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWarmAmber, 160, 224, 175, 239, 1.0F, 0.65F, 0.25F,
                            thr + 0.21F, 0.73F, 0.95F, 0.34F);
            PushEmitterRule(env, 0x99, 0x7A00, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaWarmAmber, 96, 160, 127, 175, 1.0F, 0.62F, 0.20F, 0.38F,
                            0.75F, 0.96F, 0.193F);
            PushEmitterRule(env, 0x9B, -1, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWick, 128, 232, 143, 255, 1.0F, 0.55F, 0.21F, 0.95F,
                            0.66F, 0.94F, 0.0F);
            if (atlas == SceneAtlasForge)
            {
                PushEmitterRule(env, 0x99, 0x7A40, SceneRuleFlagRequireOpaque,
                                SceneRuleChromaMolten, 192, 176, 223, 191, 1.0F, 0.42F, 0.11F,
                                thr + 0.24F, 0.30F, 0.54F, 0.19F);
            }
            break;
        case SceneAtlasMagma:
            PushEmitterRule(env, 0x97, 0x7940, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                            128, 31, 159, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
            PushEmitterRule(env, 0x99, 0x7A00, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                            80, 31, 111, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
            PushEmitterRule(env, 0x99, 0x79C0, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                            80, 31, 111, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
            PushEmitterRule(env, 0x97, 0x7980, SceneRuleFlagRequireOpaque, SceneRuleChromaGreenLed,
                            0, 48, 143, 175, 0.62F, 1.0F, 0.57F, thr + 0.11F, 0.40F, 0.69F, 0.05F);
            PushEmitterRule(env, 0x9B, 0x7B00, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWick, 128, 232, 143, 255, 1.0F, 0.55F, 0.21F, 0.95F,
                            0.66F, 0.94F, 0.0F);
            break;
        case SceneAtlasVolcano:
            PushEmitterRule(env, 0x95, 0x7900, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten,
                            96, 160, 255, 191, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F,
                            0.19F);
            PushEmitterRule(env, 0x97, 0x7980, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                            0, 255, 255, 1.0F, 0.42F, 0.11F, thr + 0.24F, 0.34F, 0.63F, 0.19F);
            PushEmitterRule(env, 0x89, 0x7C80, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 80, 240, 207, 247, 1.0F, 1.0F, 1.0F, 0.45F,
                            0.28F, 0.82F, 0.08F);
            break;
        case SceneAtlasStation:
        case SceneAtlasSanctuary:
            PushEmitterRule(env, 0x97, 0x79C0, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaRedLed, 192, 112, 207, 127, 1.0F, 0.24F, 0.10F,
                            thr + 0.17F, 0.54F, 0.79F, 0.29F);
            PushEmitterRule(env, 0x97, 0x7940, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber, 64,
                            0, 111, 47, 1.0F, 0.60F, 0.22F, thr + 0.15F, 0.75F, 0.95F, 0.27F);
            PushEmitterRule(env, 0x99, 0x7B00, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber,
                            208, 64, 255, 79, 1.0F, 0.60F, 0.22F, thr + 0.15F, 0.75F, 0.95F, 0.27F);
            PushEmitterRule(env, 0x99, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 112,
                            48, 175, 91, 0.32F, 1.0F, 0.92F, thr + 0.09F, 0.42F, 0.71F, 0.17F);
            PushEmitterRule(env, 0x97, 0x79C0, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaCyanBlue, 0, 112, 15, 127, 0.20F, 0.91F, 1.0F,
                            thr + 0.14F, 0.50F, 0.92F, 0.14F);
            PushEmitterRule(env, 0x99, 0x7A80, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 64,
                            16, 79, 47, 0.20F, 0.91F, 1.0F, thr + 0.14F, 0.50F, 0.92F, 0.14F);
            PushEmitterRule(env, 0x95, 0x7900, SceneRuleFlagFieldOnly, SceneRuleChromaRedLed, 192,
                            0, 239, 47, 1.0F, 0.22F, 0.08F, thr + 0.11F, 0.60F, 0.92F, 0.25F);
            PushEmitterRule(env, 0x1B, 0x78C4, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaRedLed, 240, 0, 255, 15, 1.0F, 0.22F, 0.08F, thr + 0.11F,
                            0.60F, 0.92F, 0.25F);
            PushEmitterRule(env, 0xB9, 0x7AC0, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 0,
                            208, 175, 255, 0.34F, 1.0F, 0.54F, 0.81F, 0.55F, 0.86F, 0.14F);
            if (atlas == SceneAtlasSanctuary)
            {
                PushEmitterRule(env, 0x97, 0x7AC0, SceneRuleFlagFieldOnly, SceneRuleChromaHotPeak,
                                0, 192, 191, 223, 1.0F, 1.0F, 1.0F, thr + 0.18F, 0.885F, 0.97F,
                                0.0F);
            }
            break;
        case SceneAtlasDream:
            PushEmitterRule(env, 0x99, 0x7940, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 0,
                            144, 79, 255, 0.67F, 0.58F, 1.0F, thr + 0.075F, 0.70F, 0.96F, 0.0F);
            PushEmitterRule(env, 0x97, 0x7940, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 192,
                            96, 255, 175, 0.43F, 0.75F, 1.0F, thr + 0.11F, 0.62F, 0.98F, 0.12F);
            break;
        case SceneAtlasWhelp:
            // Area 002 Chrysm ore crates (page 0x95, clut 0x7900, uv [176..191, 224..255]) with
            // violet-only chroma gate (extra.w = 1.0) so wooden planks and rock emit zero.
            if (env.area_id == AREA_ID_DAUNA_MINE_WORKER)
            {
                PushEmitterRule(env, 0x95, 0x7900,
                                SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker |
                                    SceneRuleFlagExactTexel,
                                SceneRuleChromaCrystal, 176, 224, 191, 255, 1.0F, 1.0F, 1.0F, 0.44F,
                                0.08F, 0.26F, 0.01F, 1.0F);
            }
            else
            {
                PushEmitterRule(env, 0x95, 0x7900,
                                SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                                SceneRuleChromaCrystal, 176, 224, 191, 255, 1.0F, 1.0F, 1.0F, 0.40F,
                                0.10F, 0.35F, 0.04F);
            }
            PushEmitterRule(env, 0x97, 0x7980, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 64, 144, 95, 175, 1.0F, 1.0F, 1.0F, 0.46F,
                            0.42F, 0.92F, 0.12F, 1.0F);
            PushEmitterRule(env, 0x99, 0x7AC0, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 16, 0, 175, 127, 1.0F, 1.0F, 1.0F, 0.46F, 0.42F,
                            0.92F, 0.12F, 1.0F);
            PushEmitterRule(env, 0x99, 0x7A40, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 16, 0, 175, 127, 1.0F, 1.0F, 1.0F, 0.46F, 0.42F,
                            0.92F, 0.12F, 1.0F);
            break;
        case SceneAtlasLock:
        case SceneAtlasBridge:
            PushEmitterRule(env, 0x99, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 176,
                            32, 239, 79, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
            PushEmitterRule(env, 0x99, 0x7A80, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 128,
                            112, 143, 159, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
            PushEmitterRule(env, 0x99, 0x7A40, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 112,
                            0, 191, 159, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
            PushEmitterRule(env, 0x99, 0x7A00, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 176,
                            0, 207, 47, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
            PushEmitterRule(env, 0x97, 0x79C0, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 16,
                            240, 31, 255, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
            PushEmitterRule(env, 0x99, 0x7A80, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 208,
                            0, 223, 47, 0.32F, 0.72F, 1.0F, thr + 0.25F, 0.51F, 0.94F, 0.18F);
            PushEmitterRule(env, 0x99, 0x7A40, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 48,
                            144, 207, 223, 0.32F, 0.72F, 1.0F, thr + 0.25F, 0.51F, 0.94F, 0.18F);
            PushEmitterRule(env, 0x95, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaRedLed, 32, 0,
                            127, 111, 1.0F, 0.30F, 0.12F, thr + 0.12F, 0.39F, 0.79F, 0.05F);
            PushEmitterRule(env, 0x99, 0x7980, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWarmAmber, 128, 112, 143, 127, 1.0F, 0.69F, 0.30F,
                            thr + 0.085F, 0.69F, 0.93F, 0.20F);
            break;
        case SceneAtlasPlant:
            PushEmitterRule(env, 0xB5, 0x79C0,
                            SceneRuleFlagFieldOnly | SceneRuleFlagRequireSemi |
                                SceneRuleFlagFlicker | SceneRuleFlagGlassFacet,
                            SceneRuleChromaCrystal, 0, 224, 47, 255, 1.0F, 1.0F, 1.0F, 0.38F, 0.12F,
                            0.58F, 0.0F);
            break;
        case SceneAtlasAngelTower:
            PushEmitterRule(env, 0xB7, 0x7980, SceneRuleFlagFieldOnly | SceneRuleFlagRequireSemi,
                            SceneRuleChromaCyanBlue, 0, 0, 255, 95, 0.36F, 0.88F, 0.82F, 0.56F,
                            0.19F, 0.44F, 0.0F);
            break;
        case SceneAtlasWyndia:
            PushEmitterRule(env, 0x97, 0x7A40, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWarmAmber, 80, 48, 95, 63, 1.0F, 0.65F, 0.25F,
                            thr + 0.21F, 0.73F, 0.95F, 0.34F);
            PushEmitterRule(env, 0x9B, 0x7B00, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWick, 128, 232, 143, 255, 1.0F, 0.55F, 0.21F, 0.95F,
                            0.66F, 0.94F, 0.0F);
            PushEmitterRule(env, 0x89, 0x7C88, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 80, 232, 207, 239, 1.0F, 1.0F, 1.0F, 0.45F,
                            0.28F, 0.82F, 0.08F);
            break;
        case SceneAtlasTableLights:
            PushEmitterRule(env, 0x9B, -1, SceneRuleFlagFieldOnly, SceneRuleChromaWick, 128, 192,
                            207, 255, 1.0F, 0.55F, 0.21F, 0.95F, 0.66F, 0.94F, 0.0F);
            PushEmitterRule(env, 0x87, 0x7C08, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 80, 128, 207, 135, 1.0F, 1.0F, 1.0F, 0.45F,
                            0.28F, 0.82F, 0.08F);
            break;
        case SceneAtlasRelay:
            PushEmitterRule(env, 0x97, 0x7980, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaRedLed, 96, 32, 111, 47, 1.0F, 0.24F, 0.10F, thr + 0.17F,
                            0.54F, 0.79F, 0.29F);
            PushEmitterRule(env, 0x97, -1, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber, 160,
                            144, 175, 239, 1.0F, 0.65F, 0.25F, thr + 0.21F, 0.73F, 0.95F, 0.34F);
            PushEmitterRule(env, 0x99, -1, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber, 32,
                            224, 175, 255, 1.0F, 0.65F, 0.25F, thr + 0.21F, 0.73F, 0.95F, 0.34F);
            PushEmitterRule(env, 0x9B, -1, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWick, 128, 232, 143, 255, 1.0F, 0.55F, 0.21F, 0.95F,
                            0.66F, 0.94F, 0.0F);
            PushEmitterRule(env, 0x8B, 0x7C84, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 80, 240, 207, 247, 1.0F, 1.0F, 1.0F, 0.45F,
                            0.28F, 0.82F, 0.08F);
            PushEmitterRule(env, 0x8B, 0x7C80, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 80, 0, 207, 7, 1.0F, 1.0F, 1.0F, 0.45F, 0.28F,
                            0.82F, 0.08F);
            break;
        case SceneAtlasOilLamp:
            PushEmitterRule(env, 0x9B, 0x7A80, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                            SceneRuleChromaWick, 128, 232, 143, 255, 1.0F, 0.55F, 0.21F, 0.95F,
                            0.66F, 0.94F, 0.0F);
            break;
        case SceneAtlasMarket:
            PushEmitterRule(env, 0x9B, 0x79C0, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaWick, 80, 144, 192, 192, 1.0F, 0.65F, 0.29F, 0.90F,
                            0.27F, 0.58F, 0.211F);
            break;
        case SceneAtlasTidal:
            PushEmitterRule(env, 0x89, 0x7C84, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                            SceneRuleChromaCrystal, 80, 240, 207, 247, 1.0F, 1.0F, 1.0F, 0.45F,
                            0.28F, 0.82F, 0.08F);
            break;
        default:
            break;
        }

        // Battle spell atlas strips (replacing hardcoded spell_light_profiles.slang constants).
        if (battle)
        {
            PushEmitterRule(env, 0x3E, 0x7E80, SceneRuleFlagBattleOnly | SceneRuleFlagSpellAtlas,
                            SceneRuleChromaSpellStrip, 0, 0, 128, 255, 1.0F, 1.0F, 1.0F, 1.0F,
                            0.25F, 0.75F, 0.0F);
            PushEmitterRule(env, 0x3D, 0x7E82,
                            SceneRuleFlagBattleOnly | SceneRuleFlagExactBounds |
                                SceneRuleFlagSpellAtlas,
                            SceneRuleChromaSpellStrip, 8, 64, 40, 96, 1.0F, 1.0F, 1.0F, 0.58F,
                            0.32F, 0.85F, 0.0F);
            PushEmitterRule(env, 0x3D, 0x7E80,
                            SceneRuleFlagBattleOnly | SceneRuleFlagExactBounds |
                                SceneRuleFlagSpellAtlas,
                            SceneRuleChromaSpellStrip, 1, 1, 31, 31, 1.0F, 1.0F, 1.0F, 0.80F, 0.18F,
                            0.65F, 0.0F);
            PushEmitterRule(env, 0x3D, 0x7E81,
                            SceneRuleFlagBattleOnly | SceneRuleFlagExactBounds |
                                SceneRuleFlagSpellAtlas,
                            SceneRuleChromaSpellStrip, 1, 1, 31, 31, 1.0F, 1.0F, 1.0F, 0.80F, 0.18F,
                            0.65F, 0.0F);
            PushEmitterRule(env, 0xBD, 0x7E80, SceneRuleFlagBattleOnly | SceneRuleFlagSpellAtlas,
                            SceneRuleChromaSpellStrip, 64, 48, 192, 255, 1.0F, 1.0F, 1.0F, 0.75F,
                            0.36F, 0.85F, 0.0F);
            PushEmitterRule(env, 0x3D, 0x7880,
                            SceneRuleFlagBattleOnly | SceneRuleFlagExactBounds |
                                SceneRuleFlagSpellAtlas,
                            SceneRuleChromaSpellStrip, 0, 128, 32, 160, 1.0F, 1.0F, 1.0F, 0.88F,
                            0.16F, 0.68F, 0.0F);
        }

        // Per-biome water mask range, indoor key direction, and restrained Oklab grading.
        // Dark moody rooms (Angel Tower, Mines, Manor) retain exact zero Oklab lift.
        SceneBiomeGrade& bg = env.biome_grade;
        bg = {};
        const bool water_biome =
            env.region == SceneWater || atlas == SceneAtlasSea || atlas == SceneAtlasTidal;
        bg.water_mask_range[0] = water_biome ? 0.22F : 0.18F;
        bg.water_mask_range[1] = water_biome ? 0.075F : 0.055F;
        bg.water_mask_range[2] = water_biome ? 0.095F : 0.07F;
        bg.water_mask_range[3] = water_biome ? 0.35F : 0.0F;
        bg.sky_grade_params[0] = 1.0F;
        bg.sky_grade_params[1] = 0.0F;
        bg.sky_grade_params[2] = 0.25F;
        bg.sky_grade_params[3] = psx::ReceivesSunlight(env.region) ? 1.0F : 0.0F;
        bg.indoor_default_dir[0] = 0.32F;
        bg.indoor_default_dir[1] = 0.46F;
        bg.indoor_default_dir[2] = 0.80F;
        bg.indoor_default_dir[3] = psx::ReceivesSunlight(env.region) ? 0.0F : 1.0F;

        const bool tower =
            atlas == SceneAtlasAngelTower || (env.area_id >= AREA_ID_ANGEL_TOWER_OUTSIDE &&
                                              env.area_id <= AREA_ID_ANGEL_TOWER_GARR_FIGHT);
        if (tower || env.region == SceneMine || atlas == SceneAtlasWhelp)
        {
            // Preserve moody dark dungeon floors and Angel Tower seal-to-floor separation.
            bg.indoor_default_dir[0] = 0.18F;
            bg.indoor_default_dir[1] = 0.28F;
            bg.indoor_default_dir[2] = 0.94F;
        }
        else if (atlas == SceneAtlasManor)
        {
            // Grazing corridor key without auto-brightening unlit passages.
            bg.indoor_default_dir[0] = 0.42F;
            bg.indoor_default_dir[1] = 0.36F;
            bg.indoor_default_dir[2] = 0.83F;
        }
        else if (atlas == SceneAtlasPlant || atlas == SceneAtlasLock || atlas == SceneAtlasRelay ||
                 atlas == SceneAtlasStation || atlas == SceneAtlasSanctuary)
        {
            // Clean overhead industrial/architectural key preserving dark corridors between strips.
            bg.indoor_default_dir[0] = 0.22F;
            bg.indoor_default_dir[1] = 0.34F;
            bg.indoor_default_dir[2] = 0.91F;
        }
        else if (env.region == SceneWoods)
        {
            // Subtle dappled canopy contrast: restrained cool shadow, warm sunlit leaf highlight.
            bg.oklab_grade_shadow[0] = -0.004F;
            bg.oklab_grade_shadow[2] = -0.004F;
            bg.oklab_grade_shadow[3] = 0.65F;
            bg.oklab_grade_high[0] = 0.004F;
            bg.oklab_grade_high[2] = 0.005F;
            bg.oklab_grade_high[3] = 0.65F;
        }
        else if (env.region == SceneDesert || atlas == SceneAtlasVolcano ||
                 atlas == SceneAtlasForge || atlas == SceneAtlasMagma)
        {
            // Subtle warm low-bounce anchor without clipping bright sand.
            bg.oklab_grade_shadow[1] = 0.004F;
            bg.oklab_grade_shadow[2] = 0.005F;
            bg.oklab_grade_shadow[3] = 0.55F;
        }
        else if (env.region == SceneRoad || env.region == SceneOutdoor ||
                 atlas == SceneAtlasTableLights || atlas == SceneAtlasHearth)
        {
            // Crisp daylight separation with restrained warm highlight return.
            bg.oklab_grade_high[0] = 0.003F;
            bg.oklab_grade_high[2] = 0.003F;
            bg.oklab_grade_high[3] = 0.50F;
        }
        // Return warmth to painted midtones only, with a smaller shift in battle.
        if (!tower && atlas != SceneAtlasWhelp && atlas != SceneAtlasManor &&
            env.region != SceneMine && !water_biome)
        {
            bg.oklab_grade_mid[1] = 0.003F;
            bg.oklab_grade_mid[2] = 0.007F;
            bg.oklab_grade_mid[3] = battle ? 0.35F : 0.65F;
        }
        bg.valid = 1U;
    }

    const void* WorldEnd(const void* root, FieldEnvironment* environment)
    {
        if (!environment || !g_GfxCurrentBuffer ||
            root != &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP])
        {
            return nullptr;
        }
        // Only the main backdrop owns the viewport. Game_UpdateCampMenu is the
        // title/load frontend. An in-game camp is an ordinary area under Game_UpdateMain.
        const auto entry = g_SysThreads[0].entry;
        if (entry == SYS_StartFrontend || entry == Game_UpdateCampMenu)
        {
            if (s_field_view.valid)
            {
                ResetFieldEnvironmentCache();
            }
            environment->flags = SceneEnvFlagStandard4x3Scene;
            return nullptr;
        }
        if (entry != Game_UpdateMain || g_GameMode >= GAME_MODE_COUNT)
        {
            return nullptr;
        }
        RefreshAreaCameraOnWidescreenChange();
        const void* result = PopulateGameplayEnvironment(environment);
        if (result)
        {
            bof3::FrameBossStage(*environment);
            PopulateSceneEmitterRulesAndBiome(*environment);
            if (environment->region == SceneBattle || environment->region == SceneOutdoorBattle)
            {
                bof3::SubmitTailoredBattleAuras(*environment);
            }
            else
            {
                bof3::ResetTailoredAuraTracker();
            }
        }
        environment->flags |= SceneEnvFlagWidescreenScene;
        return result;
    }
} // extern "C"
