#include "game/field/field_owners.h"

#include "console/bus/arena.h"
#include "console/gpu/precision.h"
#include "game/field/field_environment.h"

#include "base/math/endian.h"
#include "base/math/hash.h"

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
#include "game/field/field_camera.h"
#include "game/port.h"
#include "game/state.h"

#include "area/area.h"
#include "battle/functions.h"
#include "battle/records.h"
#include "engine/area/map/map.h"
#include "engine/slus/slus.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "precision.h"
#include "slus/data.h"
#include "sys/actor.h"
#include "sys/math.h"

#include <game/item.h>
#include <libgpu.h>
#include <libgte.h>
#include <match/bss_aliases.h>
#include <platform/mem.h>
#include <platform/native/mem.h>
#include <platform/native/types.h>

    // NOLINTNEXTLINE(bugprone-reserved-identifier,readability-identifier-naming)
    extern BattleEffect g_BattleEffects__emi_battle_battle_03[BATTLE_EFFECT_COUNT];

    constexpr std::size_t kQuadCornerCount = 4U;
    constexpr std::size_t kQuadCornerLast = kQuadCornerCount - 1U;
    constexpr unsigned kHalfWordBits = 16U;
    constexpr unsigned kOwnerAnchorWord = 3U;
    constexpr unsigned kOwnerFlagsWord = 4U;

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

    static unsigned s_field_owner_count;
    static u32 s_field_owners_frame;
    static u32 s_field_surfaces[DECOMP_CELL_STORAGE];
    static u32 s_field_surfaces_frame;
    static FieldOwner s_field_owners[kFieldOwnerCapacity];
    static u8 s_field_owner_open;

    static Projection s_surfaces[DECOMP_CELL_STORAGE][2];
    static const Projection* s_top;
    static u16 s_surface_heads[DECOMP_CELL_STORAGE];
    static u16 s_surface_next[DECOMP_CELL_STORAGE];
    static u32 s_index_frame;
    static int s_index_buffer = -1;

    static uint32_t s_battle_role_frame = UINT32_MAX;
    static int s_battle_role_buffer = -1;
    static bool s_battle_role_blocked = false;
    static uint32_t s_battle_party_begin = 0U;
    static uint32_t s_battle_party_end = 0U;
    static uint32_t s_battle_enemy_begin = 0U;
    static uint32_t s_battle_enemy_end = 0U;

    int HasRecentFieldOwners(void)
    {
        return ((g_FrameCount - s_field_owners_frame) <= 1U && s_field_owner_count > 0U) ? 1 : 0;
    }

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

    static void ResetOwnerAndSurfaceCaches()
    {
        ResetFieldEnvironmentCache();
        Port_ClearFieldCameraFrame();
        s_panel_start = nullptr;
        s_panel_tail = nullptr;
        s_icon_count = 0;
        s_label_key = 0;
        s_label_record = nullptr;
        s_field_owner_count = 0;
        s_field_owner_open = 0;
        s_part_count = 0;
        s_index_buffer = -1;
        s_field_surfaces_frame = ~g_FrameCount;
        s_top = nullptr;
        s_battle_role_frame = UINT32_MAX;
        s_battle_role_buffer = -1;
        memset(s_surfaces, 0, sizeof(s_surfaces));
    }

    void RestoreOwners(const u8* data, size_t bytes)
    {
        ResetOwnerAndSurfaceCaches();
        if (data == nullptr || bytes < sizeof(u32) || (bytes - sizeof(u32)) % kOwnerBytes != 0)
        {
            return;
        }
        const size_t count = (bytes - sizeof(u32)) / kOwnerBytes;
        if (count > kFieldOwnerCapacity)
        {
            return;
        }
        const u8* base = GFX_PRIM_BUFFER_START(0);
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
                .first_part = 0U,
                .part_count = 0U,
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

    static bool HasActiveBattleMagicEffect() noexcept
    {
        return std::ranges::any_of(
            g_BattleEffects__emi_battle_battle_03, [](const BattleEffect& effect) noexcept
            { return effect.header.flags != 0U && effect.slot_mode == BATTLE_EFFECT_MODE_MAGIC; });
    }

    static bool AnyBattleFormEffectPlaying() noexcept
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
        if (s_battle_role_frame != g_FrameCount || s_battle_role_buffer != g_GfxBufferIndex)
        {
            s_battle_role_frame = g_FrameCount;
            s_battle_role_buffer = g_GfxBufferIndex;
            s_battle_role_blocked = AnyBattleFormEffectPlaying();
            s_battle_party_begin = PSX_GUEST_ADDR(&g_Game.members[0]);
            s_battle_party_end =
                s_battle_party_begin + (sizeof(g_Game.members[0]) * BATTLE_PARTY_CHARACTERS_COUNT);
            s_battle_enemy_begin = PSX_GUEST_ADDR(&g_BattleEnemyBattlers[0]);
            s_battle_enemy_end =
                s_battle_enemy_begin + (sizeof(g_BattleEnemyBattlers[0]) * BATTLE_ENEMY_SLOT_COUNT);
        }
        if (s_battle_role_blocked)
        {
            return 0U;
        }
        const auto addr = static_cast<uint32_t>(name >> kFieldOwnerNameShift);
        if (addr >= s_battle_party_begin && addr < s_battle_party_end)
        {
            return 1U;
        }
        if (addr >= s_battle_enemy_begin && addr < s_battle_enemy_end)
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
} // extern "C"
