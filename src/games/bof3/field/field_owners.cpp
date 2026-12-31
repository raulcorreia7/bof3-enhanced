#include "games/bof3/field/field_owners.h"

#include "compat/psx/bus/arena.h"
#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "games/bof3/field/combatant_visuals.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/field/field_environment.h"
#include "games/bof3/field/painted_shadows.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

extern "C"
{
#include "game/game.h"
#include "game/state.h"

#include "area/area.h"
#include "battle/functions.h"
#include "battle/records.h"
#include "engine/area/map/map.h"
#include "engine/slus/slus.h"
#include "engine/state/mode/mode.h"
#include "games/bof3/field/field_camera.h"
#include "games/bof3/port.h"
#include "gfx/prim.h"
#include "precision.h"
#include "slus/data.h"
#include "sys/actor.h"
#include "sys/math.h"

#include <game/item.h>
#include <hooks/viewport/cells.h>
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

    static bool WrapBattleGauges(void)
    {
        if (!psx::WideBossFraming() || psx::WidescreenVisibleExtraCols() <= 0)
        {
            return false;
        }
        const auto* stage = bof3::BossFraming(g_GameArea.area_id);
        return stage && stage->wrap_party_panel;
    }

    // The full wing reserves 60 columns on the left. Stack the enemy card and
    // third gauge below its tip and left of the item and ability lists. Only
    // the bottom row extends under the sword arc.
    constexpr int kPartyLeft = -50;
    constexpr int kEnemyTop = 160;
    constexpr int kRowGap = 2;
    constexpr int kEnemyHeight = 21;
    constexpr int kGaugeHeight = 26;
    constexpr int kPartyTop = kEnemyTop + kEnemyHeight + kRowGap;
    constexpr int kRowPitch = kGaugeHeight + kRowGap;

    int Port_WrapPartyPanel(s16* x, s16* y, s16* last_x, s16* last_y)
    {
        if (!WrapBattleGauges())
        {
            return 0;
        }
        // Both rows enter from below in the same time as the single retail row.
        constexpr int kRestY = 200;
        constexpr int kSlideStep = 4;
        constexpr int kExtraStep = 3;
        const int slide = *y - kRestY;
        *last_x = kPartyLeft;
        *last_y = static_cast<s16>(kPartyTop + slide + slide * kExtraStep / kSlideStep);
        *x = kPartyLeft;
        *y = static_cast<s16>(*last_y + kRowPitch);
        return 1;
    }

    void Port_FixedEnemyCard(s32* x, s32* y)
    {
        if (WrapBattleGauges())
        {
            *x = kPartyLeft;
            *y = kEnemyTop;
        }
    }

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

    struct Projection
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
        u16 pose;
        u16 decal_slot;
        psx::FieldProjection projection;
        unsigned first_part;
        unsigned part_count;
        SpriteSample sample;
        psx::SpriteState sprite;
        psx::SpriteFade fade;
        bof3::PaintedShadow shadow;
        bool shadow_known;
    };

    static unsigned s_field_owner_count;
    static u32 s_field_owners_frame;
    static u32 s_field_surfaces[DECOMP_CELL_STORAGE];
    static u32 s_field_surfaces_frame;
    static FieldOwner s_field_owners[kFieldOwnerCapacity];
    static u8 s_field_owner_open;
    // A scaled actor emits one FT4 per cell, bounded by the current primitive bank.
    static psx::SpriteEdges s_cell_edges[GFX_PRIM_PAGE_BYTES / sizeof(POLY_FT4)];
    static unsigned s_edge_count;
    static const Actor* s_scaled_actor;

    // The extra cells carry the same camera-space corners as the original ring.
    // Only the prefix used since the last reset needs committed memory.
    static Projection s_surfaces[DECOMP_CELL_STORAGE + VIEWPORT_EXT_CELL_CAPACITY]
                                [GFX_BUFFER_COUNT];
    static const Projection* s_top;
    static size_t s_used_surfaces;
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

    // A snapshot can outlive the mask resolution or lighting setting. OWNR
    // stores the viewport, weather integrator and offsets into both draw banks.
    struct OwnerHeader
    {
        u32 frame;
        u16 count;
        u16 edge_count;
        FieldViewState view;
    };

    static_assert(sizeof(FieldViewState) == 72 && offsetof(FieldViewState, accum_x) == 40);
    static_assert(sizeof(OwnerHeader) == 2 * sizeof(u32) + sizeof(FieldViewState));
    static_assert(std::size(s_cell_edges) <= UINT16_MAX && sizeof(psx::SpriteEdges) == 3);

    // Each draw bank can retain a different camera between two camera updates.
    // Later effects and UI draws can replace the GTE registers before a save.
    struct TerrainView
    {
        s32 translation[3];
        float focal;
        float cx;
        float cy;
        s16 rotation[3][3];
        u16 count;
    };

    // The guest already stores packed screen coordinates in the quads. Only
    // the signed GTE input coordinates are needed to recover subpixels and Z.
    struct TerrainSurface
    {
        u16 slot;
        u16 banks;
        std::array<std::array<u16, 3>, kQuadCornerCount> xyz;
    };

    using TerrainViews = std::array<TerrainView, GFX_BUFFER_COUNT>;
    static_assert(GFX_BUFFER_COUNT == 2 && std::size(s_surfaces) <= UINT16_MAX);
    static_assert(sizeof(TerrainView) == 44 && sizeof(TerrainSurface) == 28);
    static_assert(sizeof(TerrainViews) == GFX_BUFFER_COUNT * sizeof(TerrainView));
    static TerrainViews s_terrain_views{};
    static std::array<u32, GFX_BUFFER_COUNT> s_terrain_frames{};

    static void RememberTerrainView(const PreciseVertex& corner)
    {
        const auto bank = g_GfxBufferIndex;
        if (bank >= GFX_BUFFER_COUNT || corner.focal <= 0.0F)
        {
            return;
        }
        auto& view = s_terrain_views[bank];
        if (view.focal > 0.0F && s_terrain_frames[bank] == g_FrameCount)
        {
            return;
        }
        MATRIX matrix{};
        ReadRotMatrix(&matrix);
        memcpy(view.rotation, matrix.m, sizeof(matrix.m));
        memcpy(view.translation, matrix.t, sizeof(matrix.t));
        view.focal = corner.focal;
        view.cx = corner.cx;
        view.cy = corner.cy;
        s_terrain_frames[bank] = g_FrameCount;
    }

    static void RefreshFieldSurfaces();

    static u32 TerrainXY(const POLY_FT4& quad, size_t i)
    {
        constexpr std::array offsets{offsetof(POLY_FT4, x0), offsetof(POLY_FT4, x1),
                                     offsetof(POLY_FT4, x2), offsetof(POLY_FT4, x3)};
        u32 value;
        memcpy(&value, reinterpret_cast<const u8*>(&quad) + offsets[i], sizeof(value));
        return value;
    }

    static bool ReadTerrainSurface(size_t slot, unsigned bank, const POLY_FT4& quad,
                                   TerrainSurface& surface)
    {
        constexpr unsigned kVertexZShift = 2 * kHalfWordBits;
        if (s_terrain_views[bank].focal <= 0.0F)
        {
            return false;
        }
        for (size_t i = 0; i < kQuadCornerCount; ++i)
        {
            const auto& v = s_surfaces[slot][bank].corners[i];
            if (!v.source || v.packed != TerrainXY(quad, i))
            {
                return false;
            }
            surface.xyz[i] = {static_cast<u16>(v.source),
                              static_cast<u16>(v.source >> kHalfWordBits),
                              static_cast<u16>(v.source >> kVertexZShift)};
        }
        surface.slot = static_cast<u16>(slot);
        surface.banks = static_cast<u16>(1U << bank);
        return true;
    }

    static size_t CaptureTerrain(u8* out)
    {
        if (!s_used_surfaces)
        {
            return 0;
        }
        RefreshFieldSurfaces();
        const auto* ext = Area_GetExtendedPrims();
        const auto live = bof3::FieldPackets().active_bytes / sizeof(*ext);
        const auto limit = std::min(s_used_surfaces, DECOMP_CELL_STORAGE + live);
        auto views = s_terrain_views;
        size_t bytes = sizeof(views);
        for (size_t slot = 1; slot < limit; ++slot)
        {
            if (slot < DECOMP_CELL_STORAGE && !s_field_surfaces[slot])
            {
                continue;
            }
            const auto& pair = slot < DECOMP_CELL_STORAGE ? g_AreaCellPrims[slot]
                                                          : ext[slot - DECOMP_CELL_STORAGE];
            TerrainSurface records[GFX_BUFFER_COUNT]{};
            unsigned n = 0;
            for (unsigned bank = 0; bank < GFX_BUFFER_COUNT; ++bank)
            {
                if (ReadTerrainSurface(slot, bank, pair[bank], records[n]))
                {
                    ++views[bank].count;
                    ++n;
                }
            }
            if (n == 2 && records[0].xyz == records[1].xyz)
            {
                records[0].banks |= records[1].banks;
                n = 1;
            }
            if (out && n)
            {
                memcpy(out + bytes, records, n * sizeof(TerrainSurface));
            }
            bytes += n * sizeof(TerrainSurface);
        }
        if (bytes == sizeof(views))
        {
            return 0;
        }
        if (out)
        {
            for (auto& view : views)
            {
                if (!view.count)
                {
                    view = {};
                }
            }
            memcpy(out, &views, sizeof(views));
        }
        return bytes;
    }

    static bool ValidateTerrain(std::span<const u8> data)
    {
        if (data.empty())
        {
            return true;
        }
        if (data.size() <= sizeof(TerrainViews) ||
            (data.size() - sizeof(TerrainViews)) % sizeof(TerrainSurface) != 0)
        {
            return false;
        }
        TerrainViews views{};
        memcpy(&views, data.data(), sizeof(views));
        constexpr float kMaxCenter = 32769.0F;
        for (const auto& view : views)
        {
            if (!(view.focal >= 0.0F && view.focal <= UINT16_MAX &&
                  std::abs(view.cx) <= kMaxCenter && std::abs(view.cy) <= kMaxCenter) ||
                (view.count && view.focal <= 0.0F) || view.count > std::size(s_surfaces))
            {
                return false;
            }
        }
        size_t previous = 0;
        for (size_t pos = sizeof(views); pos < data.size(); pos += sizeof(TerrainSurface))
        {
            TerrainSurface record{};
            memcpy(&record, data.data() + pos, sizeof(record));
            if (!record.slot || record.slot >= std::size(s_surfaces) || !record.banks ||
                record.banks >= (1U << GFX_BUFFER_COUNT))
            {
                return false;
            }
            for (unsigned bank = 0; bank < GFX_BUFFER_COUNT; ++bank)
            {
                if (record.banks & (1U << bank))
                {
                    const auto key = record.slot * GFX_BUFFER_COUNT + bank;
                    if (key <= previous || !views[bank].count)
                    {
                        return false;
                    }
                    previous = key;
                    --views[bank].count;
                }
            }
        }
        return views[0].count == 0 && views[1].count == 0;
    }

    static void RestoreTerrain(std::span<const u8> data)
    {
        if (data.empty())
        {
            return;
        }
        memcpy(&s_terrain_views, data.data(), sizeof(s_terrain_views));
        std::array<MATRIX, GFX_BUFFER_COUNT> matrices{};
        for (unsigned bank = 0; bank < GFX_BUFFER_COUNT; ++bank)
        {
            auto& view = s_terrain_views[bank];
            auto& matrix = matrices[bank];
            memcpy(matrix.m, view.rotation, sizeof(matrix.m));
            memcpy(matrix.t, view.translation, sizeof(matrix.t));
            view.count = 0;
        }
        const auto* ext = Area_GetExtendedPrims();
        for (size_t pos = sizeof(TerrainViews); pos < data.size(); pos += sizeof(TerrainSurface))
        {
            TerrainSurface record{};
            memcpy(&record, data.data() + pos, sizeof(record));
            const auto slot = record.slot;
            const auto& pair = slot < DECOMP_CELL_STORAGE ? g_AreaCellPrims[slot]
                                                          : ext[slot - DECOMP_CELL_STORAGE];
            s_used_surfaces = slot + 1U;
            for (unsigned bank = 0; bank < GFX_BUFFER_COUNT; ++bank)
            {
                if (!(record.banks & (1U << bank)))
                {
                    continue;
                }
                const auto& view = s_terrain_views[bank];
                for (size_t i = 0; i < kQuadCornerCount; ++i)
                {
                    const auto [x, y, z] = record.xyz[i];
                    const auto xy = x | (static_cast<u32>(y) << kHalfWordBits);
                    auto& v = s_surfaces[slot][bank].corners[i];
                    v = psx::ProjectSource(matrices[bank], xy, z, view.focal, view.cx, view.cy);
                    v.packed = TerrainXY(pair[bank], i);
                }
            }
        }
    }

    // An attachment has no sprite anchor. Its owner record reserves that word
    // for the original terrain slot and two subtexel components.
    constexpr u32 kDecalOwner = 2U;
    static_assert(DECOMP_CELL_STORAGE <= UINT16_MAX);

    // Unanchored billboards use the placement word for the original view depth.
    constexpr u32 kMapSpriteOwner = 4U;
    // Anchored owners also need the placement word for XY and the pose word
    // for the original cell list. A grounded span stores its byte count and Z
    // in the two halves of the range end. Other records keep absolute offsets.
    constexpr u8 kGroundedOwner = kMapSpriteOwner | 1U;

    static bool MapCommandAddress(u32 address)
    {
        return address >= PSX_ARENA_MAP_BUNDLE && address <= PSX_ARENA_AREA_PANEL - sizeof(u32);
    }

    static bool ValidSpriteDepth(float depth)
    {
        return depth > 0.0F && depth <= static_cast<float>(UINT16_MAX);
    }

    struct OwnerPlacement
    {
        u32 value;
        u32 flags;
    };

    static OwnerPlacement EncodePlacement(const FieldOwner& owner)
    {
        if (owner.decal_slot)
        {
            const u32 phase = static_cast<u32>(owner.projection.phase) << kHalfWordBits;
            const u32 step = static_cast<u32>(owner.projection.step)
                             << (kHalfWordBits + BYTE_WIDTH);
            return {owner.decal_slot | phase | step, kDecalOwner};
        }
        if (!owner.anchored && owner.projection.sprite_depth > 0.0F)
        {
            return {std::bit_cast<u32>(owner.projection.sprite_depth), kMapSpriteOwner};
        }
        const u32 anchor = static_cast<u16>(owner.anchor[0]) |
                           (static_cast<u32>(owner.anchor[1]) << kHalfWordBits);
        const u32 edges = owner.anchored ? owner.part_count << BYTE_WIDTH : 0U;
        return {anchor, owner.anchored | edges | (static_cast<u32>(owner.pose) << kHalfWordBits)};
    }

    size_t CaptureOwners(u8* out)
    {
        const auto entries_end =
            sizeof(OwnerHeader) + static_cast<size_t>(s_field_owner_count) * kOwnerBytes;
        const auto edge_bytes = sizeof(psx::SpriteEdges) * s_edge_count;
        if (out)
        {
            const auto base = (uintptr_t)GFX_PRIM_BUFFER_START(0);
            const OwnerHeader header{s_field_owners_frame, static_cast<u16>(s_field_owner_count),
                                     static_cast<u16>(s_edge_count), CaptureFieldView()};
            memcpy(out, &header, sizeof(header));
            for (unsigned i = 0; i < s_field_owner_count; ++i)
            {
                const FieldOwner* owner = &s_field_owners[i];
                auto placement = EncodePlacement(*owner);
                const auto begin =
                    static_cast<u32>(reinterpret_cast<uintptr_t>(owner->begin) - base);
                auto end = static_cast<u32>(reinterpret_cast<uintptr_t>(owner->end) - base);
                const auto depth = owner->projection.sprite_depth;
                if (owner->anchored && ValidSpriteDepth(depth) && end - begin <= UINT16_MAX)
                {
                    placement.flags |= kGroundedOwner;
                    end = (end - begin) | (static_cast<u32>(depth) << kHalfWordBits);
                }
                const u32 words[kOwnerWords] = {
                    begin, end, owner->address, placement.value, placement.flags,
                };
                memcpy(out + sizeof(header) + (static_cast<size_t>(i) * kOwnerBytes), words,
                       sizeof(words));
            }
            memcpy(out + entries_end, s_cell_edges, edge_bytes);
        }
        const auto terrain = entries_end + edge_bytes;
        return terrain + CaptureTerrain(out ? out + terrain : nullptr);
    }

    static unsigned OwnerEdges(u32 flags)
    {
        return static_cast<u8>(flags >> BYTE_WIDTH);
    }

    static u32 DecodeOwnerRange(u32 (&words)[kOwnerWords])
    {
        if (static_cast<u8>(words[kOwnerFlagsWord]) != kGroundedOwner)
        {
            return 0U;
        }
        const u32 depth = words[1] >> kHalfWordBits;
        words[1] = words[0] + static_cast<u16>(words[1]);
        return depth;
    }

    static bool ValidOwnerRanges(const u8* entries, size_t count, size_t edges)
    {
        u32 previous = 0;
        for (size_t i = 0; i < count; ++i)
        {
            u32 words[kOwnerWords];
            memcpy(words, entries + i * kOwnerBytes, sizeof(words));
            const auto cells = OwnerEdges(words[kOwnerFlagsWord]);
            const auto flags = words[kOwnerFlagsWord];
            const auto kind = static_cast<u8>(flags);
            const auto depth = DecodeOwnerRange(words);
            const bool grounded = kind == kGroundedOwner && depth != 0U && depth % 4U == 0U;
            if (words[0] < previous || words[0] >= words[1] || words[1] > 2 * kPrimPageBytes)
            {
                return false;
            }
            if (flags == kDecalOwner)
            {
                const auto slot = static_cast<u16>(words[kOwnerAnchorWord]);
                if (words[2] || slot == 0U || slot >= DECOMP_CELL_STORAGE ||
                    words[1] - words[0] != sizeof(POLY_FT4))
                {
                    return false;
                }
            }
            else if (flags == kMapSpriteOwner)
            {
                if (!MapCommandAddress(words[2]) || words[1] - words[0] != sizeof(POLY_FT4) ||
                    !ValidSpriteDepth(std::bit_cast<float>(words[kOwnerAnchorWord])))
                {
                    return false;
                }
            }
            else if ((!words[2] && flags) || (kind > 1U && !grounded) || cells > edges ||
                     (cells && (!kind || words[1] - words[0] != cells * sizeof(POLY_FT4))))
            {
                return false;
            }
            edges -= cells;
            previous = words[1];
        }
        return edges == 0;
    }

    bool ValidateOwners(const u8* data, size_t bytes)
    {
        if (!data || bytes < sizeof(OwnerHeader))
        {
            return false;
        }
        OwnerHeader header{};
        memcpy(&header, data, sizeof(header));
        const auto entries_end = sizeof(header) + header.count * kOwnerBytes;
        if (header.count > kFieldOwnerCapacity || header.edge_count > std::size(s_cell_edges) ||
            bytes < entries_end + header.edge_count * sizeof(psx::SpriteEdges))
        {
            return false;
        }
        // Each trailing edge differs by at most one dot, including mirrored cells.
        const auto terrain = entries_end + header.edge_count * sizeof(psx::SpriteEdges);
        for (auto i = entries_end; i < terrain; ++i)
        {
            if (std::abs(static_cast<s8>(data[i])) > 1)
            {
                return false;
            }
        }
        return ValidateFieldView(&header.view) &&
               ValidOwnerRanges(data + sizeof(header), header.count, header.edge_count) &&
               ValidateTerrain({data + terrain, bytes - terrain});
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
        s_edge_count = 0;
        s_field_owners_frame = 0;
        s_field_owner_open = 0;
        s_part_count = 0;
        s_index_buffer = -1;
        s_field_surfaces_frame = ~g_FrameCount;
        s_top = nullptr;
        s_battle_role_frame = UINT32_MAX;
        s_battle_role_buffer = -1;
        memset(s_surfaces, 0, s_used_surfaces * sizeof(s_surfaces[0]));
        s_used_surfaces = 0;
        s_terrain_views = {};
        s_terrain_frames = {};
    }

    void RestoreOwners(const u8* data, size_t bytes)
    {
        ResetOwnerAndSurfaceCaches();
        if (!data || bytes < sizeof(u32))
        {
            return;
        }

        if (ValidateOwners(data, bytes))
        {
            OwnerHeader header{};
            memcpy(&header, data, sizeof(header));
            s_field_owners_frame = header.frame;
            s_field_owner_count = header.count;
            RestoreFieldView(&header.view);
            data += sizeof(header);
            memcpy(s_cell_edges, data + header.count * kOwnerBytes,
                   header.edge_count * sizeof(psx::SpriteEdges));
            const auto terrain =
                header.count * kOwnerBytes + header.edge_count * sizeof(psx::SpriteEdges);
            RestoreTerrain({data + terrain, bytes - sizeof(header) - terrain});
        }
        else
        {
            // Older LITE tails consist of one frame word and a list of owners.
            const size_t count = (bytes - sizeof(u32)) / kOwnerBytes;
            if ((bytes - sizeof(u32)) % kOwnerBytes != 0 || count > kFieldOwnerCapacity ||
                !ValidOwnerRanges(data + sizeof(u32), count, 0))
            {
                return;
            }
            memcpy(&s_field_owners_frame, data, sizeof(u32));
            s_field_owner_count = static_cast<unsigned>(count);
            data += sizeof(u32);
        }
        const u8* base = GFX_PRIM_BUFFER_START(0);
        for (unsigned i = 0; i < s_field_owner_count; ++i)
        {
            u32 words[kOwnerWords];
            memcpy(words, data + static_cast<size_t>(i) * kOwnerBytes, sizeof(words));
            const auto depth = DecodeOwnerRange(words);
            const auto placement = words[kOwnerAnchorWord];
            const bool decal = words[kOwnerFlagsWord] == kDecalOwner;
            psx::FieldProjection projection{};
            projection.sprite_depth = static_cast<float>(depth);
            if (decal)
            {
                projection.phase = static_cast<u8>(placement >> kHalfWordBits);
                projection.step = static_cast<u8>(placement >> (kHalfWordBits + BYTE_WIDTH));
            }
            else if (words[kOwnerFlagsWord] == kMapSpriteOwner)
            {
                projection.sprite_depth = std::bit_cast<float>(placement);
            }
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
                .anchored = static_cast<u8>(words[kOwnerFlagsWord] & 1U),
                .buffer = (u8)(words[0] / kPrimPageBytes),
                .pose = static_cast<u16>(words[kOwnerFlagsWord] >> kHalfWordBits),
                .decal_slot = static_cast<u16>(decal ? placement : 0U),
                .projection = projection,
                .first_part = s_edge_count,
                .part_count = OwnerEdges(words[kOwnerFlagsWord]),
                .sample = {},
                .sprite = {},
                .shadow = {},
                .shadow_known = false,
            };
            s_edge_count += s_field_owners[i].part_count;
        }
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
            s_edge_count = 0;
            s_part_count = 0;
        }
        const u32 address = PSX_GUEST_ADDR(owner);
        s_scaled_actor = nullptr;
        // Repeated water quads share the original edge projection but have
        // no guest model to track between frames.
        const bool anonymous_model = owner == nullptr && !anchored;
        s_field_owner_open =
            (address != 0 || anonymous_model) && s_field_owner_count < kFieldOwnerCapacity;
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
        entry->pose = 0;
        entry->decal_slot = 0;
        entry->projection = {};
        entry->buffer = g_GfxBufferIndex;
        entry->first_part = s_part_count;
        entry->part_count = 0;
        entry->sample = {};
        entry->sprite = {};
        entry->fade = {};
        entry->shadow = {};
        entry->shadow_known = true;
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

    // Camera_Update truncates the rotated view origin before adding the
    // camera offsets. That fraction varies even for a rider moving exactly
    // with the camera. Keep the same signed half-unit origin as the GTE.
    static double CameraFraction(const MATRIX& m, int row)
    {
        if (!Port_HasRecentFieldCameraFrame(g_FrameCount))
        {
            return 0.0;
        }
        const auto half = [](auto value)
        { return static_cast<s16>(static_cast<u32>(value) >> 1U); };
        const double t = TransformCameraRow(m, row, half(g_AreaCameraX), half(g_AreaCameraY),
                                            half(g_AreaCameraHeight));
        return t - std::floor(t);
    }

    // Actor_BuildTransformMatrix truncates a second time at the model origin.
    // Every panel on the same actor needs the same correction before projection.
    static std::array<float, 3> PanelTranslationError(const Actor& actor)
    {
        const MATRIX m = CopyVolatileMatrix(g_CameraMatrix);
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        ActorWorldPosition(&actor, x, y, z);
        const int guest_z = -COORD_INT(actor.pos.z) / 2;
        const auto residual = [&](int row)
        {
            const double guest = TransformCameraRow(m, row, std::floor(x), std::floor(y), guest_z);
            return static_cast<float>(TransformCameraRow(m, row, x, y, z) - std::floor(guest) +
                                      CameraFraction(m, row));
        };
        return {residual(0), residual(1), residual(2)};
    }

    // SYS_ProjectPanelQuads emits individual RTPS results in primitive order.
    // Keep them with their owner before the ordering table sorts the faces.
    static void CapturePanel(FieldOwner& owner)
    {
        if (owner.anchored || owner.part_count || !psx::PrecisionEnabled() ||
            !Port_HasRecentFieldCameraFrame(g_FrameCount) || !g_Self ||
            owner.address != PSX_GUEST_ADDR(g_Self) ||
            !(SELF(Actor)->active_flags & ACTOR_ACTIVE_READY))
        {
            return;
        }
        const auto bytes = static_cast<size_t>(owner.end - owner.begin);
        const auto count = bytes / sizeof(POLY_FT4);
        if (bytes % sizeof(POLY_FT4) || count > std::size(s_parts) - s_part_count)
        {
            return;
        }

        const auto [dx, dy, dz] = PanelTranslationError(*SELF(Actor));
        for (size_t i = 0; i < count; ++i)
        {
            const auto* q = reinterpret_cast<const POLY_FT4*>(owner.begin + i * sizeof(POLY_FT4));
            const void* xy[] = {&q->x0, &q->x1, &q->x2, &q->x3};
            auto& corners = s_parts[s_part_count + i].corners;
            if (!psx::FindProjectedVertices(xy, kQuadCornerCount, corners))
            {
                return;
            }
            for (auto& v : corners)
            {
                v.view_x += dx;
                v.view_y += dy;
                v.depth += dz;
                v.x = v.cx + v.focal * v.view_x / v.depth;
                v.y = v.cy + v.focal * v.view_y / v.depth;
            }
        }
        owner.part_count = static_cast<unsigned>(count);
        s_part_count += owner.part_count;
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
        const double view_z = TransformCameraRow(m, 2, vx, vy, vz) + CameraFraction(m, 2);
        if (view_z <= focal * kCenter)
        {
            return false;
        }
        out_fx = (static_cast<double>(cx) - kCenter) +
                 ((TransformCameraRow(m, 0, vx, vy, vz) + CameraFraction(m, 0)) * focal / view_z);
        out_fy = (static_cast<double>(cy) - kCenter) +
                 ((TransformCameraRow(m, 1, vx, vy, vz) + CameraFraction(m, 1)) * focal / view_z);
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

    // The actor keeps the sheet cell and palette of its area record, but not the record's id.
    // A flash or a fade can move the actor to a copied palette, so the palette only breaks ties.
    static bof3::PaintedShadow AreaSpriteShadow(const Actor& actor)
    {
        if (g_SceneActorDefs == nullptr)
        {
            return {};
        }
        const AreaActorDef* found = nullptr;
        constexpr std::size_t kMaxSceneRecords = 255U;
        const auto count = std::min<std::size_t>(
            static_cast<std::size_t>(std::max<int>(g_AreaSceneRecordCount, 0)), kMaxSceneRecords);
        for (std::size_t i = 0; i < count; ++i)
        {
            const AreaActorDef& def = g_SceneActorDefs[i];
            if (def.texture_page != actor.sheet_page || def.texture_v != actor.sheet_row ||
                def.texture_mode != actor.palette_8bit ||
                def.script_section != actor.script_section)
            {
                continue;
            }
            if (static_cast<u8>(def.clut_select) == actor.clut_select)
            {
                return bof3::PaintedShadowFor(def.id);
            }
            if (found == nullptr)
            {
                found = &def;
            }
        }
        // Spell effects and other private sheets have no record and no known shadow.
        return found != nullptr ? bof3::PaintedShadowFor(found->id) : bof3::PaintedShadow{};
    }

    static bof3::PaintedShadow ActorShadow(const Actor& actor)
    {
        constexpr unsigned kPartyBank = 1U;
        constexpr unsigned kOffscreen = 8U;
        // An off-screen actor becomes a texture for a later draw and casts nothing itself.
        if ((actor.active_flags & kOffscreen) != 0U)
        {
            return {};
        }
        auto shadow = (actor.active_flags & kPartyBank) != 0U ? bof3::kDefaultPaintedShadow
                                                              : AreaSpriteShadow(actor);
        if (shadow.min_y != bof3::PaintedShadow::kAnyRow && actor.scale_flag != 0)
        {
            const auto scaled = (static_cast<s64>(shadow.min_y) * actor.scale.y) >> kHalfWordBits;
            shadow.min_y = static_cast<s16>(std::clamp<s64>(scaled, INT16_MIN + 1, INT16_MAX));
        }
        return shadow;
    }

    static psx::HiddenSlots CellShadow(const FieldOwner& owner, const void* packet)
    {
        if (!owner.shadow_known && owner.address == 0U)
        {
            return {};
        }
        const auto shadow =
            owner.shadow_known ? owner.shadow : ActorShadow(*MEM_PTR(const Actor, owner.address));
        if (shadow.min_y != bof3::PaintedShadow::kAnyRow)
        {
            if (packet == nullptr)
            {
                return shadow.slots;
            }
            // The first corner follows the color word in both the sprite and the quad packets.
            s16 top = 0;
            memcpy(&top, static_cast<const u8*>(packet) + offsetof(SPRT, y0) - offsetof(SPRT, r0),
                   sizeof(top));
            if (top - owner.anchor[1] < shadow.min_y)
            {
                return {};
            }
        }
        return shadow.slots;
    }

    // Actor_PaletteFadesApply redirects the actor to a temporary copy. Its saved selector
    // names the original colours even on the first frame of a replacement animation.
    static psx::SpriteFade CaptureSpriteFade(const Actor& actor)
    {
        for (const auto& fade : g_PaletteFades)
        {
            if (!(fade.flags & PALETTE_FADE_ACTIVE) || fade.target != PALETTE_OWNER(&actor) ||
                fade.cell_index != actor.clut_select || fade.table_index >= PALETTE_FADE_TYPE_COUNT)
            {
                continue;
            }
            const auto cells = s_PaletteFadeDivisors[fade.table_index];
            if (cells)
            {
                const int x = (fade.saved_byte % cells) * s_PaletteFadeScales[fade.table_index];
                const int y = STAGE_PALETTE_Y + fade.saved_byte / cells;
                return {.source_clut = getClut(x, y),
                        .count = static_cast<u16>(s_PaletteFadeCounts[fade.table_index] * 16),
                        .offset = {fade.offset.r, fade.offset.g, fade.offset.b}};
            }
        }
        return {};
    }

    // Only the three sprite banks contain pose lists. Other tasks reuse the actor fields
    // for unrelated data, including pointers into different guest arenas.
    static psx::SpriteState CaptureSpriteState(const Actor& actor)
    {
        const auto table = reinterpret_cast<uintptr_t>(actor.range_54.table);
        const auto script = reinterpret_cast<uintptr_t>(actor.script);
        for (auto bank :
             {psx::ArenaID::AreaScripts, psx::ArenaID::BattleScripts, psx::ArenaID::PartySprites})
        {
            const auto& arena = psx::kArenaTable[static_cast<std::size_t>(bank)];
            const auto* base = MEM_PTR(u8, arena.ps1_base);
            const auto start = reinterpret_cast<uintptr_t>(base);
            if (table - start >= arena.size)
            {
                continue;
            }
            const auto at = table - start + actor.frame_cells;
            if (at >= arena.size)
            {
                return {};
            }
            const auto length = base[at] * sizeof(SpriteCell);
            if (length > arena.size - at - 1U)
            {
                return {};
            }
            u8 tick = 0;
            if (actor.script_pc >= 2 && actor.script_pc <= 2U * actor.script_step_count &&
                script - start < arena.size && script - start + actor.script_pc <= arena.size)
            {
                const auto duration = actor.script[actor.script_pc - 2];
                if (duration < 128 && duration >= actor.anim_delay)
                {
                    tick = static_cast<u8>(duration - actor.anim_delay);
                }
            }
            return {.tick = g_FrameCount,
                    .area = g_GameArea.area_id,
                    .section = actor.script_section,
                    .pose = actor.frame_cells,
                    .encounter =
                        static_cast<u16>(g_GameMode == GAME_MODE_BATTLE ? g_Battle.encounter : 0),
                    .action = actor.script_record,
                    .actor_state = actor.header.mode,
                    .step_tick = tick,
                    .active = true,
                    .cells = {base + at + 1U, length}};
        }
        return {};
    }

    // NOLINTNEXTLINE(readability-identifier-naming)
    void Port_BeginFieldSprite(const void* actor)
    {
        const auto* sprite = static_cast<const Actor*>(actor);
        BeginFieldOwner(actor, 1, sprite->screen_x, sprite->screen_y);
        if (s_field_owner_open)
        {
            FieldOwner* entry = &s_field_owners[s_field_owner_count];
            entry->shadow = ActorShadow(*sprite);
            constexpr unsigned kOffscreenActorFlag = 8U;
            if ((sprite->active_flags & kOffscreenActorFlag) == 0U)
            {
                entry->sprite = CaptureSpriteState(*sprite);
                entry->fade = CaptureSpriteFade(*sprite);
                s_scaled_actor = sprite->scale_flag ? sprite : nullptr;
                double wx = 0.0;
                double wy = 0.0;
                double wz = 0.0;
                ActorWorldPosition(sprite, wx, wy, wz);
                entry->world_x = static_cast<float>(wx);
                entry->world_y = static_cast<float>(wy);
                entry->world_z = static_cast<float>(wz);
                entry->has_world_pos = 1U;
                // The same RotTransPers that positioned these cells returned SZ3 / 4.
                // The floor visible beneath a hidden boot can be a table or railing.
                constexpr int kMaxOtz = UINT16_MAX / 4;
                if (sprite->screen_depth > 0 && sprite->screen_depth <= kMaxOtz)
                {
                    entry->projection.sprite_depth =
                        bof3::FallbackDepthViewZ(static_cast<s16>(sprite->screen_depth));
                }
                // Capture the pose that owns the submitted packets. By presentation
                // the live battler can already have advanced to a different cell list.
                const auto* stage = bof3::BossFraming(g_GameArea.area_id);
                if (stage && !sprite->mirror &&
                    (!sprite->scale_flag || !stage->sprite.contours.empty()) &&
                    (stage->sprite.slot_bytes ? sprite->vars[2] == stage->sprite.section
                                              : sprite->script_section == stage->sprite.section &&
                                                    (sprite->active_flags & 1U) == 0))
                {
                    const auto scripts = bof3::SpriteScripts(stage->sprite.bank);
                    const auto base = reinterpret_cast<uintptr_t>(scripts.data());
                    const auto table = reinterpret_cast<uintptr_t>(sprite->range_54.table) - base;
                    if (table < scripts.size() && table + sprite->frame_cells < scripts.size())
                    {
                        entry->pose = static_cast<u16>(table + sprite->frame_cells);
                    }
                }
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
    void Port_BeginFieldDecal(const void* cell, unsigned scroll, unsigned drift)
    {
        BeginFieldOwner(nullptr, 0, 0, 0);
        const auto bank = static_cast<unsigned>(g_GfxBufferIndex);
        const auto offset =
            reinterpret_cast<uintptr_t>(cell) - reinterpret_cast<uintptr_t>(g_AreaCellPrims);
        const auto slot = offset / sizeof(g_AreaCellPrims[0]);
        if (!s_field_owner_open || slot == 0U || slot >= DECOMP_CELL_STORAGE ||
            bank >= GFX_BUFFER_COUNT || cell != &g_AreaCellPrims[slot][bank] || drift > UINT16_MAX)
        {
            s_field_owner_open = 0;
            return;
        }
        auto& owner = s_field_owners[s_field_owner_count];
        owner.decal_slot = static_cast<u16>(slot);
        owner.projection = {static_cast<u8>(scroll >> BYTE_WIDTH),
                            static_cast<u8>(drift >> BYTE_WIDTH)};
    }

    // The automatic scale depends on view depth and is only final after
    // Area_DrawObjectSprite. The submitted pose may change before presentation.
    static void CaptureScaledCells(FieldOwner& owner, const Actor& actor)
    {
        const auto* list = actor.range_54.table + actor.frame_cells;
        // The script pointer is signed, but Area_DrawObjectSprite reads a byte count.
        const auto count = static_cast<u8>(list[0]);
        if (s_edge_count + count > std::size(s_cell_edges) ||
            reinterpret_cast<uintptr_t>(owner.end) - reinterpret_cast<uintptr_t>(owner.begin) !=
                count * sizeof(POLY_FT4))
        {
            return;
        }
        bool corrected = false;
        for (unsigned i = 0; i < count; ++i)
        {
            SpriteCell cell{};
            memcpy(&cell, list + 1U + i * sizeof(cell), sizeof(cell));
            const auto size = g_SpriteSizes[cell.size & GFX_SPRITE_SIZE_MASK];
            const psx::SpriteCell source{.x = static_cast<s8>(cell.x),
                                         .y = static_cast<s8>(cell.y),
                                         .w = size.x,
                                         .h = size.y};
            auto& delta = s_cell_edges[s_edge_count + i];
            delta =
                bof3::SharedSpriteEdges(source, actor.scale.x, actor.scale.y, actor.mirror != 0);
            corrected |= !delta.Empty();
        }
        if (corrected)
        {
            owner.first_part = s_edge_count;
            owner.part_count = count;
            s_edge_count += count;
        }
    }

    // NOLINTNEXTLINE(readability-identifier-naming)
    // Area_SceneDrawSprite writes one camera-space point to the scratchpad.
    // The guest expands it to a screen rectangle. Retain the depth for lights
    // without classifying the sprite as a perspective-mapped terrain polygon.
    static void CaptureMapSprite(FieldOwner& owner)
    {
        if (owner.anchored || owner.part_count != 0 ||
            owner.end - owner.begin != sizeof(POLY_FT4) || !MapCommandAddress(owner.address))
        {
            return;
        }
        const auto handler = MEM_PTR(u8, owner.address)[3];
        if (handler >= AREA_CELL_DRAW_HANDLER_COUNT ||
            g_AreaCellDrawHandlers[handler] != Area_SceneDrawSprite)
        {
            return;
        }
        const void* screen = &g_ScratchPad.screen;
        PreciseVertex center{};
        if (psx::FindProjectedVertices(&screen, 1, &center) && ValidSpriteDepth(center.depth))
        {
            owner.projection.sprite_depth = center.depth;
        }
    }

    void Port_EndFieldDraw(void)
    {
        if (!s_field_owner_open)
        {
            return;
        }
        auto& owner = s_field_owners[s_field_owner_count];
        if (owner.begin != g_GfxPrimCursor)
        {
            owner.end = g_GfxPrimCursor;
            CapturePanel(owner);
            CaptureMapSprite(owner);
            if (s_scaled_actor)
            {
                CaptureScaledCells(owner, *s_scaled_actor);
                owner.shadow = ActorShadow(*s_scaled_actor);
            }
            s_field_owner_count++;
        }
        s_field_owner_open = 0;
        s_scaled_actor = nullptr;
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

    static Projection* ProjectionAt(const void* packet, size_t& field)
    {
        size_t offset = (uintptr_t)packet - (uintptr_t)g_AreaCellPrims;
        if (offset >= sizeof(g_AreaCellPrims))
        {
            const size_t wide = (uintptr_t)packet - (uintptr_t)Area_GetExtendedPrims();
            if (wide >= VIEWPORT_EXT_CELL_CAPACITY * sizeof(g_AreaCellPrims[0]))
            {
                return nullptr;
            }
            offset = sizeof(g_AreaCellPrims) + wide;
        }
        field = offset % sizeof(POLY_FT4);
        const size_t slot = offset / sizeof(g_AreaCellPrims[0]);
        s_used_surfaces = std::max(s_used_surfaces, slot + 1U);
        return &s_surfaces[slot][(offset / sizeof(POLY_FT4)) % GFX_BUFFER_COUNT];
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
        s_edge_count = 0;
        s_part_count = 0;
        s_field_owner_open = 0;
        s_top = nullptr;
        memset(s_surfaces, 0, s_used_surfaces * sizeof(s_surfaces[0]));
        s_used_surfaces = 0;
        s_terrain_views = {};
        s_terrain_frames = {};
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
        size_t field;
        Projection* surface = ProjectionAt(first, field);
        if (!surface)
        {
            RecordPart(first, screen);
            return;
        }
        s_index_buffer = -1;
        if (field == offsetof(POLY_FT4, x1))
        {
            RememberTerrainView(screen[0]);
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

    static const PreciseVertex* LookupFieldProjection(const void* packet,
                                                      psx::FieldProjection& projection)
    {
        const auto* owner = FindFieldOwner(static_cast<const u8*>(packet));
        if (owner && owner->anchored)
        {
            projection = owner->projection;
            return nullptr;
        }
        if (!owner || owner->begin + offsetof(POLY_FT4, r0) != packet ||
            owner->end - owner->begin != sizeof(POLY_FT4))
        {
            return nullptr;
        }
        projection = owner->projection;
        if (!owner->decal_slot)
        {
            return nullptr;
        }
        return s_surfaces[owner->decal_slot][owner->buffer].corners;
    }

    const PreciseVertex* LookupSurface(const void* packet)
    {
        size_t field;
        const Projection* surface = ProjectionAt(packet, field);
        if (!surface)
        {
            return LookupPart(static_cast<const u8*>(packet));
        }
        return field == offsetof(POLY_FT4, r0) ? surface->corners : nullptr;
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
               core::endian::ReadLe16(sample.script + offset) == sample.cells;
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
        const auto scripts = core::endian::ReadLe32(sample.section + kScripts);
        const auto end = core::endian::ReadLe32(sample.section + kDispatch);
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
        return core::hash::Fnv1a64Update(core::hash::Fnv1a64({sample.section, end}), suffix);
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

    uint8_t BattleCombatantSlot(uint64_t name)
    {
        if (name == 0U)
        {
            return 0U;
        }
        const auto addr = static_cast<uint32_t>(name >> kFieldOwnerNameShift);
        if (g_GameMode != GAME_MODE_BATTLE)
        {
            return addr == PSX_GUEST_ADDR(&g_Game.members[0]) ? 1U : 0U;
        }
        const uint32_t party_begin = PSX_GUEST_ADDR(&g_Game.members[0]);
        const uint32_t party_stride = static_cast<uint32_t>(sizeof(g_Game.members[0]));
        const uint32_t party_end = party_begin + (party_stride * BATTLE_PARTY_CHARACTERS_COUNT);
        if (addr >= party_begin && addr < party_end)
        {
            return static_cast<uint8_t>(1U + ((addr - party_begin) / party_stride));
        }
        const uint32_t enemy_begin = PSX_GUEST_ADDR(&g_BattleEnemyBattlers[0]);
        const uint32_t enemy_stride = static_cast<uint32_t>(sizeof(g_BattleEnemyBattlers[0]));
        const uint32_t enemy_end = enemy_begin + (enemy_stride * BATTLE_ENEMY_SLOT_COUNT);
        if (addr >= enemy_begin && addr < enemy_end)
        {
            return static_cast<uint8_t>(1U + BATTLE_PARTY_CHARACTERS_COUNT +
                                        ((addr - enemy_begin) / enemy_stride));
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
        if (owner->address == 0)
        {
            return 0;
        }
        name = (uint64_t)owner->address << kFieldOwnerNameShift;
        if (owner->anchored)
        {
            *anchor = owner->anchor;
            return name;
        }
        return name | (uint32_t)((const u8*)packet - owner->begin);
    }

    void SpritePlacement(const void* packet, psx::PrimitiveOwner* placement)
    {
        const auto* owner = FindFieldOwner(static_cast<const u8*>(packet));
        if (owner && owner->anchored)
        {
            placement->sub_x = owner->sub_x;
            placement->sub_y = owner->sub_y;
            placement->world_x = owner->world_x;
            placement->world_y = owner->world_y;
            placement->world_z = owner->world_z;
            placement->has_world_pos = owner->has_world_pos != 0;
            placement->pose = owner->pose;
            // The snapshot stores packet ranges, not the actor data derived for a draw.
            // Recover it for the queued pose before the next game update populates the cache.
            if (!owner->shadow_known && owner->address)
            {
                const auto& actor = *MEM_PTR(const Actor, owner->address);
                placement->sprite = CaptureSpriteState(actor);
                placement->fade = CaptureSpriteFade(actor);
            }
            else
            {
                placement->sprite = owner->sprite;
                placement->fade = owner->fade;
            }
            placement->painted_shadow = CellShadow(*owner, packet);
            if (owner->part_count)
            {
                const auto offset =
                    reinterpret_cast<uintptr_t>(packet) - reinterpret_cast<uintptr_t>(owner->begin);
                placement->edges = s_cell_edges[owner->first_part + offset / sizeof(POLY_FT4)];
            }
        }
    }
} // extern "C"

void bof3::FrameBossStage(FieldEnvironment& environment) noexcept
{
    const auto* stage = BossFraming(environment.area_id);
    const int extra = psx::WidescreenVisibleExtraCols();
    if (!stage ||
        (stage->anchor == SceneAnchorCenter && !stage->top_extent && !stage->left_extent) ||
        extra <= 0 || !HasRecentFieldOwners())
    {
        return;
    }
    // The projected actor exists only after its transformation, even when
    // dialogue and battle share the same area and camera.
    for (const auto& owner : std::span(s_field_owners).first(s_field_owner_count))
    {
        if (owner.pose)
        {
            // Narrow displays can borrow from the guard band to fit the tip.
            const int dx = std::clamp<int>(
                stage->left_extent - owner.anchor[0] - extra, 0,
                std::min(extra + psx::kWidescreenRenderGuardCols, SceneFullMargin - 1));
            const bool centered = stage->anchor == SceneAnchorCenter;
            environment.stage_anchor =
                static_cast<s8>(centered ? dx : stage->anchor * SceneFullMargin);
            environment.scenery_limits = FieldSceneryLimits(extra + (centered ? dx : extra));
            if (stage->top_extent)
            {
                environment.stage_top = static_cast<u8>(
                    std::clamp<int>(stage->top_extent - owner.anchor[1], 0, UINT8_MAX));
            }
            return;
        }
    }
}

void bof3::RegisterFieldOwners() noexcept
{
    psx::SetProjectionHooks({&RecordSurface, &LookupSurface, &LookupFieldProjection});
    const psx::SceneOwnerHooks owners{
        .raised = &RaisedSurface,
        .battle_role = &BattleCombatantRole,
        .combatant_slot = &BattleCombatantSlot,
        .capture = &CaptureOwners,
        .validate = &ValidateOwners,
        .restore = &RestoreOwners,
        .item_key = &ItemIconPacketKey,
        .sprite_key = &SpriteStepPacketKey,
        .sprite_placement = &SpritePlacement,
        .sprite_cells = &FieldSpriteCells,
        .sprite_pose = &QueryFieldSpritePose,
        .sprite_cells_filtered = &FieldSpriteCellsFiltered,
        .packets = &FieldPackets,
    };
    RestoreOwners(nullptr, 0);
    psx::SetPrimitiveOwner(&FieldOwnerLookup, owners);
}
