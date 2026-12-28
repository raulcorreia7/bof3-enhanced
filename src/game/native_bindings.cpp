#include "console/bus/arena.h"
#include "console/gpu/precision.h"
#include "console/gpu/video.h"
#include "game/field/combatant_visuals.h"
#include "game/hooks.h"

#include "base/math/endian.h"
#include "base/math/hash.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "scaling/formulas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

extern "C"
{
#include "console/gpu/scene.h"
#include "game/field/field_camera.h"
#include "game/field/world_state.h"
#include "game/game.h"
#include "game/port.h"
#include "game/state.h"

#include "area/area.h"
#include "area/map.h"
#include "battle/functions.h"
#include "battle/records.h"
#include "engine/area/map/map.h"
#include "engine/slus/slus.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "menu/gameui.h"
#include "menu/save_data.h"
#include "precision.h"
#include "qol/auto_battle.h"
#include "slus/data.h"
#include "slus/exports.h"
#include "sys/actor.h"
#include "sys/cd.h"
#include "sys/math.h"
#include "sys/sched.h"

#include <common/util.h>
#include <engine/emi/loader/emi.h>
#include <engine/party/item/item.h>
#include <engine/sys/boot/boot.h>
#include <engine/ui/menu/menu.h>
#include <engine/ui/text/text.h>
#include <game/ability.h>
#include <game/character.h>
#include <game/encoding.h>
#include <game/item.h>
#include <game/records.h>
#include <hooks/runtime.h>
#include <libgpu.h>
#include <libgte.h>
#include <libsnd.h>
#include <match/bss_aliases.h>
#include <menu/panel.h>
#include <platform/config.h>
#include <platform/mem.h>
#include <platform/native/mem.h>
#include <platform/native/types.h>
#include <scenario/flags.h>
#include <scenario/state.h>

    uint32_t NativeActiveBattleMagicModuleID(void);
    // NOLINTNEXTLINE(bugprone-reserved-identifier,readability-identifier-naming)
    extern BattleEffect g_BattleEffects__emi_battle_battle_03[BATTLE_EFFECT_COUNT];
    uint16_t NativeActiveBattleMagicAbilityID(void);

    constexpr unsigned kNibbleBits = 4U;
    constexpr std::size_t kSetupConditionBytes = 3U;
    constexpr std::size_t kQuadCornerCount = 4U;
    constexpr std::size_t kQuadCornerLast = kQuadCornerCount - 1U;
    constexpr unsigned kHalfWordBits = 16U;
    constexpr unsigned kOwnerAnchorWord = 3U;
    constexpr unsigned kOwnerFlagsWord = 4U;
    constexpr u32 kMaxWeatherFrameDelta = 8U;
    constexpr double kPitchScreenScale = 180.0;

    // A record may contain 0xff operands. Only an opcode at a record boundary
    // can terminate a stream. Carry any partial record into the next region.
    int SetupPartEndsStream(const u8* bytes, size_t size, size_t* offset)
    {
        while (*offset < size)
        {
            const u8 op = bytes[*offset];
            if (op == AREA_SETUP_CONTROL_STREAM_END)
            {
                return 1;
            }
            if (op < AREA_SETUP_CONTROL_IF)
            {
                *offset += s_ScriptOpcodeLengths[op >> kNibbleBits];
            }
            else if (op == AREA_SETUP_CONTROL_IF || op == AREA_SETUP_CONTROL_IF_NOT)
            {
                *offset += kSetupConditionBytes;
            }
            else if (op == AREA_SETUP_CONTROL_IF_CHAIN || op == AREA_SETUP_CONTROL_CHAIN_ELSE_IF ||
                     op == AREA_SETUP_CONTROL_SET_SCENARIO_ID_BYTE)
            {
                *offset += 2;
            }
            else
            {
                ++*offset;
            }
        }
        *offset -= size;
        return 0;
    }

    struct AreaRegionEntry
    {
        u16 area_id;
        SceneEnvironment region;
    };

    static constexpr AreaRegionEntry kAreaRegionTable[] = {
        {AREA_ID_YRAAL_WORLD_MAP, SceneMap},
        {AREA_ID_YRAAL_WORLD_MAP_BEFORE_NUE, SceneMap},
        {AREA_ID_WYNDIA_WORLD_MAP, SceneMap},
        {AREA_ID_MOMO_TOWER_WORLD_MAP, SceneMap},
        {AREA_ID_RHAPALA_WORLD_MAP, SceneMap},
        {AREA_ID_URKAN_TAPA_WORLD_MAP, SceneMap},
        {AREA_ID_DAUNA_WORLD_MAP, SceneMap},
        {AREA_ID_KOMBINAT_WORLD_MAP, SceneMap},
        {AREA_ID_DRAGNIER_WORLD_MAP, SceneMap},
        {AREA_ID_DAUNA_MINE_ADULT, SceneMine},
        {AREA_ID_DAUNA_MINE_WORKER, SceneMine},
        {AREA_ID_DAUNA_MINE_INTRO, SceneMine},
        {AREA_ID_DAUNA_MINE_WHELP, SceneMine},
        {AREA_ID_DAUNA_MINE_GARR, SceneMine},
        {AREA_ID_DAUNA_MINE_BAIS, SceneMine},
        {AREA_ID_DAUNA_MINE_ZOMBIE_DRAGON, SceneMine},
        {AREA_ID_DAUNA_MINE_NO_TEXT, SceneMine},
        {AREA_ID_NUE_CAVE, SceneMine},
        {AREA_ID_WYNDIA_CASTLE_BASEMENT, SceneMine},
        {AREA_ID_WYNDIAN_CATACOMBS, SceneMine},
        {AREA_ID_WYNDIA_BASEMENT_TELEPORTER, SceneMine},
        {AREA_ID_MOUNT_ZUBLO_EARLY, SceneMine},
        {AREA_ID_MOUNT_ZUBLO_GISSHAN, SceneMine},
        {AREA_ID_TIDAL_CAVES_ENTRANCE, SceneMine},
        {AREA_ID_TIDAL_CAVES_INNER, SceneMine},
        {AREA_ID_TIDAL_CAVES_INNER_TIDAL, SceneMine},
        {AREA_ID_DRAGNIER_ELDER_FIGHT, SceneMine},
        {AREA_ID_CEDAR_WOODS_BUNYAN, SceneWoods},
        {AREA_ID_CEDAR_WOODS_RYU_FOUND, SceneWoods},
        {AREA_ID_CEDAR_WOODS_BUNYAN_BEFORE_NUE, SceneWoods},
        {AREA_ID_CEDAR_WOODS_BEFORE_NUE, SceneWoods},
        {AREA_ID_SCRAMASAX_WOODS, SceneWoods},
        {AREA_ID_YGGDRASIL_MASTER, SceneWoods},
        {AREA_ID_YGGDRASIL_WYNDIA, SceneWoods},
        {AREA_ID_YGGDRASIL_KOMBINAT, SceneWoods},
        {AREA_ID_YRAAL_ROAD, SceneRoad},
        {AREA_ID_YRAAL_ROAD_BEFORE_NUE, SceneRoad},
        {AREA_ID_OGRE_ROAD, SceneRoad},
        {AREA_ID_EYGNOCK_ROAD, SceneRoad},
        {AREA_ID_CAMP_BEFORE_ANGEL_TOWER, SceneCamp},
        {AREA_ID_CAMP_ANGEL_TOWER, SceneCamp},
        {AREA_ID_CAMP_MORE, SceneCamp},
        {AREA_ID_CAMP_EVEN_MORE, SceneCamp},
        {AREA_ID_ADULT_CAMP, SceneCamp},
        {AREA_ID_DESERT_CAMP_FIRST, SceneCamp},
        {AREA_ID_DESERT_CAMP_SECOND, SceneCamp},
        {AREA_ID_DESERT_ENTRANCE_CAMP, SceneCamp},
        {AREA_ID_KOMBINAT_CAMP, SceneCamp},
        {AREA_ID_FISHING_YRAAL, SceneWater},
        {AREA_ID_FISHING_RHAPALA, SceneWater},
        {AREA_ID_FISHING_DAUNA, SceneWater},
        {AREA_ID_ZIG_BOAT, SceneWater},
        {AREA_ID_BOAT_FROM_JUNK_TOWN, SceneWater},
        {AREA_ID_BOAT_AFTER_BLACK_SHIP, SceneWater},
        {AREA_ID_ZIG_BOAT_ARRIVAL, SceneWater},
        {AREA_ID_BLACK_SHIP, SceneWater},
        {AREA_ID_MCNEIL, SceneOutdoor},
        {AREA_ID_MCNEIL_BEFORE_NUE, SceneOutdoor},
        {AREA_ID_FARM, SceneOutdoor},
        {AREA_ID_FARM_BEFORE_NUE, SceneOutdoor},
        {AREA_ID_MCNEIL_MANOR_AREA, SceneOutdoor},
        {AREA_ID_MCNEIL_MANOR_AREA_BEFORE_NUE, SceneOutdoor},
        {AREA_ID_YRAAL_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_SYN_CITY, SceneOutdoor},
        {AREA_ID_MOUNT_GLAUS, SceneOutdoor},
        {AREA_ID_MCNEIL_MANOR_COURTYARD, SceneOutdoor},
        {AREA_ID_MCNEIL_MANOR_ROOF, SceneOutdoor},
        {AREA_ID_YRAAL_BATTLEFIELD_BEFORE_NUE, SceneOutdoor},
        {AREA_ID_WYNDIA_LOWER, SceneOutdoor},
        {AREA_ID_WYNDIA_UPPER, SceneOutdoor},
        {AREA_ID_MOMO_TOWER_OUTSIDE, SceneOutdoor},
        {AREA_ID_MIKBA_CHECKPOINT, SceneOutdoor},
        {AREA_ID_RHAPALA_CHECKPOINT, SceneOutdoor},
        {AREA_ID_WYNDIA_HONEY_BALCONY, SceneOutdoor},
        {AREA_ID_MOMO_TOWER_TOP, SceneOutdoor},
        {AREA_ID_PLANT, SceneOutdoor},
        {AREA_ID_GENMEL, SceneOutdoor},
        {AREA_ID_MOUNT_MYRNEG, SceneOutdoor},
        {AREA_ID_DUMP, SceneOutdoor},
        {AREA_ID_ROCKET_LANDING, SceneOutdoor},
        {AREA_ID_RHAPALA_ENTRANCE, SceneOutdoor},
        {AREA_ID_JUNK_TOWN, SceneOutdoor},
        {AREA_ID_CHECKPOINT_BRIDGE, SceneOutdoor},
        {AREA_ID_MYGAS, SceneOutdoor},
        {AREA_ID_WYNDIA_CENTRAL_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_WYNDIA_EASTERN_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_MAEKYSS_GORGE, SceneOutdoor},
        {AREA_ID_MOUNT_LEVETT, SceneOutdoor},
        {AREA_ID_MOUNT_BOUMORE_SECOND, SceneOutdoor},
        {AREA_ID_RHAPALA_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_URKAN_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_URKAN_TAPA, SceneOutdoor},
        {AREA_ID_STEEL_BEACH, SceneOutdoor},
        {AREA_ID_LIGHTHOUSE_OUTSIDE, SceneOutdoor},
        {AREA_ID_CONTEST_OUTER, SceneOutdoor},
        {AREA_ID_CONTEST_FIRST_FIGHT, SceneOutdoor},
        {AREA_ID_CONTEST_GARR_FIGHT, SceneOutdoor},
        {AREA_ID_CONTEST_EMITAI_FIGHT, SceneOutdoor},
        {AREA_ID_ANGEL_TOWER_OUTSIDE, SceneOutdoor},
        {AREA_ID_BEYD_TRAINING, SceneOutdoor},
        {AREA_ID_RHAPALA_DOCK, SceneOutdoor},
        {AREA_ID_BEFORE_MOUNT_GLAUS, SceneOutdoor},
        {AREA_ID_BEFORE_MOUNT_GLAUS_BEFORE_NUE, SceneOutdoor},
        {AREA_ID_MOUNT_ZUBLO_ENTRANCE, SceneOutdoor},
        {AREA_ID_MOUNT_ZUBLO_ENTRANCE_ADULT, SceneOutdoor},
        {AREA_ID_MOUNT_BOUMORE_FIRST, SceneOutdoor},
        {AREA_ID_TIDAL_CAVES_OUTSIDE, SceneOutdoor},
        {AREA_ID_DAUNA_HILLS_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_GIOTTO, SceneOutdoor},
        {AREA_ID_CLIFF_GAIST, SceneOutdoor},
        {AREA_ID_STEEL_BEACH_MAP, SceneOutdoor},
        {AREA_ID_LOST_SHORE_BATTLEFIELD, SceneOutdoor},
        {AREA_ID_KOMBINAT_ARRIVAL, SceneOutdoor},
        {AREA_ID_STEEL_GRAVE, SceneOutdoor},
        {AREA_ID_MACHINE_GUILD_DOCK, SceneOutdoor},
        {AREA_ID_PARCH, SceneOutdoor},
        {AREA_ID_FACTORY_OUTSIDE, SceneOutdoor},
        {AREA_ID_FACTORY_OUTSIDE_SECOND, SceneOutdoor},
        {AREA_ID_DRAGNIER_SURFACE, SceneOutdoor},
        {AREA_ID_COLONY_OUTSIDE, SceneOutdoor},
        {AREA_ID_CONTAINER_YARD, SceneOutdoor},
        {AREA_ID_CAER_XHAN_LIFT_AREA, SceneOutdoor},
        {AREA_ID_CAER_XHAN_LIFT_RIDE, SceneOutdoor},
        {AREA_ID_CAER_XHAN_LOCK, SceneOutdoor},
        {AREA_ID_OASIS, SceneOutdoor},
        {AREA_ID_KOMBINAT, SceneOutdoor},
        {AREA_ID_EDEN_TEEPO_FIGHT, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_DOLPHIN, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_176, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_177, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_178, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_179, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_180, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_181, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_182, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_183, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_184, SceneOutdoor},
        {AREA_ID_FAIRY_VILLAGE_185, SceneOutdoor},
        {AREA_ID_DESERT_BATTLEFIELD, SceneDesert},
        {AREA_ID_DESERT_MANMO, SceneDesert},
        {AREA_ID_DESERT_OF_DEATH_MAP, SceneDesert},
    };

    static SceneEnvironment FieldRegion()
    {
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_WORLD_MAP)
        {
            return SceneMap;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_FISHING)
        {
            return SceneWater;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_FAIRY_VILLAGE)
        {
            return SceneOutdoor;
        }
        for (const AreaRegionEntry& entry : kAreaRegionTable)
        {
            if (entry.area_id == g_GameArea.area_id)
            {
                return entry.region;
            }
        }
        return SceneDefault;
    }

    using FieldWeatherState = struct FieldWeatherState
    {
        uint32_t last_frame;
        uint32_t clock_tick;
        u16 last_area;
        u8 had_camera;
        u8 valid;
        s32 scroll_x;
        s32 scroll_y;
        s32 cam_x;
        u32 cam_y;
        s32 cam_height;
        s16 off_x;
        s16 off_y;
        s16 yaw;
        s16 pitch;
        double accum_x;
        double accum_y;
        double accum_yaw;
    };

    static FieldWeatherState s_weather_state;

    static int RegionIsOutdoor(SceneEnvironment region)
    {
        return region == SceneWoods || region == SceneRoad || region == SceneDesert ||
               region == SceneOutdoor || region == SceneMap || region == SceneOutdoorBattle ||
               region == SceneWater;
    }

    static double WrapYaw(double yaw)
    {
        const double k_pi2 = 6.283185307179586;
        const double k_yaw_wrap_limit = k_pi2 * 512.0;
        const double k_yaw_wrap_step = k_pi2 * 256.0;
        while (yaw > k_yaw_wrap_limit)
        {
            yaw -= k_yaw_wrap_step;
        }
        while (yaw < -k_yaw_wrap_limit)
        {
            yaw += k_yaw_wrap_step;
        }
        return yaw;
    }

    static void AccumulateWeatherCameraMotion()
    {
        const double k_pi2 = 6.283185307179586;
        const double k_focal = 1000.0;
        const double k_default_depth = 4500.0;
        const double k_min_depth = 512.0;
        const double k_fixed_scale = 1.0 / 4096.0;
        const double k_scroll_to_gte = 1.0 / 512.0;
        const double k_max_world_step = 4096.0;
        // Camera_Update smoothly glides g_AreaCamera.x/y toward scroll_x/y; the Desert map
        // bypasses Camera_Update so track continuous 16.16 scroll_x/y there.
        const double dc_x = (double)(g_AreaCamera.x - s_weather_state.cam_x) * 0.5;
        const double dc_y = (double)(s32)(g_AreaCamera.y - s_weather_state.cam_y) * 0.5;
        const double ds_x =
            -(double)(g_AreaCamera.scroll_x.fixed - s_weather_state.scroll_x) * k_scroll_to_gte;
        const double ds_y =
            -(double)(g_AreaCamera.scroll_y.fixed - s_weather_state.scroll_y) * k_scroll_to_gte;
        const int use_scroll = g_GameArea.area_id == AREA_ID_DESERT_OF_DEATH_MAP;
        const double dx_w = use_scroll ? ds_x : dc_x;
        const double dy_w = use_scroll ? ds_y : dc_y;
        const double dz_w = (double)(g_AreaCamera.height - s_weather_state.cam_height) * 0.5;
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
                              (double)(g_AreaCameraOffsetX - s_weather_state.off_x);
        const double dcam_y = (m10 * dx_w) + (m11 * dy_w) + (m12 * dz_w) +
                              (double)(g_AreaCameraOffsetY - s_weather_state.off_y);
        // True target depth in Camera_Update is 0x1194 + offset_z (matrix.t[2] includes
        // the large rotated view origin offset and varies wildly with yaw/position).
        const double z = std::max(k_default_depth + (double)g_AreaCameraOffsetZ, k_min_depth);
        const double proj = k_focal / z;
        const int dyaw_u =
            ((g_AreaCamera.angle.vz - s_weather_state.yaw + ANGLE_180) & ANGLE_MASK) - ANGLE_180;
        const int dpitch_u =
            ((g_AreaCamera.angle.vx - s_weather_state.pitch + ANGLE_180) & ANGLE_MASK) - ANGLE_180;
        const double dyaw = (double)dyaw_u * (k_pi2 * k_fixed_scale);
        const double dpitch = (double)dpitch_u * (k_pi2 * k_fixed_scale);
        s_weather_state.accum_x += dcam_x * proj;
        s_weather_state.accum_y += dcam_y * proj + dpitch * kPitchScreenScale;
        s_weather_state.accum_yaw = WrapYaw(s_weather_state.accum_yaw + dyaw);
    }

    static void StoreWeatherCameraState(uint32_t frame, int has_camera)
    {
        s_weather_state.last_frame = frame;
        s_weather_state.last_area = g_GameArea.area_id;
        s_weather_state.had_camera = (u8)(has_camera != 0);
        s_weather_state.scroll_x = g_AreaCamera.scroll_x.fixed;
        s_weather_state.scroll_y = g_AreaCamera.scroll_y.fixed;
        s_weather_state.cam_x = g_AreaCamera.x;
        s_weather_state.cam_y = g_AreaCamera.y;
        s_weather_state.cam_height = g_AreaCamera.height;
        s_weather_state.off_x = g_AreaCameraOffsetX;
        s_weather_state.off_y = g_AreaCameraOffsetY;
        s_weather_state.yaw = g_AreaCamera.angle.vz;
        s_weather_state.pitch = g_AreaCamera.angle.vx;
        s_weather_state.valid = 1;
    }

    static uint8_t ComputeEnvironmentFlags(int paused)
    {
        uint8_t flags = SceneEnvFlagHasClock;
        if (paused != 0)
        {
            flags |= SceneEnvFlagPaused;
        }
        if (g_GameArea.area_id == AREA_ID_DAUNA_MINE_INTRO ||
            g_GameArea.area_id == AREA_ID_DAUNA_MINE_WHELP)
        {
            flags |= SceneEnvFlagChrysm;
        }
        return flags;
    }

    static void AdvanceWeatherClock(SceneEnvironment region, uint32_t dt, int paused,
                                    int has_camera, int same_area)
    {
        if (dt == 0U || dt > kMaxWeatherFrameDelta)
        {
            return;
        }
        if (RegionIsOutdoor(region) && !paused)
        {
            s_weather_state.clock_tick += dt;
        }
        if (has_camera && same_area && s_weather_state.had_camera)
        {
            AccumulateWeatherCameraMotion();
        }
    }

    static void UpdateWeatherAndClock(FieldEnvironment* env, int paused, int has_camera)
    {
        constexpr double kPi2 = 6.283185307179586;
        constexpr double kFixedScale = 1.0 / 4096.0;
        const uint32_t frame = g_FrameCount;
        const int same_area =
            s_weather_state.valid && s_weather_state.last_area == g_GameArea.area_id;
        const int monotonic = s_weather_state.valid && frame >= s_weather_state.last_frame;
        const uint32_t dt = monotonic ? (frame - s_weather_state.last_frame) : 0U;

        if (!same_area || !monotonic)
        {
            s_weather_state.accum_x = 0.0;
            s_weather_state.accum_y = 0.0;
            s_weather_state.accum_yaw =
                (double)(g_AreaCamera.angle.vz & ANGLE_MASK) * (kPi2 * kFixedScale);
        }
        AdvanceWeatherClock(env->region, dt, paused, has_camera, same_area);
        StoreWeatherCameraState(frame, has_camera);

        env->cam_x = (float)s_weather_state.accum_x;
        env->cam_y = (float)s_weather_state.accum_y;
        env->cam_yaw = (float)s_weather_state.accum_yaw;
        env->clock_tick = s_weather_state.clock_tick;
        env->area_id = (uint16_t)g_GameArea.area_id;
        env->flags = ComputeEnvironmentFlags(paused);
    }

    static unsigned s_field_owner_count;
    static u32 s_field_owners_frame;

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
        if (g_GameMode != GAME_MODE_FIELD)
        {
            return true;
        }
        return ((g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) != 0) ||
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

    static MATRIX CopyVolatileMatrix(const volatile MATRIX& src) noexcept;

    static float ComputeWorldPosViewZ(int32_t x_fixed, int32_t y_fixed, int32_t z_fixed) noexcept
    {
        const MATRIX m = CopyVolatileMatrix(g_CameraMatrix);
        return bof3::ComputeViewZFromCameraRow(
            m.m[2][0], m.m[2][1], m.m[2][2], m.t[2], 1.0 / static_cast<double>(ONE),
            static_cast<double>(AREA_CELL_ORIGIN), static_cast<double>(ReadGeomScreen()), x_fixed,
            y_fixed, z_fixed);
    }

    static void PopulateFieldLeaderAura(FieldEnvironment* environment) noexcept
    {
        constexpr uint8_t kChrysmOrPoisonHint = 3U;
        const bool poisoned = IsAnyPartyMemberPoisoned();
        const bool chrysm_room = (environment->flags & SceneEnvFlagChrysm) != 0U;
        if (!poisoned && !chrysm_room)
        {
            return;
        }
        environment->combatants[0] = {
            .screen_x = environment->foot_x,
            .screen_y = environment->foot_y,
            .status_flags = poisoned ? static_cast<uint16_t>(STATUS_POISONED) : uint16_t{0U},
            .aura_flags =
                static_cast<uint16_t>(SceneAuraActive | (poisoned ? 0U : SceneAuraStatBuff)),
            .form_or_stat_hint = kChrysmOrPoisonHint,
            .view_z = environment->foot_view_z,
        };
        environment->combatant_count = 1U;
    }

    static const void* PopulateFieldEnvironment(FieldEnvironment* environment, int world_menu_fade)
    {
        const PartyMember* leader = &g_Game.members[0];
        const int paused = IsFieldEnvironmentPaused();
        environment->region = FieldRegion();
        environment->frame = g_FrameCount;
        environment->active_bmagic_id = 0U;
        UpdateWeatherAndClock(environment, paused,
                              environment->region != SceneMap && !world_menu_fade);
        if (environment->region == SceneMap)
        {
            environment->foot_view_z = 0.0F;
            return &g_GfxCurrentBuffer->ot[GFX_LAYER_SCENE_BACK];
        }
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
            if (out_hint == 0U &&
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
        aura |= bof3::ComputeBattlerStatAura(stat_mults, out_hint);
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
            const uint16_t aura = ComputeBattlerAuraFlags(
                i, pm.u.turn.action_flags.value, pm.u.turn.damage_flags.value, pm.focus_counter,
                pm.meditation_counter, mults, hint);
            const float pm_vz =
                ComputeWorldPosViewZ(pm.pos.x.fixed, pm.pos.y.fixed, pm.pos.z.fixed);
            environment->combatants[out_count++] = {
                .screen_x = pm.screen_x.signed_value,
                .screen_y = pm.screen_y.signed_value,
                .status_flags = pm.chr.status,
                .aura_flags = aura,
                .form_or_stat_hint = static_cast<uint8_t>(hint & SceneCombatantHintMask),
                .view_z = pm_vz > 0.0F ? pm_vz : bof3::FallbackDepthViewZ(pm.depth),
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
            const uint16_t aura = ComputeBattlerAuraFlags(
                static_cast<uint8_t>(i + BATTLE_PARTY_CHARACTERS_COUNT), eb.turn.action_flags.value,
                eb.turn.damage_flags.value, eb.focus_counter, eb.meditation_counter,
                eb.stat_multipliers, hint);
            const float eb_vz =
                ComputeWorldPosViewZ(eb.pos.x.fixed, eb.pos.y.fixed, eb.pos.z.fixed);
            environment->combatants[out_count++] = {
                .screen_x = eb.screen_x,
                .screen_y = eb.screen_y,
                .status_flags = eb.status,
                .aura_flags = aura,
                .form_or_stat_hint =
                    static_cast<uint8_t>((hint & SceneCombatantHintMask) | SceneCombatantEnemyFlag),
                .view_z = eb_vz > 0.0F ? eb_vz : bof3::FallbackDepthViewZ(eb.depth),
            };
        }
        environment->combatant_count = out_count;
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

    static void SumActiveCombatantCoords(bool targets_enemies, int& sum_x, int& sum_y,
                                         int& count) noexcept
    {
        if (targets_enemies)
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
            return;
        }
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

    static void PopulateAoeTargetCentroid(FieldEnvironment* environment) noexcept
    {
        if (environment->active_ability_id == 0U || environment->active_ability_id >= ABILITY_COUNT)
        {
            return;
        }
        const volatile Ability& ab = g_Abilities[environment->active_ability_id];
        if ((ab.targeting_flags & ABILITY_TARGET_FLAG_ALL) == 0U ||
            ValidBattleScreenPos(environment->target_actor_x, environment->target_actor_y))
        {
            return;
        }
        const bool actor_is_party = g_Battle.active_battler < BATTLE_PARTY_CHARACTERS_COUNT;
        const bool targets_enemies = ((ab.targeting_flags & ABILITY_TARGET_FLAG_OPPONENT) != 0U)
                                         ? actor_is_party
                                         : !actor_is_party;
        int sum_x = 0;
        int sum_y = 0;
        int count = 0;
        SumActiveCombatantCoords(targets_enemies, sum_x, sum_y, count);
        if (count > 0)
        {
            environment->target_actor_x = static_cast<int16_t>(sum_x / count);
            environment->target_actor_y = static_cast<int16_t>(sum_y / count);
            environment->battle_visual_flags |= SceneBattleVisTargetActor;
        }
    }

    static bool ResolveBattleSlotScreenPos(int slot, int16_t& out_x, int16_t& out_y) noexcept
    {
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
        if (!ValidBattleScreenPos(environment->active_actor_x, environment->active_actor_y) &&
            !ResolveBattleSlotScreenPos(static_cast<int>(g_Battle.active_battler),
                                        environment->active_actor_x, environment->active_actor_y))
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
                vz > 0.0F ? vz : bof3::FallbackDepthViewZ(g_Battle.active_screen_depth);
        }
        PopulateAoeTargetCentroid(environment);
        if (!ValidBattleScreenPos(environment->target_actor_x, environment->target_actor_y))
        {
            (void)ResolveBattleSlotScreenPos(static_cast<int>(g_Battle.target),
                                             environment->target_actor_x,
                                             environment->target_actor_y);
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

    static const void* PopulateBattleEnvironment(FieldEnvironment* environment)
    {
        constexpr u16 kActiveSpell = BATTLE_STATE_EFFECT_LOADING | BATTLE_STATE_AP_PAID;
        environment->frame = g_FrameCount;
        environment->region = RegionIsOutdoor(FieldRegion()) ? SceneOutdoorBattle : SceneBattle;
        UpdateWeatherAndClock(environment, 0, 1);
        const bool spell_fx =
            (g_Battle.action_type == BATTLE_ACTION_ABILITY ||
             g_Battle.action_type == BATTLE_ACTION_ITEM) &&
            (g_Battle.flags & (kActiveSpell | BATTLE_STATE_EFFECT_PLAYING)) == kActiveSpell;
        const uint32_t active_bmagic = spell_fx ? NativeActiveBattleMagicModuleID() : 0U;
        environment->active_bmagic_id = static_cast<uint16_t>(active_bmagic);
        environment->active_actor_x = g_Battle.active_screen_x;
        environment->active_actor_y = g_Battle.active_screen_y;
        environment->target_actor_x = g_Battle.target_screen_x;
        environment->target_actor_y = g_Battle.target_screen_y;
        environment->active_ability_id = ResolveActiveAbilityId(active_bmagic);
        environment->active_element_mask = ResolveActiveElementMask(environment->active_ability_id);
        uint8_t vis_flags = (g_Battle.boss_flags != 0U || g_Battle.boss_event_hook != nullptr)
                                ? SceneBattleVisBoss
                                : 0U;
        if (active_bmagic != 0U)
        {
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

    static bool IsWorldBackdropRoot(const void* root)
    {
        return g_SysThreads[0].entry == Game_UpdateMain && g_GfxCurrentBuffer &&
               root == &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP];
    }

    static bool HasFieldFrame()
    {
        return ((g_FrameCount - s_field_owners_frame) <= 1U && s_field_owner_count > 0U) ||
               (Port_HasRecentFieldCameraFrame(g_FrameCount) != 0);
    }

    static bool IsMenuModeOverField()
    {
        return g_GameMode == GAME_MODE_MENU || g_GameMode == GAME_MODE_ABILITY_MENU ||
               g_GameMode == GAME_MODE_SHISU;
    }

    static bool IsFieldRenderMode()
    {
        switch (g_GameMode)
        {
        case GAME_MODE_FIELD:
        case GAME_MODE_MESSAGE:
        case GAME_MODE_CAMERA_LOOK:
        case GAME_MODE_SHOP:
        case GAME_MODE_SCENE_CAMERA:
        case GAME_MODE_AREA_LOAD:
            return true;
        default:
            return false;
        }
    }

    static const void* PopulateFishingEnvironment(FieldEnvironment* environment)
    {
        environment->region = SceneWater;
        environment->frame = g_FrameCount;
        environment->active_bmagic_id = 0U;
        UpdateWeatherAndClock(environment, 0, 0);
        return &g_GfxCurrentBuffer->ot[GFX_LAYER_BATTLE_SCENE];
    }

    static void ApplySceneAspectFlag(FieldEnvironment* environment) noexcept
    {
        if (environment == nullptr)
        {
            return;
        }
        const bool wide_gameplay =
            g_SysThreads[0].entry == Game_UpdateMain && g_GameMode != GAME_MODE_NEW_GAME;
        constexpr uint8_t kAspectMask =
            static_cast<uint8_t>(SceneEnvFlagWidescreenScene | SceneEnvFlagStandard4x3Scene);
        environment->flags = static_cast<uint8_t>(
            (environment->flags & ~kAspectMask) |
            (wide_gameplay ? SceneEnvFlagWidescreenScene : SceneEnvFlagStandard4x3Scene));
    }

    static int s_last_widescreen_host_extra_cols = -1;
    static int s_last_widescreen_present_extra_cols = -1;

    static void RefreshAreaCameraOnWidescreenChange() noexcept
    {
        const int host_extra_cols = psx::WidescreenHostExtraCols();
        const int present_extra_cols = psx::WidescreenVisibleExtraCols();
        if (host_extra_cols == s_last_widescreen_host_extra_cols &&
            present_extra_cols == s_last_widescreen_present_extra_cols)
        {
            return;
        }
        s_last_widescreen_host_extra_cols = host_extra_cols;
        s_last_widescreen_present_extra_cols = present_extra_cols;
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

    const void* WorldEnd(const void* root, FieldEnvironment* environment)
    {
        RefreshAreaCameraOnWidescreenChange();
        const void* result = nullptr;
        if (IsWorldBackdropRoot(root))
        {
            if (g_GameMode == GAME_MODE_FISHING)
            {
                result = PopulateFishingEnvironment(environment);
            }
            else
            {
                const int world_menu_fade =
                    IsMenuModeOverField() && g_GameEntrySubstate != 1 && HasFieldFrame();
                const int battle_transition =
                    g_GameMode == GAME_MODE_BATTLE && g_GameEntrySubstate != kBattleUpdateStep;
                if (IsFieldRenderMode() || world_menu_fade || battle_transition)
                {
                    result = PopulateFieldEnvironment(environment, world_menu_fade);
                }
                else if (g_GameMode == GAME_MODE_BATTLE)
                {
                    result = PopulateBattleEnvironment(environment);
                }
            }
        }
        ApplySceneAspectFlag(environment);
        return result;
    }

    // START panels park at x=-100 and x=320. Keep the wallpaper in the
    // extra columns, but clip the task list just as the original display did.
    static const void* s_panel_tail;
    static const void* s_panel_start;
    static u32 s_panel_frame;
    static u8 s_panel_buffer;

    void Port_UIPanelUpdateBegin(void)
    {
        s_panel_tail = g_GfxOTHeads[GFX_LAYER_UI];
    }

    void Port_UIPanelUpdateEnd(void)
    {
        if (g_GameMode == GAME_MODE_MENU)
        {
            s_panel_start = s_panel_tail && s_panel_tail != g_GfxOTHeads[GFX_LAYER_UI]
                                ? nextPrim(s_panel_tail)
                                : nullptr;
            s_panel_frame = g_FrameCount;
            s_panel_buffer = g_GfxBufferIndex;
        }
    }

    void MenuClip(const void* root, const void** begin, const void** end)
    {
        if (!g_GfxCurrentBuffer || root != &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP])
        {
            return;
        }
        if (g_GameMode == GAME_MODE_SHOP)
        {
            *begin = &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
        }
        else if (g_GameMode == GAME_MODE_MENU && s_panel_start &&
                 g_FrameCount - s_panel_frame <= 1U && s_panel_buffer == g_GfxBufferIndex)
        {
            *begin = s_panel_start;
        }
        else
        {
            return;
        }
        *end = &g_GfxCurrentBuffer->ot[GFX_LAYER_TOP];
    }

    enum : std::uint16_t
    {
        kFieldSurfaceTop = 1,
        kFieldSurfaceEastWall = 2,
        kFieldSurfaceSouthWall = 3,
        kFieldSurfaceRoleBits = 2,
        kFieldSurfaceTileBits = 2 * BYTE_WIDTH,
        kFieldOwnerCapacity = 2048,
        kFieldOwnerNameShift = 32,
    };

    using Projection = struct
    {
        PreciseVertex corners[kQuadCornerCount];
    };

    static Projection s_parts[kFieldOwnerCapacity];
    static unsigned s_part_count;

    // Presentation metadata only. The original actor clock and sprite packets
    // are authoritative and do not depend on a mounted offset track.
    struct SpriteSample
    {
        const u8* section;
        const u8* script;
        u16 pc;
        u16 cells;
        u8 delay;
        bool mirror;
        mutable uint64_t key;
    };

    using FieldOwner = struct FieldOwner
    {
        const u8* begin;
        const u8* end;
        u32 address;
        s16 anchor[2];
        float sub_x;
        float sub_y;
        float world_x;
        float world_y;
        float world_z;
        u8 has_world_pos;
        u8 anchored;
        u8 buffer;
        unsigned first_part;
        unsigned part_count;
        SpriteSample sample;
    };

    static u32 s_field_surfaces[DECOMP_CELL_STORAGE];
    static u32 s_field_surfaces_frame;
    static FieldOwner s_field_owners[kFieldOwnerCapacity];
    static u8 s_field_owner_open;

    enum : std::uint32_t
    {
        kPrimPageBytes = GFX_PRIM_PAGE_BYTES,
        kOwnerWords = 5U,
        kOwnerBytes = kOwnerWords * sizeof(u32)
    };

    // The three item panels draw the record returned by Item_GetRecord, including any
    // redirected table, immediately after the item sprite. A selected row can draw twice.
    static const u8* s_label_record;
    static u32 s_label_frame;
    static u16 s_label_key;

    u8* Port_HookItemRecord(s32 category, s32 id, u8* record)
    {
        s_label_record = record;
        s_label_frame = g_FrameCount;
        const auto group = static_cast<unsigned>(category) & BYTE_MASK;
        const auto slot = static_cast<unsigned>(id) & BYTE_MASK;
        s_label_key =
            group < ITEM_CATEGORY_COUNT ? static_cast<u16>((group << BYTE_WIDTH) | slot) : 0U;
        return record;
    }

    struct ItemIcon
    {
        const void* payload;
        u16 key;
    };

    // Selected rows can emit both a raised icon and a dimmed copy.
    constexpr unsigned kMaxItemIcons = 64U;
    static ItemIcon s_item_icons[kMaxItemIcons];
    static unsigned s_icon_count;
    static u32 s_icon_frame;
    static u8 s_icon_buffer;

    static void TagItemIcon(s16 x, s16 y, u16 key)
    {
        constexpr int kLabelOffset = 10;
        constexpr int kShopOffset = 3;
        constexpr u8 kIconRow = 248;
        constexpr u8 kSprite8 = 0x74;
        const auto* head = g_GfxOTHeads[GFX_LAYER_UI];
        if (!head || reinterpret_cast<uintptr_t>(head) + sizeof(SPRT_8) !=
                         reinterpret_cast<uintptr_t>(g_GfxPrimCursor))
        {
            return;
        }
        SPRT_8 icon{};
        memcpy(&icon, head, sizeof(icon));
        if (icon.code != kSprite8 || icon.v0 != kIconRow || icon.x0 + kLabelOffset != x ||
            (icon.y0 != y + 2 && icon.y0 != y + kShopOffset))
        {
            return;
        }
        if (s_icon_frame != g_FrameCount || s_icon_buffer != g_GfxBufferIndex)
        {
            s_icon_count = 0;
            s_icon_frame = g_FrameCount;
            s_icon_buffer = g_GfxBufferIndex;
        }
        if (s_icon_count < kMaxItemIcons)
        {
            const auto* payload = reinterpret_cast<const u8*>(head) + offsetof(SPRT_8, r0);
            s_item_icons[s_icon_count++] = {payload, key};
        }
    }

    void Port_HookTextDrawBegin(s16 x, s16 y, const u8* text)
    {
        if (s_label_key && text == s_label_record && s_label_frame == g_FrameCount)
        {
            TagItemIcon(x, y, s_label_key);
        }
    }

    u16 ItemIconPacketKey(const void* packet)
    {
        // SYS_Main submits the order table after advancing the frame counter.
        if (g_FrameCount - s_icon_frame <= 1U && s_icon_buffer == g_GfxBufferIndex)
        {
            for (unsigned i = 0; i < s_icon_count; ++i)
            {
                if (s_item_icons[i].payload == packet)
                {
                    return s_item_icons[i].key;
                }
            }
        }
        return 0;
    }

    size_t CaptureOwners(u8* out)
    {
        const size_t bytes = sizeof(u32) + (static_cast<size_t>(s_field_owner_count) * kOwnerBytes);
        if (out)
        {
            const auto base = (uintptr_t)GFX_PRIM_BUFFER_START(0);
            memcpy(out, &s_field_owners_frame, sizeof(u32));
            for (unsigned i = 0; i < s_field_owner_count; ++i)
            {
                const FieldOwner* owner = &s_field_owners[i];
                const u32 words[kOwnerWords] = {
                    (u32)((uintptr_t)owner->begin - base),
                    (u32)((uintptr_t)owner->end - base),
                    owner->address,
                    (u16)owner->anchor[0] | ((u32)(u16)owner->anchor[1] << 16),
                    owner->anchored,
                };
                memcpy(out + sizeof(u32) + (static_cast<size_t>(i) * kOwnerBytes), words,
                       sizeof(words));
            }
        }
        return bytes;
    }

    void RestoreOwners(const u8* data, size_t bytes)
    {
        Port_ClearFieldCameraFrame();
        s_panel_start = nullptr;
        s_icon_count = 0;
        s_label_key = 0;
        if (bytes < sizeof(u32) || (bytes - sizeof(u32)) % kOwnerBytes != 0)
        {
            return;
        }
        const size_t count = (bytes - sizeof(u32)) / kOwnerBytes;
        if (count > kFieldOwnerCapacity)
        {
            return;
        }
        const u8* base = GFX_PRIM_BUFFER_START(0);
        s_field_owner_count = 0;
        u32 previous = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            u32 words[kOwnerWords];
            memcpy(words, data + sizeof(u32) + (static_cast<size_t>(i) * kOwnerBytes),
                   sizeof(words));
            if (words[0] < previous || words[0] >= words[1] || words[1] > 2 * kPrimPageBytes)
            {
                return;
            }
            previous = words[1];
            s_field_owners[i] = (FieldOwner){
                .begin = base + words[0],
                .end = base + words[1],
                .address = words[2],
                .anchor = {(s16)words[kOwnerAnchorWord],
                           (s16)(words[kOwnerAnchorWord] >> kHalfWordBits)},
                .sub_x = 0.0F,
                .sub_y = 0.0F,
                .world_x = 0.0F,
                .world_y = 0.0F,
                .world_z = 0.0F,
                .has_world_pos = 0U,
                .anchored = words[kOwnerFlagsWord] != 0,
                .buffer = (u8)(words[0] / kPrimPageBytes),
                .sample = {},
            };
        }
        memcpy(&s_field_owners_frame, data, sizeof(u32));
        s_field_owner_count = (unsigned)count;
    }

    static void NameFieldSurface(unsigned slot, const AreaCell* cell, u32 role)
    {
        if (slot != 0 && slot < DECOMP_CELL_STORAGE)
        {
            const u32 tile = ((u32)cell->tile_x << BYTE_WIDTH) | cell->tile_y;
            if (tile != 0U)
            {
                s_field_surfaces[slot] = (tile << kFieldSurfaceRoleBits) | role;
            }
        }
    }

    static void NameFieldSurfaces()
    {
        memset(s_field_surfaces, 0, sizeof(s_field_surfaces));
        for (auto& row_cells : g_AreaCells)
        {
            for (const AreaCell& cell : row_cells)
            {
                const unsigned slot = cell.prim_slot & AREA_CELL_PRIM_MASK;
                if (slot != 0 && slot < DECOMP_CELL_STORAGE)
                {
                    NameFieldSurface(slot, &cell, kFieldSurfaceTop);
                    NameFieldSurface(g_AreaCellPrims[slot][1].pad1, &cell, kFieldSurfaceEastWall);
                    NameFieldSurface(g_AreaCellPrims[slot][1].pad2, &cell, kFieldSurfaceSouthWall);
                }
            }
        }
    }

    static void BeginFieldOwner(const void* owner, int anchored, int x, int y)
    {
        FieldOwner* entry;
        if (s_field_owners_frame != g_FrameCount)
        {
            s_field_owners_frame = g_FrameCount;
            s_field_owner_count = 0;
            s_part_count = 0;
        }
        const u32 address = PSX_GUEST_ADDR(owner);
        s_field_owner_open = address != 0 && s_field_owner_count < kFieldOwnerCapacity;
        if (!s_field_owner_open)
        {
            return;
        }
        entry = &s_field_owners[s_field_owner_count];
        entry->begin = g_GfxPrimCursor;
        entry->address = address;
        entry->anchor[0] = (s16)x;
        entry->anchor[1] = (s16)y;
        entry->sub_x = 0.0F;
        entry->sub_y = 0.0F;
        entry->world_x = 0.0F;
        entry->world_y = 0.0F;
        entry->world_z = 0.0F;
        entry->has_world_pos = 0U;
        entry->anchored = (u8)anchored;
        entry->buffer = g_GfxBufferIndex;
        entry->first_part = s_part_count;
        entry->part_count = 0;
        entry->sample = {};
    }

    static double TransformCameraRow(const MATRIX& m, int row, double vx, double vy, double vz)
    {
        constexpr double kInvOne = 1.0 / static_cast<double>(ONE);
        return static_cast<double>(m.t[row]) +
               (((static_cast<double>(m.m[row][0]) * vx) + (static_cast<double>(m.m[row][1]) * vy) +
                 (static_cast<double>(m.m[row][2]) * vz)) *
                kInvOne);
    }

    static void ActorWorldPosition(const Actor* sprite, double& out_vx, double& out_vy,
                                   double& out_vz) noexcept
    {
        constexpr auto kOrigin = static_cast<double>(AREA_CELL_ORIGIN);
        constexpr double kXyScale = 1.0 / 512.0;
        constexpr double kZScale = -1.0 / 131072.0;
        out_vx = (static_cast<double>(sprite->pos.x.fixed) * kXyScale) - kOrigin;
        out_vy = (static_cast<double>(sprite->pos.y.fixed) * kXyScale) - kOrigin;
        out_vz = static_cast<double>(sprite->pos.z.fixed) * kZScale;
    }

    static MATRIX CopyVolatileMatrix(const volatile MATRIX& src) noexcept
    {
        constexpr int kAxisCount = 3;
        MATRIX dst{};
        for (int r = 0; r < kAxisCount; ++r)
        {
            for (int c = 0; c < kAxisCount; ++c)
            {
                dst.m[r][c] = src.m[r][c];
            }
            dst.t[r] = src.t[r];
        }
        return dst;
    }

    static bool ProjectActorToScreen(const Actor* sprite, double& out_fx, double& out_fy)
    {
        const MATRIX m = CopyVolatileMatrix(g_CameraMatrix);
        int32_t cx = 0;
        int32_t cy = 0;
        ReadGeomOffset(&cx, &cy);
        const auto focal = static_cast<double>(ReadGeomScreen());
        if (focal <= 0.0)
        {
            return false;
        }
        constexpr double kCenter = 0.5;
        double vx = 0.0;
        double vy = 0.0;
        double vz = 0.0;
        ActorWorldPosition(sprite, vx, vy, vz);
        const double view_z = TransformCameraRow(m, 2, vx, vy, vz);
        if (view_z <= focal * kCenter)
        {
            return false;
        }
        out_fx = (static_cast<double>(cx) - kCenter) +
                 (TransformCameraRow(m, 0, vx, vy, vz) * focal / view_z);
        out_fy = (static_cast<double>(cy) - kCenter) +
                 (TransformCameraRow(m, 1, vx, vy, vz) * focal / view_z);
        return true;
    }

    static void ComputeSpriteSubpixel(const Actor* sprite, float* out_x, float* out_y)
    {
        *out_x = 0.0F;
        *out_y = 0.0F;
        constexpr unsigned kOffscreenActorFlag = 8U;
        if ((sprite->active_flags & kOffscreenActorFlag) != 0U)
        {
            return;
        }
        double fx = 0.0;
        double fy = 0.0;
        if (!ProjectActorToScreen(sprite, fx, fy))
        {
            return;
        }
        constexpr double kMaxResidual = 1.5;
        constexpr double kSubpixelGrid = 16.0;
        const auto sx = static_cast<double>(static_cast<s16>(sprite->screen_x));
        const auto sy = static_cast<double>(sprite->screen_y);
        if (std::isfinite(fx) && std::isfinite(fy) && std::fabs(fx - sx) < kMaxResidual &&
            std::fabs(fy - sy) < kMaxResidual)
        {
            *out_x = static_cast<float>(std::round((fx - sx) * kSubpixelGrid) / kSubpixelGrid);
            *out_y = static_cast<float>(std::round((fy - sy) * kSubpixelGrid) / kSubpixelGrid);
        }
    }

    // NOLINTNEXTLINE(readability-identifier-naming)
    void Port_BeginFieldSprite(const void* actor)
    {
        const auto* sprite = static_cast<const Actor*>(actor);
        BeginFieldOwner(actor, 1, sprite->screen_x, sprite->screen_y);
        if (s_field_owner_open)
        {
            FieldOwner* entry = &s_field_owners[s_field_owner_count];
            constexpr unsigned kOffscreenActorFlag = 8U;
            if ((sprite->active_flags & kOffscreenActorFlag) == 0U)
            {
                double wx = 0.0;
                double wy = 0.0;
                double wz = 0.0;
                ActorWorldPosition(sprite, wx, wy, wz);
                entry->world_x = static_cast<float>(wx);
                entry->world_y = static_cast<float>(wy);
                entry->world_z = static_cast<float>(wz);
                entry->has_world_pos = 1U;
            }
            if (psx::PrecisionEnabled())
            {
                ComputeSpriteSubpixel(sprite, &entry->sub_x, &entry->sub_y);
            }
        }
        // Only ordinary party-bank actors. Offscreen render-to-texture actors
        // and area scripts have different data layouts.
        constexpr unsigned kBankAndOffscreen = 9;
        if (s_field_owner_open && (sprite->active_flags & kBankAndOffscreen) == 1)
        {
            s_field_owners[s_field_owner_count].sample = {
                static_cast<const u8*>(sprite->sprite_section),
                sprite->script,
                sprite->script_pc,
                sprite->frame_cells,
                sprite->anim_delay,
                sprite->mirror != 0,
                0};
        }
    }

    // NOLINTNEXTLINE(readability-identifier-naming)
    void Port_BeginFieldModel(const void* owner)
    {
        BeginFieldOwner(owner, 0, 0, 0);
    }

    // NOLINTNEXTLINE(readability-identifier-naming)
    void Port_EndFieldDraw(void)
    {
        FieldOwner* entry = &s_field_owners[s_field_owner_count];
        if (s_field_owner_open && entry->begin != g_GfxPrimCursor)
        {
            entry->end = g_GfxPrimCursor;
            s_field_owner_count++;
        }
        s_field_owner_open = 0;
    }

    static const FieldOwner* FindFieldOwner(const u8* packet)
    {
        unsigned first = 0;
        const int frame_ok =
            s_field_owners_frame == g_FrameCount || s_field_owners_frame + 1 == g_FrameCount;
        unsigned count = frame_ok ? s_field_owner_count : 0;
        while (count != 0)
        {
            const unsigned half = count / 2;
            const FieldOwner* entry = &s_field_owners[first + half];
            if (packet < entry->begin)
            {
                count = half;
            }
            else if (packet >= entry->end)
            {
                first += half + 1;
                count -= half + 1;
            }
            else
            {
                return entry->buffer == g_GfxBufferIndex ? entry : nullptr;
            }
        }
        return nullptr;
    }

    static void RefreshFieldSurfaces()
    {
        if (s_field_surfaces_frame != g_FrameCount)
        {
            s_field_surfaces_frame = g_FrameCount;
            NameFieldSurfaces();
        }
    }

    static u32 FieldSurface(const void* packet)
    {
        const uintptr_t offset = (uintptr_t)packet - (uintptr_t)g_AreaCellPrims;
        if (offset >= sizeof(g_AreaCellPrims))
        {
            return 0;
        }
        RefreshFieldSurfaces();
        return s_field_surfaces[offset / sizeof(g_AreaCellPrims[0])];
    }

    static Projection s_surfaces[DECOMP_CELL_STORAGE][2];
    static const Projection* s_top;
    static u16 s_surface_heads[DECOMP_CELL_STORAGE];
    static u16 s_surface_next[DECOMP_CELL_STORAGE];
    static u32 s_index_frame;
    static int s_index_buffer = -1;

    static unsigned SurfaceBucket(u32 packed)
    {
        return (packed ^ (packed >> kHalfWordBits)) % DECOMP_CELL_STORAGE;
    }

    static void IndexSurfaces(u8 buffer)
    {
        if (s_index_frame == g_FrameCount && std::cmp_equal(s_index_buffer, buffer))
        {
            return;
        }
        RefreshFieldSurfaces();
        memset(s_surface_heads, 0, sizeof(s_surface_heads));
        for (unsigned slot = 1; slot < DECOMP_CELL_STORAGE; ++slot)
        {
            if (s_field_surfaces[slot])
            {
                const PreciseVertex* first = s_surfaces[slot][buffer].corners;
                if (!first->source)
                {
                    continue;
                }
                const unsigned bucket = SurfaceBucket(first->packed);
                s_surface_next[slot] = s_surface_heads[bucket];
                s_surface_heads[bucket] = (u16)slot;
            }
        }
        s_index_frame = g_FrameCount;
        s_index_buffer = buffer;
    }

    static size_t SurfaceOffset(const void* packet)
    {
        return (uintptr_t)packet - (uintptr_t)g_AreaCellPrims;
    }

    static Projection* ProjectionAt(size_t offset)
    {
        return &s_surfaces[offset / sizeof(g_AreaCellPrims[0])][(offset / sizeof(POLY_FT4)) % 2];
    }

    static void RecordPart(const void* first, const PreciseVertex* screen)
    {
        if (!s_field_owner_open || s_part_count >= kFieldOwnerCapacity)
        {
            return;
        }
        FieldOwner* owner = &s_field_owners[s_field_owner_count];
        const size_t offset = (uintptr_t)first - (uintptr_t)owner->begin;
        if (!owner->anchored &&
            offset == owner->part_count * sizeof(POLY_FT4) + offsetof(POLY_FT4, x1) &&
            (uintptr_t)g_GfxPrimCursor - (uintptr_t)owner->begin ==
                (owner->part_count + 1U) * sizeof(POLY_FT4))
        {
            memcpy(s_parts[s_part_count++].corners, screen, sizeof(s_parts[0].corners));
            owner->part_count++;
        }
    }

    static void ResetSurfaceCache()
    {
        Port_ClearFieldCameraFrame();
        s_index_buffer = -1;
        s_field_surfaces_frame = ~g_FrameCount;
        s_field_owner_count = 0;
        s_part_count = 0;
        s_field_owner_open = 0;
        s_top = nullptr;
        memset(s_surfaces, 0, sizeof(s_surfaces));
    }

    static void ApplyStripSurfaceCorners(Projection* surface, const PreciseVertex* screen,
                                         bool east)
    {
        surface->corners[0] = s_top->corners[east ? kQuadCornerLast : 2];
        surface->corners[1] = s_top->corners[east ? 1 : kQuadCornerLast];
        surface->corners[2] = screen[east ? 2 : 1];
        surface->corners[kQuadCornerLast] = screen[east ? 1 : 2];
    }

    void RecordSurface(const void* first, const PreciseVertex* screen)
    {
        if (!first)
        {
            ResetSurfaceCache();
            return;
        }
        const size_t offset = SurfaceOffset(first);
        if (offset >= sizeof(g_AreaCellPrims))
        {
            RecordPart(first, screen);
            return;
        }
        s_index_buffer = -1;
        Projection* surface = ProjectionAt(offset);
        const size_t field = offset % sizeof(POLY_FT4);
        if (field == offsetof(POLY_FT4, x1))
        {
            memcpy(surface->corners, screen, sizeof(surface->corners));
            s_top = surface;
        }
        else if (s_top && (field == offsetof(POLY_FT4, x2) || field == offsetof(POLY_FT4, x3)))
        {
            ApplyStripSurfaceCorners(surface, screen, field == offsetof(POLY_FT4, x3));
        }
    }

    static const PreciseVertex* LookupPart(const u8* packet)
    {
        const FieldOwner* owner = FindFieldOwner(packet);
        if (!owner || owner->anchored || owner->buffer >= 2)
        {
            return nullptr;
        }
        const auto offset = (size_t)(packet - owner->begin);
        const size_t part = offset / sizeof(POLY_FT4);
        if (part < owner->part_count && offset % sizeof(POLY_FT4) == offsetof(POLY_FT4, r0))
        {
            return s_parts[owner->first_part + part].corners;
        }

        enum : std::uint8_t
        {
            kFlatQuad = 0x28
        };

        if (packet[offsetof(POLY_F4, code) - offsetof(POLY_F4, r0)] != kFlatQuad ||
            (size_t)(owner->end - packet) < sizeof(POLY_F4) - offsetof(POLY_F4, r0))
        {
            return nullptr;
        }
        u32 xy[kQuadCornerCount];
        memcpy(xy, packet + offsetof(POLY_F4, x0) - offsetof(POLY_F4, r0), sizeof(xy));
        IndexSurfaces(owner->buffer);
        const PreciseVertex* result = nullptr;
        for (unsigned slot = s_surface_heads[SurfaceBucket(xy[0])]; slot;
             slot = s_surface_next[slot])
        {
            const PreciseVertex* corners = s_surfaces[slot][owner->buffer].corners;
            if (corners[0].packed != xy[0] || corners[1].packed != xy[1] ||
                corners[2].packed != xy[2] ||
                corners[kQuadCornerLast].packed != xy[kQuadCornerLast])
            {
                continue;
            }
            if (result)
            {
                return nullptr;
            }
            result = corners;
        }
        return result;
    }

    const PreciseVertex* LookupSurface(const void* packet)
    {
        const size_t offset = SurfaceOffset(packet);
        if (offset >= sizeof(g_AreaCellPrims))
        {
            return LookupPart(static_cast<const u8*>(packet));
        }
        if (offset % sizeof(POLY_FT4) != offsetof(POLY_FT4, r0))
        {
            return nullptr;
        }
        return ProjectionAt(offset)->corners;
    }

    static bool IsForwardPose(const SpriteSample& sample, uintptr_t limit)
    {
        const auto count = sample.script[-1];
        const auto cell = sample.script[sample.pc - 1];
        const auto delay = sample.script[sample.pc - 2];
        constexpr unsigned kBranch = 128;
        const auto offset = (count + cell) * sizeof(u16);
        return sample.pc <= 2U * count && delay < kBranch && sample.delay > 0 &&
               sample.delay <= delay &&
               reinterpret_cast<uintptr_t>(sample.script) + offset + sizeof(u16) <= limit &&
               core::ReadLe16(sample.script + offset) == sample.cells;
    }

    static uint64_t SpriteSampleKey(const SpriteSample& sample)
    {
        constexpr auto kArena = psx::kArenaTable[static_cast<size_t>(psx::ArenaID::PartySprites)];
        constexpr size_t kHeader = 16;
        constexpr size_t kScripts = 8;
        constexpr size_t kDispatch = 12;
        constexpr size_t kMaxSection = 262144;
        const auto start = reinterpret_cast<uintptr_t>(MEM_PTR(u8, CHARACTER_SPRITES_BASE));
        const auto base = reinterpret_cast<uintptr_t>(sample.section);
        const auto script = reinterpret_cast<uintptr_t>(sample.script);
        const auto offset = base - start;
        if (offset > kArena.size - kHeader || sample.pc < 2 || sample.pc % 2 != 0)
        {
            return 0;
        }
        const auto scripts = core::ReadLe32(sample.section + kScripts);
        const auto end = core::ReadLe32(sample.section + kDispatch);
        if (end > kMaxSection || end > kArena.size - offset || scripts >= end ||
            script < base + scripts + 2 || script > base + end - sample.pc)
        {
            return 0;
        }
        // Script_AnimStageStep leaves the byte cursor one pair past the
        // active step. Branches are control records and never have samples.
        const auto relative = script - 2 - base - scripts;
        const auto step = (sample.pc / 2U) - 1U;
        if (relative > UINT16_MAX || !IsForwardPose(sample, base + end))
        {
            return 0;
        }
        const std::array suffix{static_cast<u8>(relative), static_cast<u8>(relative >> BYTE_WIDTH),
                                static_cast<u8>(step), sample.delay};
        return core::Fnv1a64Update(core::Fnv1a64({sample.section, end}), suffix);
    }

    uint64_t SpriteStepPacketKey(const void* packet, bool* mirror)
    {
        const auto* owner = FindFieldOwner(static_cast<const u8*>(packet));
        if (!owner || !owner->sample.section)
        {
            return 0;
        }
        const auto& sample = owner->sample;
        *mirror = sample.mirror;
        if (!sample.key)
        {
            sample.key = SpriteSampleKey(sample);
        }
        return sample.key;
    }

    bool RaisedSurface(uint64_t name)
    {
        const unsigned role = name & ((1U << kFieldSurfaceRoleBits) - 1U);
        return (name >> kFieldOwnerNameShift) != 0 || role == kFieldSurfaceEastWall ||
               role == kFieldSurfaceSouthWall;
    }

    bool HasActiveBattleMagicEffect() noexcept
    {
        return std::ranges::any_of(
            g_BattleEffects__emi_battle_battle_03, [](const BattleEffect& effect) noexcept
            { return effect.header.flags != 0U && effect.slot_mode == BATTLE_EFFECT_MODE_MAGIC; });
    }

    bool AnyBattleFormEffectPlaying() noexcept
    {
        if (HasActiveBattleMagicEffect())
        {
            return true;
        }
        return std::ranges::any_of(std::span(g_Game.members).first(BATTLE_PARTY_CHARACTERS_COUNT),
                                   [](const PartyMember& member) noexcept
                                   {
                                       return (member.u.turn.damage_flags.value &
                                               BATTLER_DAMAGE_FORM_EFFECT_PLAYING) != 0U;
                                   });
    }

    uint8_t BattleCombatantRole(uint64_t name)
    {
        if (g_GameMode != GAME_MODE_BATTLE || name == 0U)
        {
            return 0U;
        }
        static uint32_t s_cached_frame = UINT32_MAX;
        static int s_cached_buffer = -1;
        static bool s_cached_blocked = false;
        static uint32_t s_party_begin = 0U;
        static uint32_t s_party_end = 0U;
        static uint32_t s_enemy_begin = 0U;
        static uint32_t s_enemy_end = 0U;
        if (s_cached_frame != g_FrameCount || s_cached_buffer != g_GfxBufferIndex)
        {
            s_cached_frame = g_FrameCount;
            s_cached_buffer = g_GfxBufferIndex;
            s_cached_blocked = AnyBattleFormEffectPlaying();
            s_party_begin = PSX_GUEST_ADDR(&g_Game.members[0]);
            s_party_end =
                s_party_begin + (sizeof(g_Game.members[0]) * BATTLE_PARTY_CHARACTERS_COUNT);
            s_enemy_begin = PSX_GUEST_ADDR(&g_BattleEnemyBattlers[0]);
            s_enemy_end =
                s_enemy_begin + (sizeof(g_BattleEnemyBattlers[0]) * BATTLE_ENEMY_SLOT_COUNT);
        }
        if (s_cached_blocked)
        {
            return 0U;
        }
        const auto addr = static_cast<uint32_t>(name >> kFieldOwnerNameShift);
        if (addr >= s_party_begin && addr < s_party_end)
        {
            return 1U;
        }
        if (addr >= s_enemy_begin && addr < s_enemy_end)
        {
            return 2U;
        }
        return 0U;
    }

    uint64_t FieldOwnerLookup(const void* packet, const int16_t** anchor)
    {
        const FieldOwner* owner = FindFieldOwner(static_cast<const u8*>(packet));
        uint64_t name;
        if (owner == nullptr)
        {
            return FieldSurface(packet);
        }
        name = (uint64_t)owner->address << kFieldOwnerNameShift;
        if (owner->anchored)
        {
            *anchor = owner->anchor;
            return name;
        }
        return name | (uint32_t)((const u8*)packet - owner->begin);
    }

    void SpriteSubpixelOffset(const void* packet, float* out_x, float* out_y)
    {
        if (out_x == nullptr || out_y == nullptr)
        {
            return;
        }
        const FieldOwner* owner = FindFieldOwner(static_cast<const u8*>(packet));
        if (owner != nullptr && owner->anchored != 0U)
        {
            *out_x = owner->sub_x;
            *out_y = owner->sub_y;
        }
        else
        {
            *out_x = 0.0F;
            *out_y = 0.0F;
        }
    }

    void SpriteWorldPosition(const void* packet, float* out_x, float* out_y, float* out_z,
                             bool* out_valid)
    {
        if (out_x == nullptr || out_y == nullptr || out_z == nullptr || out_valid == nullptr)
        {
            return;
        }
        const FieldOwner* owner = FindFieldOwner(static_cast<const u8*>(packet));
        if (owner != nullptr && owner->anchored != 0U && owner->has_world_pos != 0U)
        {
            *out_x = owner->world_x;
            *out_y = owner->world_y;
            *out_z = owner->world_z;
            *out_valid = true;
            return;
        }
        *out_x = 0.0F;
        *out_y = 0.0F;
        *out_z = 0.0F;
        *out_valid = false;
    }

    u16 ObservedArea(void)
    {
        return g_GameArea.area_id;
    }

    static void ReadWorldEnemies(WorldState& world)
    {
        if (g_Battle.enemy_count > kWorldEnemyCapacity)
        {
            return;
        }
        world.is_random = BATTLE_IS_RANDOM();
        for (unsigned slot = 0; slot < g_Battle.enemy_count; ++slot)
        {
            const EnemyBattler* enemy = &g_BattleEnemyBattlers[slot];
            if (!enemy->header.flags || enemy->stats.max_hp == 0)
            {
                continue;
            }
            world.enemies[world.enemy_count++] = (WorldEnemy){
                .slot = enemy->slot,
                .type = enemy->enemy_id.byte.type,
                .hp = enemy->hp,
                .max_hp = enemy->stats.max_hp,
                .status = enemy->status,
            };
        }
    }

    static void ReadWorldParty(WorldState& world, int has_battle, int live_battlers)
    {
        const unsigned party_count = live_battlers ? g_Battle.party_count : g_Game.party_size;
        const u8* ids = g_SaveData.party.order[has_battle ? PARTY_ORDER_BATTLE : PARTY_ORDER_FIELD];
        for (unsigned slot = 0; slot < party_count && slot < kWorldPartyCapacity; ++slot)
        {
            const u8 id = live_battlers ? g_Game.members[slot].chr.character_id : ids[slot];
            if (id > CHAR_ID_WHELP)
            {
                continue;
            }
            const Character* member =
                live_battlers ? &g_Game.members[slot].chr : &g_SaveData.characters[g_CharSlot[id]];
            if (member->stats.max_hp == 0)
            {
                continue;
            }
            world.party[world.party_count++] = (WorldPartyMember){
                .id = id,
                .level = member->level,
                .hp = member->hp,
                .max_hp = member->stats.max_hp,
                .ap = member->ap,
                .max_ap = member->stats.max_ap,
            };
        }
    }

    WorldState ReadWorld(void)
    {
        const int has_battle = g_GameMode == GAME_MODE_BATTLE &&
                               g_GameEntrySubstate <= kBattleUpdateStep &&
                               g_Battle.phase.mode <= BATTLE_MODE_RESULT;
        const int live_battlers = has_battle && g_Battle.phase.mode >= BATTLE_MODE_COMMANDS;
        WorldState world = {
            .scenario_id = g_ScenarioState.scenario_id,
            .scenario_step = g_ScenarioState.step,
            .zenny = g_SaveData.zenny,
            .battle_count = g_SaveData.battle_count,
            .has_battle = has_battle,
            .has_position = g_GameMode == GAME_MODE_FIELD,
        };
        if (world.has_battle)
        {
            world.encounter = g_Battle.encounter;
            // The entrance hook can run before the battle overlay initializes the round counter.
            world.round = live_battlers ? g_Battle.round : 0;
        }
        if (live_battlers)
        {
            ReadWorldEnemies(world);
        }
        ReadWorldParty(world, has_battle, live_battlers);
        return world;
    }

    // Only compare HP during combat. Party setup and post-battle cleanup replace whole rows.
    void BattleHealthRead(u32* current, u32* maximum)
    {
        *current = 0;
        *maximum = 0;
        if (g_GameMode != GAME_MODE_BATTLE || g_Battle.phase.mode < BATTLE_MODE_COMMANDS ||
            g_Battle.phase.mode > BATTLE_MODE_ROUND_END ||
            g_Battle.party_count > BATTLE_PARTY_CHARACTERS_COUNT)
        {
            return;
        }
        for (unsigned i = 0; i < g_Battle.party_count; ++i)
        {
            *current += g_Game.members[i].chr.hp;
            *maximum += g_Game.members[i].chr.stats.max_hp;
        }
    }

    int NativeIsGPUTag(const void* base, unsigned long offset)
    {
        if (base == g_AreaCellPrims)
        {
            return offset == offsetof(POLY_FT4, tag);
        }
        if (base == g_GfxLayerLinks)
        {
            return offset == 0;
        }
        if (base != g_GfxBuffers)
        {
            return 0;
        }
        return offset == offsetof(GfxFrame, draw.dr_env.tag) ||
               (offset >= offsetof(GfxFrame, ot) &&
                offset - offsetof(GfxFrame, ot) < sizeof(g_GfxBuffers[0].ot));
    }

    int IsTitleLoad(u8 site)
    {
        return site == HOOK_RESUME_FIRST_LOAD || site == HOOK_RESUME_GAME_LOAD ||
               site == HOOK_RESUME_TITLE_LOAD;
    }

    // Resume immediately after the outer SYS_ThreadWait in Game_UpdateMain.
    // Running its initialization again would erase the restored mode and UI tasks.
    s32 ResumeGameLoop(void)
    {
        for (;;)
        {
            g_GameModeHandlers[g_GameMode]();
            Game_UpdateClock();
            HOOK_RESUME_SITE(HOOK_RESUME_GAME_LOOP);
            SYS_ThreadWait(1U);
        }
    }

    static int FieldLeaderIsIdle()
    {
        // Party_LeaderRun dispatches step zero to Party_LeaderIdle.
        const u32 blocked = AREA_WALK_ENTRY_ACTIVE | AREA_WALK_ENTRY_PENDING |
                            AREA_WALK_LEADER_SWITCH_ACTIVE | AREA_WALK_MENU_ACTIVE |
                            AREA_WALK_TRANSITION | AREA_WALK_MAP_LOADING;
        return g_Game.members[0].header.mode == 1 && g_Game.members[0].header.step == 0 &&
               !(g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) &&
               !(g_Game.walk_flags & blocked) &&
               !(g_GameArea.request_flags & (AREA_LOAD_FLAG_WORLD_MAP | AREA_LOAD_FLAG_FISHING));
    }

    enum : std::uint8_t
    {
        kCardSaveReady = 0,
        kCardSaveSettleNeutral = 1,
        kCardSaveCloseFieldMenu = 2,
        kCardSaveDeferredBattle = 3,
        kCardSaveDeferredShop = 4,
        kCardSaveDeferredWorldMap = 5,
        kCardSaveDeferredCutscene = 6,
        kCardSaveDeferredMenu = 7,
        kCardSaveDeferredMinigame = 8,
        kCardSaveUnavailable = 9,
    };

    static int ModeCardSaveReadiness()
    {
        switch (g_GameMode)
        {
        case GAME_MODE_BATTLE:
            return kCardSaveDeferredBattle;
        case GAME_MODE_SHOP:
            return kCardSaveDeferredShop;
        case GAME_MODE_FISHING:
            return kCardSaveDeferredMinigame;
        case GAME_MODE_MENU:
        case GAME_MODE_ABILITY_MENU:
        case GAME_MODE_SHISU:
            return kCardSaveDeferredMenu;
        case GAME_MODE_MESSAGE:
        case GAME_MODE_CAMERA_LOOK:
        case GAME_MODE_SCENE_CAMERA:
            return kCardSaveDeferredCutscene;
        case GAME_MODE_AREA_LOAD:
        case GAME_MODE_NEW_GAME:
            return kCardSaveSettleNeutral;
        case GAME_MODE_FIELD:
            return kCardSaveReady;
        default:
            return kCardSaveUnavailable;
        }
    }

    int NativeCardSaveReadiness(void)
    {
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return kCardSaveUnavailable;
        }
        const int mode_status = ModeCardSaveReadiness();
        if (mode_status != kCardSaveReady)
        {
            return mode_status;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_WORLD_MAP)
        {
            return kCardSaveDeferredWorldMap;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_FISHING)
        {
            return kCardSaveDeferredMinigame;
        }
        const bool script_busy =
            (g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) != 0U ||
            (g_ScenarioState.flags_01 & SCENARIO_STATE_SCRIPT_ACTIVE) != 0U ||
            g_ScenarioState.step != 0 || g_SaveData.scene_event.mode != SCENE_EVENT_NONE;
        if (script_busy)
        {
            return kCardSaveDeferredCutscene;
        }
        if (g_Game.walk_flags & AREA_WALK_MENU_ACTIVE)
        {
            return kCardSaveCloseFieldMenu;
        }
        if (g_GameRequest != GAME_REQUEST_IDLE || WINDOW_EFFECT_BUSY() || !EMI_IsReady() ||
            !FieldLeaderIsIdle())
        {
            return kCardSaveSettleNeutral;
        }
        return kCardSaveReady;
    }

    int OpenCardSaveNative(void)
    {
        if (NativeCardSaveReadiness() != kCardSaveReady)
        {
            return 0;
        }
        // Scene_RunInn's save-only shop request. The game owns card selection and writes.
        g_MenuFontParam = -2;
        g_ShopScreenType = 1;
        g_ShopStockParam = 0;
        g_MenuStep.step = 0;
        g_GameEntrySubstate = 0;
        g_GameMode = GAME_MODE_SHOP;
        return 1;
    }

    int NativeHasResumeSites(void)
    {
        return 1;
    }

    void NativeTextSource(uint32_t* file, uint32_t* entry)
    {
        *file = g_EmiStream.requested_slot;
        *entry = (uint32_t)g_EmiStream.next_slot - 2U;
    }

    u32* NativeEmiStepPointer(void)
    {
        return &g_EmiStep;
    }

    void* NativeSeqStateA(void)
    {
        return D_80148A50;
    }

    void* NativeSeqStateB(void)
    {
        return D_8018E268;
    }

    unsigned long NativeSeqStride(void)
    {
        return (unsigned long)SS_SEQ_TABSIZ;
    }

    unsigned long NativeSeqCount(void)
    {
        return (unsigned long)(sizeof(D_80148A50) / SS_SEQ_TABSIZ);
    }

    enum : std::uint8_t
    {
        kFieldSpeedMin = 1,
        kFieldSpeedWalk = 3,
        kFieldSpeedFastRun = 5,
        kFastRunMemberSlots = 3,
    };

    static int s_fast_run = 0;
    static int s_fast_run_speed = runtime::kFastRunSpeedDefaultPercent;
    static std::array<int, kFastRunMemberSlots> s_fast_run_accum{};
    static int s_pending_scroll_speed = kFieldSpeedWalk;
    static bool s_pending_scroll_active = false;
    static std::uint64_t s_fast_run_hook_handle = 0U;

    void ResetFastRunCadence()
    {
        s_fast_run_accum.fill(0);
        s_pending_scroll_active = false;
    }

    int SelectWalkSpeedIndex(int slot, int base_idx) noexcept
    {
        int& accum = s_fast_run_accum[static_cast<std::size_t>(
            std::clamp(slot, 0, kFastRunMemberSlots - 1))];
        return scaling::SelectHarmonicSpeedIndex(base_idx, s_fast_run_speed, accum,
                                                 static_cast<int>(kFieldSpeedMin),
                                                 static_cast<int>(kFieldSpeedFastRun));
    }

    static Bof3HookResult OnWalkSpeedHook([[maybe_unused]] const Bof3HookEvent* event,
                                          Bof3HookPayload* payload, [[maybe_unused]] void* userdata)
    {
        if (!s_fast_run || s_fast_run_speed == scaling::kPercent || payload == nullptr ||
            payload->argc < 2U)
        {
            return BOF3_HOOK_CONTINUE;
        }
        const int actor = static_cast<int>(payload->args[0]);
        const bool free_walk = payload->args[1] != 0;
        if (!free_walk || actor < 0 || actor >= kFastRunMemberSlots)
        {
            return BOF3_HOOK_CONTINUE;
        }
        const int base_speed = static_cast<int>(payload->value);
        if (base_speed != FIELD_SPEED_RUN)
        {
            if (actor == 0)
            {
                s_pending_scroll_active = false;
            }
            return BOF3_HOOK_CONTINUE;
        }
        if (actor == 0 && s_pending_scroll_active && g_Self != nullptr &&
            reinterpret_cast<const Actor*>(g_Self)->timer > 0)
        {
            s_pending_scroll_active = false;
            payload->value = s_pending_scroll_speed;
            return BOF3_HOOK_MODIFY;
        }
        const int chosen = SelectWalkSpeedIndex(actor, base_speed);
        if (actor == 0)
        {
            s_pending_scroll_speed = chosen;
            s_pending_scroll_active = true;
        }
        payload->value = chosen;
        return BOF3_HOOK_MODIFY;
    }

    void SetFastRun(int enabled)
    {
        const int next = enabled != 0 ? 1 : 0;
        if (next == s_fast_run && (next == 0 || s_fast_run_hook_handle != 0U))
        {
            return;
        }
        if (next != s_fast_run)
        {
            s_fast_run = next;
            ResetFastRunCadence();
        }
        if (s_fast_run_hook_handle != 0U)
        {
            bof3::HookSystem::Unregister(s_fast_run_hook_handle);
            s_fast_run_hook_handle = 0U;
        }
        if (next != 0)
        {
            const Bof3HookRegistration reg =
                Bof3HookMakeRegistration("field.walk_speed", 0, &OnWalkSpeedHook, nullptr);
            s_fast_run_hook_handle = bof3::HookSystem::RegisterRaw(reg);
        }
    }

    void SetFastRunSpeed(int percent)
    {
        const int clamped =
            std::clamp(percent, runtime::kFastRunSpeedMinPercent, runtime::kFastRunSpeedMaxPercent);
        if (clamped != s_fast_run_speed)
        {
            s_fast_run_speed = clamped;
            ResetFastRunCadence();
        }
    }

    static bool IsBlockingEmiDataLoad() noexcept
    {
        return EMI_IsReady() == 0 && g_EmiStreamMode == 1U &&
               g_SndXA.emi_service_state == SND_XA_STATE_IDLE;
    }

    int NativeIsLoadingTransition(void)
    {
        if (WINDOW_EFFECT_BUSY() || !IsBlockingEmiDataLoad())
        {
            return 0;
        }
        if (g_SysThreads[0].entry == Game_UpdateCampMenu && g_GameMode == 0)
        {
            return 1;
        }
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return 0;
        }
        const auto substate = static_cast<unsigned>(g_GameEntrySubstate);
        switch (g_GameMode)
        {
        case GAME_MODE_NEW_GAME:
        case GAME_MODE_AREA_LOAD:
            return 1;
        case GAME_MODE_MENU:
        case GAME_MODE_SHOP:
        case GAME_MODE_ABILITY_MENU:
        case GAME_MODE_SHISU:
            return (substate == 0U || substate == 2U) ? 1 : 0;
        case GAME_MODE_BATTLE:
            // Archive load (3) and battle return (7) while camera is idle are pure blocking loads.
            return ((substate == 3U || substate == 7U) && g_AreaCameraMoving == 0) ? 1 : 0;
        default:
            return 0;
        }
    }

    int NativeReadScenePhase(void)
    {
        constexpr u16 kDevRoomAreaID = 190U;
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return static_cast<int>(runtime::ScenePhase::BootOrFrontend);
        }
        if (g_ScenarioState.scenario_id == SCENARIO_TITLE)
        {
            return static_cast<int>(runtime::ScenePhase::AttractDemo);
        }
        if (g_ScenarioState.scenario_id == SCENARIO_ENDING)
        {
            return static_cast<int>(runtime::ScenePhase::Credits);
        }
        switch (g_GameMode)
        {
        case GAME_MODE_NEW_GAME:
        case GAME_MODE_AREA_LOAD:
            return static_cast<int>(runtime::ScenePhase::Loading);
        case GAME_MODE_MENU:
        case GAME_MODE_ABILITY_MENU:
        case GAME_MODE_SHISU:
        case GAME_MODE_SHOP:
            return static_cast<int>(runtime::ScenePhase::InGameMenu);
        case GAME_MODE_FIELD:
            return static_cast<int>(g_GameArea.area_id == kDevRoomAreaID
                                        ? runtime::ScenePhase::DevRoom
                                        : runtime::ScenePhase::Gameplay);
        default:
            return static_cast<int>(runtime::ScenePhase::Gameplay);
        }
    }
} // extern "C"
