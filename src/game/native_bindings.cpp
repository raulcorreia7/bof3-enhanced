#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern "C"
{
#include "console/gpu/scene.h"
#include "game/game.h"
#include "game/state.h"

#include "area/area.h"
#include "area/map.h"
#include "battle/records.h"
#include "engine/area/map/map.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "hooks/hooks.h"
#include "menu/gameui.h"
#include "menu/save_data.h"
#include "precision.h"
#include "qol/auto_battle.h"
#include "slus/data.h"
#include "slus/exports.h"
#include "sys/cd.h"
#include "sys/sched.h"
#include "world_state.h"

    // A record may contain 0xff operands. Only an opcode at a record boundary
    // can terminate a stream. Carry any partial record into the next region.
    int Bof3SetupPartEndsStream(const u8* bytes, size_t size, size_t* offset)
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
                *offset += s_ScriptOpcodeLengths[op >> 4];
            }
            else if (op == AREA_SETUP_CONTROL_IF || op == AREA_SETUP_CONTROL_IF_NOT)
            {
                *offset += 3;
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

    static SceneEnvironment FieldRegion(void)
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
        switch (g_GameArea.area_id)
        {
        case AREA_ID_YRAAL_WORLD_MAP:
        case AREA_ID_YRAAL_WORLD_MAP_BEFORE_NUE:
        case AREA_ID_WYNDIA_WORLD_MAP:
        case AREA_ID_MOMO_TOWER_WORLD_MAP:
        case AREA_ID_RHAPALA_WORLD_MAP:
        case AREA_ID_URKAN_TAPA_WORLD_MAP:
        case AREA_ID_DAUNA_WORLD_MAP:
        case AREA_ID_KOMBINAT_WORLD_MAP:
        case AREA_ID_DRAGNIER_WORLD_MAP:
            return SceneMap;
        case AREA_ID_DAUNA_MINE_ADULT:
        case AREA_ID_DAUNA_MINE_WORKER:
        case AREA_ID_DAUNA_MINE_INTRO:
        case AREA_ID_DAUNA_MINE_WHELP:
        case AREA_ID_DAUNA_MINE_GARR:
        case AREA_ID_DAUNA_MINE_BAIS:
        case AREA_ID_DAUNA_MINE_ZOMBIE_DRAGON:
        case AREA_ID_DAUNA_MINE_NO_TEXT:
        case AREA_ID_NUE_CAVE:
        case AREA_ID_WYNDIA_CASTLE_BASEMENT:
        case AREA_ID_WYNDIAN_CATACOMBS:
        case AREA_ID_WYNDIA_BASEMENT_TELEPORTER:
        case AREA_ID_MOUNT_ZUBLO_EARLY:
        case AREA_ID_MOUNT_ZUBLO_GISSHAN:
        case AREA_ID_TIDAL_CAVES_ENTRANCE:
        case AREA_ID_TIDAL_CAVES_INNER:
        case AREA_ID_TIDAL_CAVES_INNER_TIDAL:
        case AREA_ID_DRAGNIER_ELDER_FIGHT:
            return SceneMine;
        case AREA_ID_CEDAR_WOODS_BUNYAN:
        case AREA_ID_CEDAR_WOODS_RYU_FOUND:
        case AREA_ID_CEDAR_WOODS_BUNYAN_BEFORE_NUE:
        case AREA_ID_CEDAR_WOODS_BEFORE_NUE:
        case AREA_ID_SCRAMASAX_WOODS:
        case AREA_ID_YGGDRASIL_MASTER:
        case AREA_ID_YGGDRASIL_WYNDIA:
        case AREA_ID_YGGDRASIL_KOMBINAT:
            return SceneWoods;
        case AREA_ID_YRAAL_ROAD:
        case AREA_ID_YRAAL_ROAD_BEFORE_NUE:
        case AREA_ID_OGRE_ROAD:
        case AREA_ID_EYGNOCK_ROAD:
            return SceneRoad;
        case AREA_ID_CAMP_BEFORE_ANGEL_TOWER:
        case AREA_ID_CAMP_ANGEL_TOWER:
        case AREA_ID_CAMP_MORE:
        case AREA_ID_CAMP_EVEN_MORE:
        case AREA_ID_ADULT_CAMP:
        case AREA_ID_DESERT_CAMP_FIRST:
        case AREA_ID_DESERT_CAMP_SECOND:
        case AREA_ID_DESERT_ENTRANCE_CAMP:
        case AREA_ID_KOMBINAT_CAMP:
            return SceneCamp;
        case AREA_ID_FISHING_YRAAL:
        case AREA_ID_FISHING_RHAPALA:
        case AREA_ID_FISHING_DAUNA:
        case AREA_ID_ZIG_BOAT:
        case AREA_ID_BOAT_FROM_JUNK_TOWN:
        case AREA_ID_BOAT_AFTER_BLACK_SHIP:
        case AREA_ID_ZIG_BOAT_ARRIVAL:
        case AREA_ID_BLACK_SHIP:
            return SceneWater;
        case AREA_ID_MCNEIL:
        case AREA_ID_MCNEIL_BEFORE_NUE:
        case AREA_ID_FARM:
        case AREA_ID_FARM_BEFORE_NUE:
        case AREA_ID_MCNEIL_MANOR_AREA:
        case AREA_ID_MCNEIL_MANOR_AREA_BEFORE_NUE:
        case AREA_ID_YRAAL_BATTLEFIELD:
        case AREA_ID_SYN_CITY:
        case AREA_ID_MOUNT_GLAUS:
        case AREA_ID_MCNEIL_MANOR_COURTYARD:
        case AREA_ID_MCNEIL_MANOR_ROOF:
        case AREA_ID_YRAAL_BATTLEFIELD_BEFORE_NUE:
        case AREA_ID_WYNDIA_LOWER:
        case AREA_ID_WYNDIA_UPPER:
        case AREA_ID_MOMO_TOWER_OUTSIDE:
        case AREA_ID_MIKBA_CHECKPOINT:
        case AREA_ID_RHAPALA_CHECKPOINT:
        case AREA_ID_WYNDIA_HONEY_BALCONY:
        case AREA_ID_MOMO_TOWER_TOP:
        case AREA_ID_PLANT:
        case AREA_ID_GENMEL:
        case AREA_ID_MOUNT_MYRNEG:
        case AREA_ID_DUMP:
        case AREA_ID_ROCKET_LANDING:
        case AREA_ID_RHAPALA_ENTRANCE:
        case AREA_ID_JUNK_TOWN:
        case AREA_ID_CHECKPOINT_BRIDGE:
        case AREA_ID_MYGAS:
        case AREA_ID_WYNDIA_CENTRAL_BATTLEFIELD:
        case AREA_ID_WYNDIA_EASTERN_BATTLEFIELD:
        case AREA_ID_MAEKYSS_GORGE:
        case AREA_ID_MOUNT_LEVETT:
        case AREA_ID_MOUNT_BOUMORE_SECOND:
        case AREA_ID_RHAPALA_BATTLEFIELD:
        case AREA_ID_URKAN_BATTLEFIELD:
        case AREA_ID_URKAN_TAPA:
        case AREA_ID_STEEL_BEACH:
        case AREA_ID_LIGHTHOUSE_OUTSIDE:
        case AREA_ID_CONTEST_OUTER:
        case AREA_ID_CONTEST_FIRST_FIGHT:
        case AREA_ID_CONTEST_GARR_FIGHT:
        case AREA_ID_CONTEST_EMITAI_FIGHT:
        case AREA_ID_ANGEL_TOWER_OUTSIDE:
        case AREA_ID_BEYD_TRAINING:
        case AREA_ID_RHAPALA_DOCK:
        case AREA_ID_BEFORE_MOUNT_GLAUS:
        case AREA_ID_BEFORE_MOUNT_GLAUS_BEFORE_NUE:
        case AREA_ID_MOUNT_ZUBLO_ENTRANCE:
        case AREA_ID_MOUNT_ZUBLO_ENTRANCE_ADULT:
        case AREA_ID_MOUNT_BOUMORE_FIRST:
        case AREA_ID_TIDAL_CAVES_OUTSIDE:
        case AREA_ID_DAUNA_HILLS_BATTLEFIELD:
        case AREA_ID_GIOTTO:
        case AREA_ID_CLIFF_GAIST:
        case AREA_ID_STEEL_BEACH_MAP:
        case AREA_ID_LOST_SHORE_BATTLEFIELD:
        case AREA_ID_KOMBINAT_ARRIVAL:
        case AREA_ID_STEEL_GRAVE:
        case AREA_ID_MACHINE_GUILD_DOCK:
        case AREA_ID_PARCH:
        case AREA_ID_FACTORY_OUTSIDE:
        case AREA_ID_FACTORY_OUTSIDE_SECOND:
        case AREA_ID_DRAGNIER_SURFACE:
        case AREA_ID_COLONY_OUTSIDE:
        case AREA_ID_CONTAINER_YARD:
        case AREA_ID_CAER_XHAN_LIFT_AREA:
        case AREA_ID_CAER_XHAN_LIFT_RIDE:
        case AREA_ID_CAER_XHAN_LOCK:
        case AREA_ID_OASIS:
        case AREA_ID_KOMBINAT:
        case AREA_ID_EDEN_TEEPO_FIGHT:
        case AREA_ID_FAIRY_VILLAGE_DOLPHIN:
        case AREA_ID_FAIRY_VILLAGE_176:
        case AREA_ID_FAIRY_VILLAGE_177:
        case AREA_ID_FAIRY_VILLAGE_178:
        case AREA_ID_FAIRY_VILLAGE_179:
        case AREA_ID_FAIRY_VILLAGE_180:
        case AREA_ID_FAIRY_VILLAGE_181:
        case AREA_ID_FAIRY_VILLAGE_182:
        case AREA_ID_FAIRY_VILLAGE_183:
        case AREA_ID_FAIRY_VILLAGE_184:
        case AREA_ID_FAIRY_VILLAGE_185:
            return SceneOutdoor;
        case AREA_ID_DESERT_BATTLEFIELD:
        case AREA_ID_DESERT_MANMO:
        case AREA_ID_DESERT_OF_DEATH_MAP:
            return SceneDesert;
        default:
            return SceneDefault;
        }
    }

    typedef struct FieldWeatherState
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
    } FieldWeatherState;

    static FieldWeatherState s_weather_state;

    static int RegionIsOutdoor(SceneEnvironment region)
    {
        return region == SceneWoods || region == SceneRoad || region == SceneDesert ||
               region == SceneOutdoor || region == SceneMap || region == SceneOutdoorBattle ||
               region == SceneWater;
    }

    static void UpdateWeatherAndClock(FieldEnvironment* env, int paused, int has_camera)
    {
        const double kPi2 = 6.283185307179586;
        const double kYawWrapLimit = kPi2 * 512.0;
        const double kYawWrapStep = kPi2 * 256.0;
        const double kFocal = 1000.0;
        const double kDefaultDepth = 4500.0;
        const double kMinDepth = 512.0;
        const double kFixedScale = 1.0 / 4096.0;
        const double kScrollToGte = 1.0 / 512.0;
        const double kMaxWorldStep = 4096.0;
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
                (double)(g_AreaCamera.angle.vz & 4095) * (kPi2 * kFixedScale);
        }

        if (dt > 0U && dt <= 8U)
        {
            if (RegionIsOutdoor(env->region) && !paused)
            {
                s_weather_state.clock_tick += dt;
            }
            if (has_camera && same_area && s_weather_state.had_camera)
            {
                // Camera_Update smoothly glides g_AreaCamera.x/y toward scroll_x/y; the Desert map
                // bypasses Camera_Update so track continuous 16.16 scroll_x/y there.
                const double dc_x = (double)(g_AreaCamera.x - s_weather_state.cam_x) * 0.5;
                const double dc_y = (double)(s32)(g_AreaCamera.y - s_weather_state.cam_y) * 0.5;
                const double ds_x =
                    -(double)(g_AreaCamera.scroll_x.fixed - s_weather_state.scroll_x) *
                    kScrollToGte;
                const double ds_y =
                    -(double)(g_AreaCamera.scroll_y.fixed - s_weather_state.scroll_y) *
                    kScrollToGte;
                const int use_scroll = g_GameArea.area_id == AREA_ID_DESERT_OF_DEATH_MAP;
                const double dx_w = use_scroll ? ds_x : dc_x;
                const double dy_w = use_scroll ? ds_y : dc_y;
                const double dz_w =
                    (double)(g_AreaCamera.height - s_weather_state.cam_height) * 0.5;
                if (dx_w >= -kMaxWorldStep && dx_w <= kMaxWorldStep && dy_w >= -kMaxWorldStep &&
                    dy_w <= kMaxWorldStep && dz_w >= -kMaxWorldStep && dz_w <= kMaxWorldStep)
                {
                    const double m00 = (double)g_AreaCamera.matrix.m[0][0] * kFixedScale;
                    const double m01 = (double)g_AreaCamera.matrix.m[0][1] * kFixedScale;
                    const double m02 = (double)g_AreaCamera.matrix.m[0][2] * kFixedScale;
                    const double m10 = (double)g_AreaCamera.matrix.m[1][0] * kFixedScale;
                    const double m11 = (double)g_AreaCamera.matrix.m[1][1] * kFixedScale;
                    const double m12 = (double)g_AreaCamera.matrix.m[1][2] * kFixedScale;
                    const double dcam_x = m00 * dx_w + m01 * dy_w + m02 * dz_w +
                                          (double)(g_AreaCameraOffsetX - s_weather_state.off_x);
                    const double dcam_y = m10 * dx_w + m11 * dy_w + m12 * dz_w +
                                          (double)(g_AreaCameraOffsetY - s_weather_state.off_y);
                    // True target depth in Camera_Update is 0x1194 + offset_z (matrix.t[2] includes
                    // the large rotated view origin offset and varies wildly with yaw/position).
                    double z = kDefaultDepth + (double)g_AreaCameraOffsetZ;
                    if (z < kMinDepth)
                    {
                        z = kMinDepth;
                    }
                    const double proj = kFocal / z;
                    const int dyaw_u =
                        ((g_AreaCamera.angle.vz - s_weather_state.yaw + 2048) & 4095) - 2048;
                    const int dpitch_u =
                        ((g_AreaCamera.angle.vx - s_weather_state.pitch + 2048) & 4095) - 2048;
                    const double dyaw = (double)dyaw_u * (kPi2 * kFixedScale);
                    const double dpitch = (double)dpitch_u * (kPi2 * kFixedScale);
                    s_weather_state.accum_x += dcam_x * proj;
                    s_weather_state.accum_y += dcam_y * proj + dpitch * 180.0;
                    s_weather_state.accum_yaw += dyaw;
                    while (s_weather_state.accum_yaw > kYawWrapLimit)
                    {
                        s_weather_state.accum_yaw -= kYawWrapStep;
                    }
                    while (s_weather_state.accum_yaw < -kYawWrapLimit)
                    {
                        s_weather_state.accum_yaw += kYawWrapStep;
                    }
                }
            }
        }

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

        env->cam_x = (float)s_weather_state.accum_x;
        env->cam_y = (float)s_weather_state.accum_y;
        env->cam_yaw = (float)s_weather_state.accum_yaw;
        env->clock_tick = s_weather_state.clock_tick;
        env->flags = (uint8_t)(SceneEnvFlagHasClock | (paused ? SceneEnvFlagPaused : 0));
    }

    static unsigned s_field_owner_count;
    static u32 s_field_owners_frame;

    const void* Bof3WorldEnd(const void* root, FieldEnvironment* environment)
    {
        if (g_SysThreads[0].entry != Game_UpdateMain || !g_GfxCurrentBuffer ||
            root != &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP])
        {
            return NULL;
        }
        if (g_GameMode == GAME_MODE_FISHING)
        {
            environment->region = SceneWater;
            environment->frame = g_FrameCount;
            UpdateWeatherAndClock(environment, 0, 0);
            return &g_GfxCurrentBuffer->ot[GFX_LAYER_BATTLE_SCENE];
        }
        const int world_menu_fade =
            (g_GameMode == GAME_MODE_MENU || g_GameMode == GAME_MODE_ABILITY_MENU ||
             g_GameMode == GAME_MODE_SHISU) &&
            g_GameEntrySubstate != 1 && s_field_owners_frame + 1U == g_FrameCount &&
            s_field_owner_count > 0;
        if (g_GameMode == GAME_MODE_FIELD || g_GameMode == GAME_MODE_MESSAGE ||
            g_GameMode == GAME_MODE_CAMERA_LOOK || g_GameMode == GAME_MODE_SHOP ||
            g_GameMode == GAME_MODE_SCENE_CAMERA || g_GameMode == GAME_MODE_AREA_LOAD ||
            world_menu_fade)
        {
            const PartyMember* leader = &g_Game.members[0];
            const int is_field = g_GameMode == GAME_MODE_FIELD;
            const int is_loading = g_GameMode == GAME_MODE_AREA_LOAD;
            const int paused =
                !is_field ||
                ((g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) != 0) ||
                ((g_Game.walk_flags &
                  (AREA_WALK_MENU_ACTIVE | AREA_WALK_TRANSITION | AREA_WALK_MAP_LOADING)) != 0);
            environment->region = FieldRegion();
            environment->frame = g_FrameCount;
            UpdateWeatherAndClock(environment, paused,
                                  environment->region != SceneMap && !is_loading &&
                                      !world_menu_fade);
            if (environment->region == SceneMap)
            {
                return &g_GfxCurrentBuffer->ot[GFX_LAYER_SCENE_BACK];
            }
            environment->foot_x = leader->screen_x.signed_value;
            environment->foot_y = leader->screen_y.signed_value;
            environment->walking = is_field && leader->header.mode == 1 &&
                                   leader->header.step == 2 &&
                                   leader->u.field.mode.unsigned_value == 1 && !paused;
        }
        else if (g_GameMode == GAME_MODE_BATTLE)
        {
            const SceneEnvironment region = FieldRegion();
            environment->frame = g_FrameCount;
            environment->region = RegionIsOutdoor(region) ? SceneOutdoorBattle : SceneBattle;
            UpdateWeatherAndClock(environment, 0, 1);
        }
        else
        {
            return NULL;
        }
        return &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
    }

    // Shop lists slide to x=320, where the original draw area hides them. Only
    // clip the menu layer, keeping scenery and full-screen fades in the margins.
    void Bof3ShopClip(const void* root, const void** begin, const void** end)
    {
        if (g_GameMode != GAME_MODE_SHOP || !g_GfxCurrentBuffer ||
            root != &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP])
        {
            return;
        }
        *begin = &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
        *end = &g_GfxCurrentBuffer->ot[GFX_LAYER_TOP];
    }

    enum
    {
        kFieldSurfaceTop = 1,
        kFieldSurfaceEastWall,
        kFieldSurfaceSouthWall,
        kFieldSurfaceRoleBits = 2,
        kFieldSurfaceTileBits = 2 * BYTE_WIDTH,
        kFieldOwnerCapacity = 2048,
        kFieldOwnerNameShift = 32,
    };

    typedef struct
    {
        PreciseVertex corners[4];
    } Projection;

    static Projection s_parts[kFieldOwnerCapacity];
    static unsigned s_part_count;

    typedef struct FieldOwner
    {
        const u8* begin;
        const u8* end;
        u32 address;
        s16 anchor[2];
        u8 anchored;
        u8 buffer;
        unsigned first_part;
        unsigned part_count;
    } FieldOwner;

    static u32 s_field_surfaces[DECOMP_CELL_STORAGE];
    static u32 s_field_surfaces_frame;
    static FieldOwner s_field_owners[kFieldOwnerCapacity];
    static u8 s_field_owner_open;

    enum
    {
        kPrimPageBytes = 9 << 12,
        kOwnerWords = 5,
        kOwnerBytes = kOwnerWords * sizeof(u32)
    };

    size_t Bof3CaptureOwners(u8* out)
    {
        const size_t bytes = sizeof(u32) + s_field_owner_count * kOwnerBytes;
        if (out)
        {
            const uintptr_t base = (uintptr_t)MEM_PTR(u8, PSX_ARENA_GFX_PRIM);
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
                memcpy(out + sizeof(u32) + i * kOwnerBytes, words, sizeof(words));
            }
        }
        return bytes;
    }

    void Bof3RestoreOwners(const u8* data, size_t bytes)
    {
        if (bytes < sizeof(u32) || (bytes - sizeof(u32)) % kOwnerBytes != 0)
        {
            return;
        }
        const size_t count = (bytes - sizeof(u32)) / kOwnerBytes;
        if (count > kFieldOwnerCapacity)
        {
            return;
        }
        const u8* base = MEM_PTR(u8, PSX_ARENA_GFX_PRIM);
        s_field_owner_count = 0;
        u32 previous = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            u32 words[kOwnerWords];
            memcpy(words, data + sizeof(u32) + i * kOwnerBytes, sizeof(words));
            if (words[0] < previous || words[0] >= words[1] || words[1] > 2 * kPrimPageBytes)
            {
                return;
            }
            previous = words[1];
            s_field_owners[i] = (FieldOwner){
                .begin = base + words[0],
                .end = base + words[1],
                .address = words[2],
                .anchor = {(s16)words[3], (s16)(words[3] >> 16)},
                .anchored = words[4] != 0,
                .buffer = (u8)(words[0] / kPrimPageBytes),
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
            s_field_surfaces[slot] =
                (((slot << kFieldSurfaceTileBits) | tile) << kFieldSurfaceRoleBits) | role;
        }
    }

    static void NameFieldSurfaces(void)
    {
        memset(s_field_surfaces, 0, sizeof(s_field_surfaces));
        for (unsigned row = 0; row < AREA_CELL_GRID_ROWS; ++row)
        {
            for (unsigned col = 0; col < AREA_CELL_GRID_COLS; ++col)
            {
                const AreaCell* cell = &g_AreaCells[row][col];
                const unsigned slot = cell->prim_slot & AREA_CELL_PRIM_MASK;
                if (slot != 0 && slot < DECOMP_CELL_STORAGE)
                {
                    NameFieldSurface(slot, cell, kFieldSurfaceTop);
                    NameFieldSurface(g_AreaCellPrims[slot][1].pad1, cell, kFieldSurfaceEastWall);
                    NameFieldSurface(g_AreaCellPrims[slot][1].pad2, cell, kFieldSurfaceSouthWall);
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
        entry->anchored = (u8)anchored;
        entry->buffer = g_GfxBufferIndex;
        entry->first_part = s_part_count;
        entry->part_count = 0;
    }

    void Port_BeginFieldSprite(const void* actor)
    {
        const auto* sprite = static_cast<const Actor*>(actor);
        BeginFieldOwner(actor, 1, sprite->screen_x, sprite->screen_y);
    }

    void Port_BeginFieldModel(const void* owner)
    {
        BeginFieldOwner(owner, 0, 0, 0);
    }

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
                return entry->buffer == g_GfxBufferIndex ? entry : NULL;
            }
        }
        return NULL;
    }

    static void RefreshFieldSurfaces(void)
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
        return (packed ^ (packed >> 16)) % DECOMP_CELL_STORAGE;
    }

    static void IndexSurfaces(u8 buffer)
    {
        if (s_index_frame == g_FrameCount && s_index_buffer == buffer)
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

    void RecordSurface(const void* first, const PreciseVertex* screen)
    {
        if (!first)
        {
            s_index_buffer = -1;
            s_field_surfaces_frame = ~g_FrameCount;
            s_field_owner_count = 0;
            s_part_count = 0;
            s_field_owner_open = 0;
            s_top = NULL;
            memset(s_surfaces, 0, sizeof(s_surfaces));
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
            const int east = field == offsetof(POLY_FT4, x3);
            surface->corners[0] = s_top->corners[east ? 3 : 2];
            surface->corners[1] = s_top->corners[east ? 1 : 3];
            surface->corners[2] = screen[east ? 2 : 1];
            surface->corners[3] = screen[east ? 1 : 2];
        }
    }

    static const PreciseVertex* LookupPart(const u8* packet)
    {
        const FieldOwner* owner = FindFieldOwner(packet);
        if (!owner || owner->anchored || owner->buffer >= 2)
        {
            return NULL;
        }
        const size_t offset = (size_t)(packet - owner->begin);
        const size_t part = offset / sizeof(POLY_FT4);
        if (part < owner->part_count && offset % sizeof(POLY_FT4) == offsetof(POLY_FT4, r0))
        {
            return s_parts[owner->first_part + part].corners;
        }

        enum
        {
            kFlatQuad = 0x28
        };

        if (packet[offsetof(POLY_F4, code) - offsetof(POLY_F4, r0)] != kFlatQuad ||
            (size_t)(owner->end - packet) < sizeof(POLY_F4) - offsetof(POLY_F4, r0))
        {
            return NULL;
        }
        u32 xy[4];
        memcpy(xy, packet + offsetof(POLY_F4, x0) - offsetof(POLY_F4, r0), sizeof(xy));
        IndexSurfaces(owner->buffer);
        const PreciseVertex* result = NULL;
        for (unsigned slot = s_surface_heads[SurfaceBucket(xy[0])]; slot;
             slot = s_surface_next[slot])
        {
            const PreciseVertex* corners = s_surfaces[slot][owner->buffer].corners;
            if (corners[0].packed != xy[0] || corners[1].packed != xy[1] ||
                corners[2].packed != xy[2] || corners[3].packed != xy[3])
            {
                continue;
            }
            if (result)
            {
                return NULL;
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
            return NULL;
        }
        return ProjectionAt(offset)->corners;
    }

    bool Bof3RaisedSurface(uint64_t name)
    {
        const unsigned role = name & ((1U << kFieldSurfaceRoleBits) - 1U);
        return (name >> kFieldOwnerNameShift) != 0 || role == kFieldSurfaceEastWall ||
               role == kFieldSurfaceSouthWall;
    }

    uint64_t Bof3FieldOwner(const void* packet, const int16_t** anchor)
    {
        const FieldOwner* owner = FindFieldOwner(static_cast<const u8*>(packet));
        uint64_t name;
        if (owner == NULL)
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

    u16 Bof3ObservedArea(void)
    {
        return g_GameArea.area_id;
    }

    Bof3WorldState Bof3ReadWorld(void)
    {
        const int has_battle = g_GameMode == GAME_MODE_BATTLE &&
                               g_GameEntrySubstate <= kBattleUpdateStep &&
                               g_Battle.phase.mode <= BATTLE_MODE_RESULT;
        const int live_battlers = has_battle && g_Battle.phase.mode >= BATTLE_MODE_COMMANDS;
        Bof3WorldState world = {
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
        if (live_battlers && g_Battle.enemy_count <= kWorldEnemyCapacity)
        {
            world.is_random = BATTLE_IS_RANDOM();
            for (unsigned slot = 0; slot < g_Battle.enemy_count; ++slot)
            {
                const EnemyBattler* enemy = &g_BattleEnemyBattlers[slot];
                if (!enemy->header.flags || enemy->stats.max_hp == 0)
                {
                    continue;
                }
                world.enemies[world.enemy_count++] = (Bof3WorldEnemy){
                    .slot = enemy->slot,
                    .type = enemy->enemy_id.byte.type,
                    .hp = enemy->hp,
                    .max_hp = enemy->stats.max_hp,
                    .status = enemy->status,
                };
            }
        }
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
            world.party[world.party_count++] = (Bof3WorldPartyMember){
                .id = id,
                .level = member->level,
                .hp = member->hp,
                .max_hp = member->stats.max_hp,
                .ap = member->ap,
                .max_ap = member->stats.max_ap,
            };
        }
        return world;
    }

    // Only compare HP during combat. Party setup and post-battle cleanup replace whole rows.
    void Bof3BattleHealth(u32* current, u32* maximum)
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

    extern OT_TYPE g_GfxLayerLinks[][GFX_LAYER_COUNT];

    int Bof3NativeIsGpuTag(const void* base, unsigned long offset)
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

    int Bof3IsTitleLoad(u8 site)
    {
#ifdef HOOK_RESUME_FIRST_LOAD
        return site == HOOK_RESUME_FIRST_LOAD || site == HOOK_RESUME_GAME_LOAD ||
               site == HOOK_RESUME_TITLE_LOAD;
#else
        (void)site;
        return 0;
#endif
    }

    // Resume immediately after the outer SYS_ThreadWait in Game_UpdateMain.
    // Running its initialization again would erase the restored mode and UI tasks.
    s32 Bof3ResumeGameLoop(void)
    {
        for (;;)
        {
            g_GameModeHandlers[g_GameMode]();
            Game_UpdateClock();
            HOOK_RESUME_SITE(HOOK_RESUME_GAME_LOOP);
            SYS_ThreadWait(1U);
        }
    }

    static int FieldLeaderIsIdle(void)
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

    enum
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

    int Bof3CardSaveReadiness(void)
    {
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return kCardSaveUnavailable;
        }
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
            break;
        default:
            return kCardSaveUnavailable;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_WORLD_MAP)
        {
            return kCardSaveDeferredWorldMap;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_FISHING)
        {
            return kCardSaveDeferredMinigame;
        }
        if ((g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) ||
            g_SaveData.scene_event.mode != SCENE_EVENT_NONE)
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

    int Bof3OpenCardSave(void)
    {
        if (g_SysThreads[0].entry != Game_UpdateMain || g_GameMode != GAME_MODE_FIELD ||
            g_GameRequest != GAME_REQUEST_IDLE || !FieldLeaderIsIdle() || WINDOW_EFFECT_BUSY() ||
            g_SaveData.scene_event.mode != SCENE_EVENT_NONE || !EMI_IsReady())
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

    int Bof3NativeHasResumeSites(void)
    {
#ifdef HOOK_RESUME_MAIN_LOOP
        return 1;
#else
        return 0;
#endif
    }

    void NativeTextSource(uint32_t* file, uint32_t* entry)
    {
        *file = g_EmiStream.requested_slot;
        *entry = (uint32_t)g_EmiStream.next_slot - 2U;
    }

    u32* Bof3NativeEmiStepPtr(void)
    {
        return &g_EmiStep;
    }

    void* Bof3NativeSeqStateA(void)
    {
        return D_80148A50;
    }

    void* Bof3NativeSeqStateB(void)
    {
        return D_8018E268;
    }

    unsigned long Bof3NativeSeqStride(void)
    {
        return (unsigned long)SS_SEQ_TABSIZ;
    }

    unsigned long Bof3NativeSeqCount(void)
    {
        return (unsigned long)(sizeof(D_80148A50) / SS_SEQ_TABSIZ);
    }

    extern void Bof3RetailAreaRunWalk(void);
    extern void Bof3RetailAreaSetWalkVelocity(void);

    enum
    {
        kFieldLeaderFreeMode = 1,
        kFieldSpeedFastRun = 5,
    };

    static int s_fast_run = 0;

    void Bof3SetFastRun(int enabled)
    {
        s_fast_run = enabled != 0;
    }

    static int CanBoostRunSpeed(int include_followers)
    {
        const Actor* self;
        if (!s_fast_run)
        {
            return 0;
        }
        self = (const Actor*)g_Self;
        if (self == NULL || g_Game.current == NULL)
        {
            return 0;
        }
        if ((g_Game.flags & GAME_FLAG_SCRIPT_ACTIVE) != 0 ||
            (g_Game.walk_flags & AREA_WALK_ENTRY_PENDING) != 0)
        {
            return 0;
        }
        if (g_Game.current->u.field.counter.unsigned_value != FIELD_SPEED_RUN)
        {
            return 0;
        }
        if (self == (const Actor*)&g_Game.members[0])
        {
            return self->header.mode == kFieldLeaderFreeMode;
        }
        if (include_followers &&
            (self == (const Actor*)&g_Game.members[1] || self == (const Actor*)&g_Game.members[2]))
        {
            return self->header.mode == kFieldLeaderFreeMode &&
                   g_Game.members[0].header.mode == kFieldLeaderFreeMode;
        }
        return 0;
    }

    void Area_RunWalk(void)
    {
        if (CanBoostRunSpeed(0))
        {
            g_Game.current->u.field.counter.unsigned_value = kFieldSpeedFastRun;
            Bof3RetailAreaRunWalk();
            g_Game.current->u.field.counter.unsigned_value = FIELD_SPEED_RUN;
            return;
        }
        Bof3RetailAreaRunWalk();
    }

    void Area_SetWalkVelocity(void)
    {
        if (CanBoostRunSpeed(1))
        {
            g_Game.current->u.field.counter.unsigned_value = kFieldSpeedFastRun;
            Bof3RetailAreaSetWalkVelocity();
            g_Game.current->u.field.counter.unsigned_value = FIELD_SPEED_RUN;
            return;
        }
        Bof3RetailAreaSetWalkVelocity();
    }
} // extern "C"
