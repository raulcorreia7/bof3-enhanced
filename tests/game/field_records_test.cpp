#include "game/descriptor.h"
#include "game/dev/dev_room_internal.h"
#include "game/feedback/feedback_queue.h"
#include "game/field/field_camera.h"
#include "game/field/field_environment.h"
#include "game/field/field_owners.h"
#include "game/field/tailored_auras.h"
#include "game/formulas/data_encounter_tiers.h"
#include "game/mods/mod_records.h"
#include "game/party/party_lineup_sync.h"
#include "game/qol/auto_battle.h"
#include "game/qol/hud.h"
#include "game/text/text_runtime.h"
#include "game/text/text_service.h"

#include "engine/modding/script/records.h"
#include "engine/scaling/formulas.h"
#include "hooks/mods.h"
#include "psx/gpu/precision.h"
#include "psx/gpu/video.h"
#include "sdk/runtime/dev_room.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <doctest.h>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

extern "C"
{
#include <area/area.h>
#include <area/map.h>
#include <battle/records.h>
#include <common/fixed.h>
#include <common/util.h>
#include <engine/input/pad/pad.h>
#include <engine/slus/slus.h>
#include <engine/state/mode/mode.h>
#include <game/ability.h>
#include <game/character.h>
#include <game/enemy.h>
#include <game/functions.h>
#include <game/game.h>
#include <game/state.h>
#include <gfx/prim.h>
#include <inline_c.h>
#include <libgpu.h>
#include <match/bss_aliases.h>
#include <menu/gameui.h>
#include <menu/panel.h>
#include <menu/save_data.h>
#include <platform/native/types.h>
#include <sys/actor.h>
#include <sys/sched.h>

    void Battle_ApplyQueuedHit__emi_battle_battle_15(void);
    const void* WorldEnd(const void* root, FieldEnvironment* environment);
}

namespace
{
ModRecord Record(const char* domain, int index = 0)
{
    ModRecord result{};
    CHECK(ModView(domain, index, &result));
    return result;
}

ModField Find(const ModRecord& record, std::string_view name)
{
    for (const auto& field : std::span(record.fields, record.count))
    {
        if (field.name == name)
        {
            return field;
        }
    }
    FAIL_CHECK("missing field");
    return {};
}

void EnterMode(GameMode mode)
{
    auto& entry = g_SysThreads[0].tail.game_entry;
    entry.state = mode;
    entry.request = GAME_REQUEST_IDLE;
    g_Game.walk_flags = 0;
}

void CheckReadOnlyLeader()
{
    const auto view = Record("field");
    for (const auto* name : {"x", "y", "z", "facing"})
    {
        const auto field = Find(view, name);
        CHECK(field.minimum > field.maximum);
    }
    CHECK(Find(view, "z").minimum < 0);
}

// The animation table stores a byte count followed by signed cell offsets.
// A 128-cell pose exercises the high bit of the unsigned count.
TEST_CASE("Field sprite joins survive a pose change and owner checkpoint")
{
    constexpr std::size_t kColumns = 16;
    constexpr std::size_t kCount = kColumns * 8;
    constexpr int kScale = 13 * (COORD_ONE / 16);
    std::array<s8, 1 + kCount * sizeof(SpriteCell)> list{};
    list[0] = static_cast<s8>(kCount);
    for (std::size_t i = 0; i < kCount; ++i)
    {
        const auto x = static_cast<int>(i % kColumns) * 8 - 56;
        const auto y = static_cast<int>(i / kColumns) * 8 - 24;
        const SpriteCell cell{0, static_cast<u8>(x), static_cast<u8>(y), 0, 0};
        std::memcpy(list.data() + 1 + i * sizeof(cell), &cell, sizeof(cell));
    }
    const auto previous = g_Self;
    const auto head = g_GfxOTHeads[0];
    const auto cursor = g_GfxPrimCursor;
    static Actor actor{};
    actor.screen_x = 160;
    actor.screen_y = 120;
    const auto flags = g_AreaDrawFlags;
    const auto count = g_AreaDrawActorCount;
    const auto first = g_AreaDrawActors[0];
    g_AreaDrawFlags = AREA_DRAW_SORTED_RECORDS;
    g_AreaDrawActorCount = 1;
    g_AreaDrawActors[0] = &actor;
    for (const int sign : {-1, 1})
    {
        for (const bool mirror : {false, true})
        {
            bof3::RegisterFieldOwners();
            actor.scale_flag = 2;
            actor.scale.x = actor.scale.y = sign * kScale;
            actor.mirror = mirror;
            actor.range_54.table = list.data();
            static OT_TYPE root{};
            g_GfxOTHeads[0] = &root;
            auto* start = GFX_PRIM_BUFFER_START(g_GfxBufferIndex);
            g_GfxPrimCursor = start;
            Area_DrawActors();
            CHECK(g_GfxPrimCursor == start + kCount * sizeof(POLY_FT4));
            actor.range_54.table = nullptr;
            actor.mirror = !mirror;
            std::vector<std::uint8_t> owners;
            psx::AppendSceneOwners(owners);
            CHECK(psx::ValidateSceneOwners(owners));
            psx::RestoreSceneOwners({});
            psx::RestoreSceneOwners(owners);
            const auto part = [start](std::size_t i)
            {
                auto* packet = start + i * sizeof(POLY_FT4);
                POLY_FT4 quad{};
                std::memcpy(&quad, packet, sizeof(quad));
                const auto owner = psx::FindPrimitiveOwner(packet + offsetof(POLY_FT4, r0));
                CHECK(owner.anchored);
                return std::array<int, 4>{quad.x0 + owner.edges.left, quad.x1 + owner.edges.right,
                                          quad.y0, quad.y2 + owner.edges.bottom};
            };
            for (const auto i : {kColumns + 1U, kCount - 1U})
            {
                const auto cell = part(i);
                const auto left = part(i - 1U);
                const auto above = part(i - kColumns);
                CHECK((mirror ? left[0] == cell[1] : left[1] == cell[0]));
                CHECK(above[3] == cell[2]);
            }
        }
    }
    psx::RestoreSceneOwners({});
    psx::SetPrimitiveOwner(nullptr);
    psx::SetProjectionHooks({});
    g_AreaDrawFlags = flags;
    g_AreaDrawActorCount = count;
    g_AreaDrawActors[0] = first;
    g_Self = previous;
    g_GfxOTHeads[0] = head;
    g_GfxPrimCursor = cursor;
}

TEST_CASE("Field scripts track the active leader and retain fractional movement")
{
    EnterMode(GAME_MODE_FIELD);
    g_AreaMapBundle.width = 100;
    g_AreaMapBundle.height = 80;
    auto& leader = g_Game.members[0];
    leader.pos.x.fixed = 0x001B8000;
    leader.pos.y.fixed = 0x00160000;
    const auto view = Record("field");
    CHECK(Find(view, "x").address == &leader.pos.x.part.integer);
    CHECK(Find(view, "y").address == &leader.pos.y.part.integer);
    CHECK(Find(view, "z").address == &leader.pos.z.part.integer);
    CHECK(Find(view, "facing").address == &leader.facing);
    CHECK(Find(view, "x").maximum == 98);
    CHECK(Find(view, "y").maximum == 79);
    CHECK(Find(Record("actors", 1), "x").address == &g_Actors[1].pos.x.part.integer);
    g_GameRequest = GAME_REQUEST_AREA_CHANGE;
    CheckReadOnlyLeader();
    g_GameRequest = GAME_REQUEST_IDLE;
    g_Game.party_size = 0;
    CHECK(ModCommand("encounter", 2, 0, 0, 0, 1));
    CHECK(g_AreaEncounterPlacement.origin.x.fixed == leader.pos.x.fixed);
    CHECK(g_AreaEncounterPlacement.origin.y.fixed == leader.pos.y.fixed);
    CheckReadOnlyLeader();
}

TEST_CASE("A camera tracking a moving field model keeps the deck and rider aligned")
{
    std::vector<std::uint8_t> registers;
    CHECK(psx::CaptureGPUGlobalsSnapshot(registers));
    const auto previous = psx::PrecisionEnabled();
    const auto camera = g_AreaCamera;
    const auto cursor = g_GfxPrimCursor;
    const auto self = g_Self;
    const auto sort = g_PanelSortItems[0];
    static Actor model{};
    static PanelPiece panel{};
    static std::array<s8, 1 + sizeof(SpriteCell)> setup{1};
    model.script = reinterpret_cast<u8*>(&panel);
    model.range_54.table = setup.data();
    model.active_flags = ACTOR_ACTIVE_READY;
    model.scale_flag = 1;
    model.pos.x.fixed = AREA_CELL_ORIGIN * 512;
    model.screen_x = 160;
    model.screen_y = 120;

    bof3::RegisterFieldOwners();
    psx::SetPrecision(true);
    InitGeom();
    SetGeomOffset(160, 120);
    SetGeomScreen(1000);
    g_AreaCamera = {};
    auto& m = g_CameraMatrix;
    m.m[0][0] = m.m[2][2] = ONE;
    m.m[1][1] = ONE * 3 / 4;
    m.m[2][1] = ONE / 2;
    Port_OnFieldCamera({.frame = g_FrameCount});
    g_Self = reinterpret_cast<Self*>(&model);
    g_GfxPrimCursor = GFX_PRIM_BUFFER_START(g_GfxBufferIndex);

    // The guest rounds the two translations independently. Opposite
    // displacements must cancel even when both products are fractional.
    for (const int step : {1, 4})
    {
        g_AreaCameraY = static_cast<u32>(2 * step);
        m.t[1] = 3 * step / 4;
        m.t[2] = 4500 + step / 2;
        SetRotMatrix(&m);
        SetTransMatrix(&m);
        model.pos.y.fixed = (AREA_CELL_ORIGIN - step) * 512;
        auto* packet = reinterpret_cast<POLY_FT4*>(g_GfxPrimCursor);
        Port_BeginFieldModel(&model);
        CHECK(SYS_ProjectPanelQuads(g_PanelSortItems) == 1);
        Port_EndFieldDraw();
        const auto* points = psx::FindProjection(&packet->r0);
        PreciseVertex fallback[QUAD_VERTEX_COUNT]{};
        if (!points)
        {
            const void* xy[] = {&packet->x0, &packet->x1, &packet->x2, &packet->x3};
            CHECK(psx::FindProjectedVertices(xy, QUAD_VERTEX_COUNT, fallback));
            points = fallback;
        }
        CHECK(points[0].view_y == 0.0F);
        CHECK(points[0].depth == 4500.0F);
        CHECK(points[0].y == 119.5F);

        const auto* rider = g_GfxPrimCursor + offsetof(POLY_FT4, r0);
        Port_BeginFieldSprite(&model);
        g_GfxPrimCursor += sizeof(POLY_FT4);
        Port_EndFieldDraw();
        CHECK(psx::FindPrimitiveOwner(rider).sub_y == -0.5F);
    }
    Port_ClearFieldCameraFrame();
    g_PanelSortItems[0] = sort;
    g_Self = self;
    g_GfxPrimCursor = cursor;
    g_AreaCamera = camera;
    psx::SetPrecision(previous);
    psx::SetProjectionHooks({});
    psx::SetPrimitiveOwner(nullptr);
    CHECK(psx::RestoreGPUGlobalsSnapshot(registers));
}

TEST_CASE("Sample 9 clears the party and sword arc with a two-row status panel")
{
    const auto area = g_GameArea.area_id;
    const auto width = psx::WidescreenVisibleExtraCols();
    const auto enabled = psx::WideBossFraming();
    auto panel = [](int columns, bool framed, s16 y, int wrap)
    {
        psx::SetWidescreenVisibleExtraCols(columns);
        psx::SetWideBossFraming(framed);
        std::array<s16, 4> p{18, y, 0, 0};
        CHECK(Port_WrapPartyPanel(&p[0], &p[1], &p[2], &p[3]) == wrap);
        s32 card_x = 8;
        s32 card_y = 177;
        Port_FixedEnemyCard(&card_x, &card_y);
        if (!wrap)
        {
            CHECK(card_x == 8);
            CHECK(card_y == 177);
        }
        else if (y == 200)
        {
            // The open list starts at x=84. The wing's lowest edge here is y=158.
            CHECK(card_x == p[2]);
            CHECK(card_x + 76 < 84);
            CHECK(card_y >= 160);
            CHECK(card_y + 21 < p[3]);
        }
        return p;
    };

    constexpr std::array<s16, 4> kOriginal{18, 200, 0, 0};
    g_GameArea.area_id = AREA_ID_CLIFF_GAIST;
    CHECK(panel(53, true, 200, 0) == kOriginal);
    g_GameArea.area_id = AREA_ID_EDEN_TEEPO_FIGHT;
    CHECK(panel(53, true, 200, 0) == kOriginal);
    g_GameArea.area_id = AREA_ID_BOSS_LOOKALIKE_SAMPLE_9;
    CHECK(panel(0, true, 200, 0) == kOriginal);
    CHECK(panel(53, false, 200, 0) == kOriginal);
    for (int extra : {1, 8, 20, 32, 53, 120, 267, 320})
    {
        const auto [x, y, last_x, last_y] = panel(extra, true, 200, 1);
        // The wing uses up to 60 columns, including the horizontal guard band.
        const int room = std::min(60, 2 * extra + psx::kWidescreenRenderGuardCols);
        CHECK(x + room >= 0);
        CHECK(x == last_x);
        CHECK(last_x + 96 < 84);
        CHECK(x + 190 <= 141);
        CHECK(last_y + 26 < y);
        CHECK(y >= 210);
        CHECK(y + 26 <= 240);
    }
    auto row = panel(53, true, 236, 1);
    CHECK(row[3] >= 240);
    for (s16 step = 232; step >= 200; step -= 4)
    {
        const auto next = panel(53, true, step, 1);
        CHECK(next[1] < row[1]);
        CHECK(next[1] - next[3] == row[1] - row[3]);
        row = next;
    }
    psx::SetWideBossFraming(enabled);
    psx::SetWidescreenVisibleExtraCols(width);
    g_GameArea.area_id = area;
}

// The last GTE command at a save can belong to a spell or menu. Terrain
// retains its own view until the guest redraws the cell ring.
TEST_CASE("A stationary field retains the camera and signed corners of each draw bank")
{
    std::vector<std::uint8_t> registers;
    CHECK(psx::CaptureGPUGlobalsSnapshot(registers));
    const auto previous = psx::PrecisionEnabled();
    const auto index = g_GfxBufferIndex;
    const auto cell = g_AreaCells[0][0];
    const auto packets = std::to_array(g_AreaCellPrims[1]);
    g_AreaCells[0][0] = {23, 9, 1};
    bof3::RegisterFieldOwners();
    psx::SetPrecision(true);
    std::vector<std::uint8_t> empty;
    psx::AppendSceneOwners(empty);

    InitGeom();
    MATRIX camera{};
    camera.m[0][0] = camera.m[1][1] = camera.m[2][2] = ONE;
    camera.t[2] = 3301;
    SetRotMatrix(&camera);
    SetGeomOffset(160, 120);
    SetGeomScreen(1000);
    constexpr std::uint32_t kStep = 128;
    constexpr auto kRow = kStep << 16U;
    constexpr std::array<std::uint32_t, 8> kCorners{
        0, static_cast<std::uint16_t>(-16), kStep, 0, kRow, 16, kStep | kRow, 32};
    for (auto& packet : g_AreaCellPrims[1])
    {
        g_GfxBufferIndex = static_cast<std::uint8_t>(&packet - g_AreaCellPrims[1]);
        camera.t[0] = 13 * g_GfxBufferIndex;
        SetTransMatrix(&camera);
        gte_ldv0(kCorners.data());
        gte_rtps();
        gte_stsxy(&packet.x0);
        gte_ldv3c(kCorners.data() + 2);
        gte_rtpt();
        gte_stsxy3(&packet.x1, &packet.x2, &packet.x3);
    }

    const bool depth_culling = psx::WorldMapDepthCulling();
    psx::SetWorldMapDepthCulling(false);
    CHECK(Port_WorldMapCloudDepth(216, 0) == 0);
    CHECK(Port_WorldMapCloudDepth(0, 16) == 16);
    psx::SetWorldMapDepthCulling(true);
    CHECK(Port_WorldMapCloudDepth(216, 0) == 216);
    CHECK(Port_WorldMapCloudDepth(0, 16) == 0);
    psx::SetWorldMapDepthCulling(depth_culling);

    // A cloud shadow belongs to its source cell even at half-texel drift.
    const auto* tile = &g_AreaCellPrims[1][g_GfxBufferIndex];
    const auto cursor = g_GfxPrimCursor;
    auto* overlay = GFX_PRIM_BUFFER_START(g_GfxBufferIndex);
    g_GfxPrimCursor = overlay;
    Port_BeginFieldDecal(tile, 7U * 65536U + 32768U, 2048U * 10U);
    g_GfxPrimCursor += sizeof(POLY_FT4);
    Port_EndFieldDraw();
    // A flat candle carries only one projected anchor. Its neighbour must
    // neither inherit that depth nor acquire perspective texture filtering.
    constexpr std::uint8_t kMapSpriteCommand = 39;
    auto* record = AREA_MAP_BYTES + AREA_MAP_BUNDLE_SIZE;
    const auto previous_type = record[3];
    record[3] = kMapSpriteCommand;
    Port_BeginFieldModel(record);
    gte_ldv0(kCorners.data());
    gte_rtps();
    gte_stsxy(&g_ScratchPad.screen);
    g_GfxPrimCursor += sizeof(POLY_FT4);
    Port_EndFieldDraw();
    record[3] = previous_type;
    // Each cell must retain the depth used when this pose was projected,
    // even after the guest advances the actor or a checkpoint is restored.
    static Actor actor{};
    // Eden's wing stitch also needs the submitted pose after the frame changes.
    constexpr std::uint16_t kPose = 24;
    const auto area = g_GameArea.area_id;
    g_GameArea.area_id = AREA_ID_EDEN_TEEPO_FIGHT;
    actor.range_54.table = MEM_PTR(s8, AREA_SCRIPT_TABLE);
    actor.frame_cells = kPose;
    actor.screen_depth = 1125;
    Port_BeginFieldSprite(&actor);
    g_GfxPrimCursor += 2 * sizeof(POLY_FT4);
    Port_EndFieldDraw();
    actor.range_54.table = nullptr;
    actor.frame_cells = 0;
    actor.screen_depth = 0;
    g_GameArea.area_id = area;
    g_GfxPrimCursor = cursor;
    const auto* draw = overlay + offsetof(POLY_FT4, r0);
    const auto check_placements = [&]()
    {
        psx::FieldProjection scroll{};
        const auto* projection = psx::FindProjection(draw, &scroll);
        CHECK(projection != nullptr);
        CHECK(projection == psx::FindProjection(&tile->r0));
        CHECK(scroll.phase == 128U);
        CHECK(scroll.step == 80U);
        CHECK(psx::FindProjection(draw) == nullptr);
        CHECK(psx::FindProjection(draw + sizeof(POLY_FT4), &scroll) == nullptr);
        CHECK(scroll.step == 0U);
        CHECK(scroll.sprite_depth == 3285.0F);
        for (const unsigned part : {2U, 3U})
        {
            CHECK(psx::FindProjection(draw + part * sizeof(POLY_FT4), &scroll) == nullptr);
            CHECK(scroll.sprite_depth == 4500.0F);
            CHECK(psx::FindPrimitiveOwner(draw + part * sizeof(POLY_FT4)).pose == kPose);
        }
        CHECK(psx::FindProjection(draw + 4 * sizeof(POLY_FT4), &scroll) == nullptr);
        CHECK(scroll.sprite_depth == 0.0F);
    };
    check_placements();
    SetGeomScreen(256);
    std::vector<std::uint8_t> saved;
    psx::AppendSceneOwners(saved);
    CHECK(saved.size() > empty.size());
    CHECK(psx::ValidateSceneOwners(saved));
    if (!saved.empty())
    {
        CHECK(!psx::ValidateSceneOwners(std::span(saved).first(saved.size() - 1U)));
    }
    psx::RestoreSceneOwners(empty);
    psx::RestoreSceneOwners(saved);
    CHECK(ReadGeomScreen() == 256);
    check_placements();
    for (unsigned bank = 0; bank < GFX_BUFFER_COUNT; ++bank)
    {
        const auto* points = psx::FindProjection(&g_AreaCellPrims[1][bank].r0);
        CHECK(points != nullptr);
        if (!points)
        {
            continue;
        }
        for (unsigned i = 0; i < 4; ++i)
        {
            CHECK(points[i].depth == 3285.0F + static_cast<float>(i) * 16.0F);
            CHECK(points[i].view_x == static_cast<float>(bank * 13 + (i % 2) * kStep));
            CHECK(points[i].focal == 1000.0F);
        }
    }
    std::vector<std::uint8_t> restored;
    psx::AppendSceneOwners(restored);
    CHECK(restored == saved);
    psx::SetPrecision(previous);
    psx::SetProjectionHooks({});
    psx::SetPrimitiveOwner(nullptr);
    g_GfxBufferIndex = index;
    g_AreaCells[0][0] = cell;
    std::memcpy(g_AreaCellPrims[1], packets.data(), sizeof(g_AreaCellPrims[1]));
    CHECK(psx::RestoreGPUGlobalsSnapshot(registers));
}

TEST_CASE("The main ordering table retains its viewport through menu and battle steps")
{
    const auto thread = g_SysThreads[0];
    const auto view = CaptureFieldView();
    const auto flags = g_GameArea.request_flags;
    const auto buffer = g_GfxCurrentBuffer;
    const auto index = g_GfxBufferIndex;
    const auto head = g_GfxOTHeads[GFX_LAYER_BACKDROP];
    const auto field_head = g_GfxOTHeads[GFX_LAYER_FIELD_SCENE];
    const auto area = g_GameArea.area_id;
    g_GfxOTHeads[GFX_LAYER_FIELD_SCENE] = nullptr;
    const auto refresh = g_AreaCameraRefreshCount;
    g_GfxBufferIndex = 0;
    g_GfxCurrentBuffer = &g_GfxBuffers[0];
    const auto* const display = g_GfxCurrentBuffer;
    g_SysThreads[0].entry = Game_UpdateMain;
    g_GameArea.request_flags = AREA_LOAD_FLAG_WORLD_MAP;
    FieldEnvironment env{};
    const auto draw = [&](GameMode mode, u16 step)
    {
        g_GameMode = mode;
        g_GameEntrySubstate = step;
        env = {};
        const auto* end = WorldEnd(&display->ot[GFX_LAYER_BACKDROP], &env);
        CHECK((env.flags & SceneEnvFlagWidescreenScene) != 0U);
        return end;
    };
    CHECK(draw(GAME_MODE_NEW_GAME, 0) == nullptr);
    const auto check_map = [&](GameMode mode, u16 steps, bool paused)
    {
        for (u16 step = 0; step < steps; ++step)
        {
            g_GfxOTHeads[GFX_LAYER_BACKDROP] = &g_GfxLayerLinks[0][GFX_LAYER_BACKDROP];
            const auto before = CaptureFieldView();
            CHECK(draw(mode, step) == nullptr);
            CHECK(CaptureFieldView().last_frame == before.last_frame);
            CHECK(CaptureFieldView().last_area == before.last_area);
            g_GfxOTHeads[GFX_LAYER_BACKDROP] = &g_GfxCurrentBuffer->ot[GFX_LAYER_BACKDROP];
            CHECK(draw(mode, step) == &display->ot[GFX_LAYER_SCENE_BACK]);
            CHECK(env.region == SceneMap);
            if (paused)
            {
                CHECK((env.flags & SceneEnvFlagPaused) != 0U);
            }
        }
    };
    for (auto mode :
         {GAME_MODE_FIELD, GAME_MODE_AREA_LOAD, GAME_MODE_MESSAGE, GAME_MODE_CAMERA_LOOK})
    {
        check_map(mode, 1, false);
    }
    check_map(GAME_MODE_SHOP, GAME_SHOP_STEP_COUNT, false);
    check_map(GAME_MODE_SCENE_CAMERA, GAME_SCENE_CAMERA_STEP_COUNT, false);
    check_map(GAME_MODE_MENU, GAME_MENU_STEP_COUNT, true);
    check_map(GAME_MODE_ABILITY_MENU, GAME_ABILITY_MENU_STEP_COUNT, true);
    check_map(GAME_MODE_SHISU, GAME_SHISU_STEP_COUNT, true);
    g_GfxOTHeads[GFX_LAYER_BACKDROP] = &g_GfxLayerLinks[0][GFX_LAYER_BACKDROP];
    g_GfxOTHeads[GFX_LAYER_FIELD_SCENE] = &g_GfxCurrentBuffer->ot[GFX_LAYER_FIELD_SCENE];
    // The miners' two white reaction cells use TPAGE 0xAB and CLUT 0x7C40.
    const auto excludes_reaction = [&](const SceneEmitterRule& rule)
    {
        return rule.match[0] == (0xAB & 0x1F) && rule.match[1] == 0x7C40 &&
               (rule.match[2] & SceneRuleFlagOverlayDiscard) != 0 && rule.uv_rect[0] <= 24 &&
               rule.uv_rect[1] <= 224 && rule.uv_rect[2] == 47 && rule.uv_rect[3] == 231;
    };
    const auto rules = [&] { return std::span(env.emitter_rules).first(env.emitter_rule_count); };
    g_GameArea.request_flags = 0;
    g_GameArea.area_id = AREA_ID_DAUNA_MINE_INTRO;
    CHECK(draw(GAME_MODE_MESSAGE, 0) == &display->ot[GFX_LAYER_UI]);
    CHECK(std::ranges::any_of(rules(), excludes_reaction));
    g_GameArea.request_flags = AREA_LOAD_FLAG_WORLD_MAP;
    g_GameArea.area_id = AREA_ID_RHAPALA_WORLD_MAP;
    CHECK(draw(GAME_MODE_FIELD, 0) == &display->ot[GFX_LAYER_SCENE_BACK]);
    CHECK(env.light_atlas == SceneAtlasSea);
    const auto camera = g_AreaCamera;
    const auto frame = g_FrameCount;
    g_GameArea.area_id = AREA_ID_STEEL_BEACH_MAP;
    g_AreaCamera = {};
    auto& matrix = g_CameraMatrix;
    matrix.m[0][0] = matrix.m[1][1] = matrix.m[2][2] = ONE;
    matrix.t[2] = 4500;
    CHECK(draw(GAME_MODE_FIELD, 0) == &display->ot[GFX_LAYER_SCENE_BACK]);
    CHECK(env.light_atlas == SceneAtlasSea);
    CHECK(env.camera.world_from_view[2][3] == -4500.0F);
    g_FrameCount = frame + 1U;
    g_AreaCameraX = 36;
    g_AreaCameraY = 18;
    matrix.t[0] = 18;
    matrix.t[1] = 9;
    CHECK(draw(GAME_MODE_FIELD, 0) == &display->ot[GFX_LAYER_SCENE_BACK]);
    CHECK(env.cam_x == doctest::Approx(4.0F));
    CHECK(env.cam_y == doctest::Approx(2.0F));
    CHECK(env.camera.world_from_view[0][3] == -18.0F);
    CHECK(env.camera.world_from_view[1][3] == -9.0F);
    g_FrameCount = frame;
    g_AreaCamera = camera;
    g_GameArea.area_id = area;
    g_GfxOTHeads[GFX_LAYER_FIELD_SCENE] = field_head;
    for (u16 step = 0; step < GAME_FISHING_STEP_COUNT; ++step)
    {
        CHECK(draw(GAME_MODE_FISHING, step) == &display->ot[GFX_LAYER_BATTLE_SCENE]);
        CHECK(env.region == SceneWater);
        CHECK(env.light_atlas == SceneAtlasFishing);
    }
    for (u16 step = 0; step < GAME_BATTLE_STEP_COUNT; ++step)
    {
        CHECK(draw(GAME_MODE_BATTLE, step) == &display->ot[GFX_LAYER_UI]);
        CHECK(env.region == SceneOutdoorBattle);
    }
    CHECK(std::ranges::none_of(rules(), excludes_reaction));
    const auto battle = g_Battle;
    g_Battle.phase.mode = BATTLE_MODE_TURNS;
    g_Battle.phase.step = 2;
    g_Battle.action_type = BATTLE_ACTION_ABILITY;
    g_Battle.action_id = ABILITY_WHELP_BREATH;
    g_Battle.flags = BATTLE_STATE_EFFECT_LOADING;
    const auto draw_turn = [&]
    {
        CHECK(draw(GAME_MODE_BATTLE, 5) == &display->ot[GFX_LAYER_UI]);
        CHECK(env.region == SceneOutdoorBattle);
    };
    draw_turn();
    CHECK(env.active_ability_id == 0U);
    g_Battle.flags |= BATTLE_STATE_AP_PAID;
    draw_turn();
    CHECK(env.active_ability_id == ABILITY_WHELP_BREATH);

    // Angler follows a party attack. The damage cursor still points at the boss.
    const auto member0 = g_Game.members[0];
    const auto member1 = g_Game.members[1];
    const auto enemy = g_BattleEnemyBattlers[0];
    const auto mask = Bof3FeedbackEnabledMask();
    g_Game.members[0] = {};
    g_Game.members[0].header.flags = PARTY_MEMBER_FLAG_OCCUPIED;
    g_Game.members[0].screen_x.signed_value = 200;
    g_Game.members[0].screen_y.signed_value = 180;
    g_Game.members[1] = g_Game.members[0];
    g_Game.members[1].screen_x.signed_value = 260;
    g_BattleEnemyBattlers[0] = {};
    g_BattleEnemyBattlers[0].header.flags = ACTOR_FLAG_IN_USE;
    g_BattleEnemyBattlers[0].screen_x = 60;
    g_BattleEnemyBattlers[0].screen_y = 120;
    g_Battle.active_battler = 3;
    g_Battle.target = 3;
    g_Battle.target_screen_x = 60;
    g_Battle.target_screen_y = 120;
    Bof3FeedbackSetEnabled(1U << FB_CAT_COMBAT);
    Bof3FeedbackReset();
    Bof3FeedbackBattleReset();
    const auto check_cast = [&](u16 ability, u8 selector, int expected_x, int expected_y = 180)
    {
        g_Battle.action_id = ability;
        g_Battle.target_selector = selector;
        draw_turn();
        CHECK(env.active_actor_x == 60);
        CHECK(env.target_actor_x == expected_x);
        CHECK(env.target_actor_y == expected_y);
        Bof3FeedbackBattlePoll();
        Bof3FeedbackEvent event{};
        CHECK(Bof3FeedbackPoll(&event) != 0);
        CHECK(event.cue == FB_CUE_SPELL_CAST);
        CHECK(event.origin_x == 60);
        CHECK(event.screen_x == expected_x);
        CHECK(g_Battle.target == 3);
    };
    check_cast(ABILITY_THUNDER_CLAP, 1, 260);
    check_cast(ABILITY_THUNDER_STRIKE, 0, 200);
    check_cast(ABILITY_VENOM_BREATH, BATTLE_TARGET_PARTY_SIDE, 230);
    check_cast(ABILITY_SHIELD, BATTLE_TARGET_ENEMY_SIDE, 60, 120);
    check_cast(ABILITY_BENEDICTION, BATTLE_TARGET_BOTH_SIDES, 173, 160);
    g_Game.members[1].chr.status = STATUS_KO;
    check_cast(ABILITY_CHILL, BATTLE_TARGET_PARTY_SIDE, 200);
    Bof3FeedbackReset();
    Bof3FeedbackBattleReset();
    Bof3FeedbackSetEnabled(mask);
    g_Game.members[0] = member0;
    g_Game.members[1] = member1;
    g_BattleEnemyBattlers[0] = enemy;
    g_Battle.flags |= BATTLE_STATE_EFFECT_PLAYING;
    draw_turn();
    CHECK(env.active_ability_id == 0U);
    CHECK(env.active_bmagic_id == 0U);
    g_Battle = battle;
    env = {};
    CHECK(WorldEnd(&display->ot[GFX_LAYER_UI], &env) == nullptr);
    CHECK(env.flags == 0U);
    g_SysThreads[0].entry = Game_UpdateCampMenu;
    CHECK(WorldEnd(&display->ot[GFX_LAYER_BACKDROP], &env) == nullptr);
    CHECK(env.flags == SceneEnvFlagStandard4x3Scene);
    CHECK_FALSE(CaptureFieldView().valid);
    g_GfxOTHeads[GFX_LAYER_BACKDROP] = head;
    g_GfxBufferIndex = index;
    g_GfxCurrentBuffer = buffer;
    g_AreaCameraRefreshCount = refresh;
    g_GameArea.request_flags = flags;
    g_SysThreads[0] = thread;
    RestoreFieldView(&view);
}

TEST_CASE("Field controls cannot write through live battle slots")
{
    EnterMode(GAME_MODE_BATTLE);
    g_Battle.party_count = 1;
    g_Battle.enemy_count = 1;
    CheckReadOnlyLeader();
    ModRecord actors{};
    CHECK_FALSE(ModView("actors", 0, &actors));
    CHECK_FALSE(ModCommand("encounter", 2, 0, 0, 0, 0));
    CHECK(Find(Record("slots", 0), "hp").address == &g_Game.members[0].chr.hp);
    CHECK(Find(Record("slots", 3), "hp").address == &g_BattleEnemyBattlers[0].hp);
}

namespace
{
bool SimulateArea091ShrineCheck(bool has_tiara)
{
    const u8 order_lead = g_SaveData.party.order[PARTY_ORDER_FIELD][0];
    if (order_lead != CHAR_ID_PECO && order_lead != CHAR_ID_TEEPO)
    {
        return false;
    }
    return has_tiara;
}
} // namespace

TEST_CASE("Lineup synchronizes field order and live members for Fairy Pond and personal actions")
{
    EnterMode(GAME_MODE_FIELD);
    g_SaveData.characters[CHAR_INDEX_RYU].character_id = CHAR_ID_RYU_YOUNG;
    g_SaveData.characters[CHAR_INDEX_PECO].character_id = CHAR_ID_PECO;
    g_SaveData.characters[CHAR_INDEX_GARR].character_id = CHAR_ID_GARR;
    g_SaveData.characters[CHAR_INDEX_TEEPO].character_id = CHAR_ID_TEEPO;

    CHECK(ModCommand("lineup", CHAR_ID_PECO, CHAR_ID_RYU_YOUNG, CHAR_ID_GARR, 0, 1));
    CHECK(g_Game.party_size == 3);
    CHECK(g_SaveData.party.order[PARTY_ORDER_FIELD][0] == CHAR_ID_PECO);
    CHECK(g_SaveData.party.order[PARTY_ORDER_BATTLE][0] == CHAR_ID_PECO);
    CHECK(g_Game.members[0].character_index == CHAR_INDEX_PECO);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_PECO);
    CHECK(g_Game.members[2].chr.character_id == CHAR_ID_GARR);

    // area091 (order[0]), area067/area062/area140 (members[0]) all agree under Peco.
    CHECK(SimulateArea091ShrineCheck(true));
    CHECK_FALSE(SimulateArea091ShrineCheck(false));

    // Reorder to Garr lead: area091 rejects, Garr push matches members[0], and canonical save HP
    // persists without being overwritten by stale g_Game.members data.
    g_SaveData.characters[CHAR_INDEX_PECO].hp = 77;
    g_SaveData.characters[CHAR_INDEX_PECO].ap = 12;
    g_Game.members[0].chr.hp = 30;
    g_Game.members[0].chr.ap = 5;
    CHECK(ModCommand("lineup", CHAR_ID_GARR, CHAR_ID_PECO, CHAR_ID_RYU_YOUNG, 0, 1));
    CHECK(g_SaveData.party.order[PARTY_ORDER_FIELD][0] == CHAR_ID_GARR);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_GARR);
    CHECK(g_Game.members[1].chr.character_id == CHAR_ID_PECO);
    CHECK(g_Game.members[1].chr.hp == 77);
    CHECK(g_Game.members[1].chr.ap == 12);
    CHECK(g_SaveData.characters[CHAR_INDEX_PECO].hp == 77);
    CHECK(g_SaveData.characters[CHAR_INDEX_PECO].ap == 12);
    CHECK_FALSE(SimulateArea091ShrineCheck(true));

    // Reorder to Teepo lead: area091 accepts Teepo with Faerie Tiara.
    CHECK(ModCommand("lineup", CHAR_ID_TEEPO, CHAR_ID_RYU_YOUNG, GAME_NONE, 0, 1));
    CHECK(g_Game.party_size == 2);
    CHECK(g_SaveData.party.order[PARTY_ORDER_FIELD][0] == CHAR_ID_TEEPO);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_TEEPO);
    CHECK(g_Game.members[0].header.flags == PARTY_MEMBER_FLAG_OCCUPIED);
    CHECK(g_Game.members[2].chr.character_id == GAME_NONE);
    CHECK(g_Game.members[2].header.flags == 0U);
    CHECK(SimulateArea091ShrineCheck(true));

    // SyncMemberPreservingId keeps live form-specific character_id while updating stats.
    g_Game.members[1].chr.character_id = CHAR_ID_RYU_ADULT;
    g_SaveData.characters[CHAR_INDEX_RYU].character_id = CHAR_ID_RYU_YOUNG;
    g_SaveData.characters[CHAR_INDEX_RYU].hp = 123;
    bof3::PartyLineupSync::SyncMemberPreservingId(CHAR_INDEX_RYU);
    CHECK(g_Game.members[1].chr.character_id == CHAR_ID_RYU_ADULT);
    CHECK(g_Game.members[1].chr.hp == 123);

    // RebuildFromSaveParty updates slots, flags, and party_size without clobbering battle mode.
    g_SaveData.party.order[PARTY_ORDER_FIELD][0] = CHAR_ID_PECO;
    g_SaveData.party.order[PARTY_ORDER_FIELD][1] = CHAR_ID_BLANK;
    g_SaveData.party.order[PARTY_ORDER_FIELD][2] = CHAR_ID_BLANK;
    CHECK(bof3::PartyLineupSync::RebuildFromSaveParty(false) == 1);
    CHECK(g_Game.party_size == 1);
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_PECO);
    CHECK(g_Game.members[0].header.flags == PARTY_MEMBER_FLAG_OCCUPIED);
    CHECK(g_Game.members[1].header.flags == 0U);

    // During live battle, Lineup must not overwrite live battle member slots.
    EnterMode(GAME_MODE_BATTLE);
    g_Game.members[0].chr.character_id = CHAR_ID_PECO;
    CHECK(ModCommand("lineup", CHAR_ID_RYU_YOUNG, CHAR_ID_GARR, CHAR_ID_PECO, 0, 1));
    CHECK(g_Game.members[0].chr.character_id == CHAR_ID_PECO);
}

TEST_CASE("bof3::ClassifyEnemyEncounterTier maps named BattleEncounterId and EnemyId")
{
    namespace sc = scaling;
    using bof3::ClassifyEnemyEncounterTier;
    using bof3::EnemyTypeByte;

    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_DODAI_1), false) ==
          sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_NINA), false) ==
          sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_GOO_KING), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_BERSERKER), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_MAGE_GOO), false) ==
          sc::EnemyEncounterTier::Normal);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_BOSS_GOBLIN),
                                     false) == sc::EnemyEncounterTier::MiniBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_TORAST, EnemyTypeByte(ENEMY_ID_BARB_BULB), false) ==
          sc::EnemyEncounterTier::MiniBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_MINER_ENGINEER, EnemyTypeByte(ENEMY_ID_BARB_BULB),
                                     false) == sc::EnemyEncounterTier::Normal);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_BEYD_TRAINING_1, EnemyTypeByte(ENEMY_ID_BEYD),
                                     false) == sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_GARY_MOGU, EnemyTypeByte(ENEMY_ID_BARB_BULB),
                                     false) == sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_NUE_MOUNT_GLAUS, EnemyTypeByte(ENEMY_ID_NUE_CAVE),
                                     false) == sc::EnemyEncounterTier::ScriptedEvent);
    // Explicit ScriptedEvent encounter overrides MajorBoss enemy_type (e.g. Balio/Sunder capture).
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_BALIO_SUNDER_CAPTURE,
                                     EnemyTypeByte(ENEMY_ID_AMALGAM),
                                     true) == sc::EnemyEncounterTier::ScriptedEvent);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_BALIO_SUNDER_RESCUE,
                                     EnemyTypeByte(ENEMY_ID_AMALGAM),
                                     true) == sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_DRAGON_LORD, EnemyTypeByte(ENEMY_ID_D_LORD),
                                     false) == sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_MYRIA, EnemyTypeByte(ENEMY_ID_BARB_BULB), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_COUNT, EnemyTypeByte(ENEMY_ID_BARB_BULB), false) ==
          sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_BARB_BULB), true) ==
          sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_MYRIA), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_DRAK), false) ==
          sc::EnemyEncounterTier::SuperBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_MUTANT), false) ==
          sc::EnemyEncounterTier::MajorBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_OPERATOR), false) ==
          sc::EnemyEncounterTier::MiniBoss);
    CHECK(ClassifyEnemyEncounterTier(BATTLE_ENC_RANDOM, EnemyTypeByte(ENEMY_ID_SHROOM), false) ==
          sc::EnemyEncounterTier::MiniBoss);
}

void DispatchBattleEventForTest(int hook_id, ...)
{
    std::va_list args;
    va_start(args, hook_id);
    Bof3FeedbackBattleEvent(hook_id, args);
    va_end(args);
}

void DispatchBattleValueForTest(int hook_id, std::int64_t value, ...)
{
    std::va_list args;
    va_start(args, value);
    Bof3FeedbackBattleValue(hook_id, value, args);
    va_end(args);
}

std::vector<Bof3FeedbackEvent> DrainFeedbackForTest()
{
    std::vector<Bof3FeedbackEvent> out;
    Bof3FeedbackEvent ev{};
    while (Bof3FeedbackPoll(&ev) != 0)
    {
        out.push_back(ev);
    }
    return out;
}

TEST_CASE("feedback follows personal actions, EX recipients and victory edges")
{
    const auto thread = g_SysThreads[0];
    const auto battle = g_Battle;
    const auto leader = g_Game.members[0];
    const auto mask = Bof3FeedbackEnabledMask();
    Bof3FeedbackSetEnabled((1U << FB_CAT_COMBAT) | (1U << FB_CAT_FIELD));
    Bof3FeedbackReset();

    g_GameMode = GAME_MODE_FIELD;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_YOUNG;
    g_Game.members[0].header.mode = FIELD_TASK_MODE_PERSONAL_ACTION;
    Bof3FeedbackFieldPoll();
    Bof3FeedbackFieldPoll();
    auto events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events.front().cue == FB_CUE_INTERACT);
        CHECK(events.front().style == FB_FLAVOR_WIND);
    }

    const auto flags = g_Game.flags;
    const auto pressed = g_PadStates[0].pressed;
    const auto interact = g_InputMasks[FIELD_INPUT_INTERACT];
    g_Game.members[0].chr.character_id = CHAR_ID_REI;
    g_Game.members[0].header.mode = 1U;
    g_Game.flags = 0U;
    g_InputMasks[FIELD_INPUT_INTERACT] = 64U;
    g_PadStates[0].pressed = 0U;
    Bof3FeedbackFieldPoll();
    g_Game.flags = GAME_FLAG_SCRIPT_ACTIVE;
    Bof3FeedbackFieldPoll();
    CHECK(DrainFeedbackForTest().empty());
    g_Game.flags = 0U;
    Bof3FeedbackFieldPoll();
    g_PadStates[0].pressed = g_InputMasks[FIELD_INPUT_INTERACT];
    g_Game.flags = GAME_FLAG_SCRIPT_ACTIVE;
    Bof3FeedbackFieldPoll();
    Bof3FeedbackFieldPoll();
    events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events.front().style == FB_FLAVOR_ELECTRIC);
    }
    g_Game.flags = flags;
    g_PadStates[0].pressed = pressed;
    g_InputMasks[FIELD_INPUT_INTERACT] = interact;

    g_GameMode = GAME_MODE_BATTLE;
    g_GameEntrySubstate = kBattleUpdateStep;
    g_Battle = {};
    DispatchBattleValueForTest(HOOK_PREEMPTIVE_TURN, 1, -1);
    DispatchBattleValueForTest(HOOK_PREEMPTIVE_TURN, 1, 2);
    DispatchBattleValueForTest(HOOK_PREEMPTIVE_TURN, 1, 2);
    DispatchBattleValueForTest(HOOK_PREEMPTIVE_TURN, 1, 3);
    ++g_Battle.round;
    DispatchBattleValueForTest(HOOK_PREEMPTIVE_TURN, 1, 2);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 3U);
    if (events.size() == 3U)
    {
        CHECK(events[0].actor_slot == 2U);
        CHECK(events[1].actor_slot == 3U);
        CHECK(events[2].actor_slot == 2U);
    }

    g_Battle.phase.mode = BATTLE_MODE_RESULT;
    g_Battle.phase.step = 1;
    Bof3FeedbackBattlePoll();
    DispatchBattleEventForTest(HOOK_BATTLE_END, 1);
    Bof3FeedbackBattlePoll();
    events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events.front().cue == FB_CUE_VICTORY);
    }

    Bof3FeedbackReset();
    Bof3FeedbackSetEnabled(mask);
    g_Game.members[0] = leader;
    g_Battle = battle;
    g_SysThreads[0] = thread;
}

TEST_CASE("Reverse Story protects party hits, refills the pair and restores the room on Escape")
{
    using namespace bof3::detail;
    const auto services = bof3::DevRoomServices();
    const auto* sandbox = runtime::Sandbox(services);
    CHECK(sandbox != nullptr);
    if (!sandbox)
    {
        return;
    }
    const auto mode = g_GameMode;
    const auto battle = g_Battle;
    const auto leader = g_Game.members[0];
    const auto balio = g_BattleEnemyBattlers[0];
    const auto sunder = g_BattleEnemyBattlers[1];
    const auto state = Runtime().state;
    const auto vanilla = bof3::HookSystem::IsVanillaMode();
    bof3::HookSystem::SetVanillaMode(false);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle = {};
    g_Battle.encounter = BATTLE_ENC_BALIO_SUNDER_CAPTURE;
    g_Battle.phase.mode = BATTLE_MODE_TURNS;
    g_Battle.party_count = 1;
    g_Battle.enemy_count = 2;
    auto& party = g_Game.members[0].chr;
    party.hp = 5;
    party.stats.max_ap = 230;
    party.ap = 0;
    auto& first = g_BattleEnemyBattlers[0];
    auto& second = g_BattleEnemyBattlers[1];
    first.hp = first.stats.max_hp = second.hp = second.stats.max_hp = 65535;
    constexpr int kTarget = BATTLE_PARTY_CHARACTERS_COUNT;
    BattleAction action{};
    BattleTurn hit{};
    g_Battle.action = &action;
    g_Battle.action_type = BATTLE_ACTION_ABILITY;
    g_Battle.action_id = ABILITY_NONE;
    g_Battle.target_record = &hit;
    const auto apply_hit = [&](u8 target)
    {
        g_Battle.target = target;
        hit.hp_change = 9999;
        Battle_ApplyQueuedHit__emi_battle_battle_15();
    };
    apply_hit(kTarget);
    CHECK(first.hp == 65535);
    CHECK(Port_HookValue(HOOK_DAMAGE, 100, kTarget, 0, 0) == 100);
    auto& session = Runtime().sandbox;
    session.bookmark.fsm.phase = runtime::DevRoomPhase::GrandHall;
    Runtime().fsm.phase = runtime::DevRoomPhase::BattlePreview;
    session.step = SandboxStep::Watching;
    session.stage.kind = runtime::SandboxKind::Dummy;
    TickSandbox();
    CHECK(Port_HookValue(HOOK_DAMAGE, 100, kTarget, 0, 0) == 4);
    apply_hit(0);
    CHECK(party.hp == 1);
    CHECK(Port_HookValue(HOOK_STATUS, STATUS_PETRIFIED | STATUS_KO, 0) == 0);
    CHECK(party.ap == 230);
    party.hp = 0;
    party.status = STATUS_KO | STATUS_PETRIFIED;
    apply_hit(kTarget);
    second.hp = 1;
    TickSandbox();
    CHECK(party.hp == 1);
    CHECK(party.status == 0);
    CHECK(Port_HookValue(HOOK_TURN_REGEN_HP, 20, 0) == 0);
    CHECK(first.hp == 20001);
    CHECK(Port_HookValue(HOOK_DAMAGE, 30000, 0, kTarget, 0) == 20000);
    CHECK(second.hp == 30000);
    CHECK(second.hp == second.stats.max_hp);
    g_Battle.phase.mode = BATTLE_MODE_COMMANDS;
    g_Battle.phase.step = 0;
    TickSandbox();
    CHECK(first.hp == first.stats.max_hp);
    g_Battle.phase.step = 4;
    g_Battle.phase.sub_step = 6;
    TickSandbox();
    CHECK(services.take_open_request() == runtime::kSandboxReturnRequest);
    sandbox->finish();
    CHECK_FALSE(sandbox->active());
    CHECK(services.phase() == runtime::DevRoomPhase::GrandHall);
    apply_hit(0);
    CHECK(party.hp == 0);
    CHECK(services.take_open_request() != runtime::kSandboxReturnRequest);
    bof3::HookSystem::SetVanillaMode(vanilla);
    Runtime().state = state;
    g_Game.members[0] = leader;
    g_BattleEnemyBattlers[0] = balio;
    g_BattleEnemyBattlers[1] = sunder;
    g_Battle = battle;
    g_GameMode = mode;
}

TEST_CASE("Native window submissions respect the sprite page, palette and repeating strips")
{
    std::vector<runtime::TextRect> covers;
    runtime::TextOutputApi api;
    api.ctx = &covers;
    api.occlude = [](void* ctx, runtime::TextRect r) noexcept
    { static_cast<std::vector<runtime::TextRect>*>(ctx)->push_back(r); };
    bof3::TextRuntime text(api);
    auto frames = std::make_unique<bof3::TextWindowFrames>();
    frames->panels.tiles[1] = {0, 0x7E, 0x7E, 0xC3, 0xC3, 0xC3, 0, 0};
    frames->windows.tiles[1].fill(0xFF);
    frames->windows.tiles[2][4] = 0x18;
    text.SetFrames(std::move(frames));
    const auto vanilla = bof3::HookSystem::IsVanillaMode();
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::SetTextPresentation(&text);
    const UvRect panel{8, 0, 8, 8};
    const UvRect window{8, 0, 16, 8};
    HOOK_TEXT_SPRITE(16, 8, MENU_FRAME_SPRITE_TOP, 0, &panel);
    HOOK_TEXT_SPRITE(16, 8, MENU_FRAME_SPRITE_TOP, UI_SPRITE_ALT_CLUT, &panel);
    HOOK_TEXT_SPRITE(16, 8, UI_SPRITE_BOX_TOP_LEFT, UI_SPRITE_ALT_PAGE, &window);
    SPRT strip{};
    setXY0(&strip, 16, 8);
    setWH(&strip, 144, 96);
    RECT region{8, 0, 8, 8};
    HOOK_TEXT_WINDOW_TILE(&strip, &region);
    region.x = 16;
    setWH(&strip, 16, 8);
    HOOK_TEXT_WINDOW_TILE(&strip, &region);
    bof3::HookSystem::SetVanillaMode(true);
    HOOK_TEXT_WINDOW_TILE(&strip, &region);
    bof3::HookSystem::SetTextPresentation(nullptr);
    bof3::HookSystem::SetVanillaMode(vanilla);
    CHECK((covers == std::vector<runtime::TextRect>{{17, 9, 6, 2},
                                                    {16, 11, 2, 3},
                                                    {22, 11, 2, 3},
                                                    {16, 8, 8, 8},
                                                    {27, 12, 2, 1},
                                                    {16, 8, 144, 96},
                                                    {19, 12, 2, 1},
                                                    {27, 12, 2, 1}}));
}

TEST_CASE("Localized names refer to the rows selected by the native menu")
{
    constexpr std::array names{"items", "weapons", "armor", "accessories", "vital-items"};
    static_assert(names.size() == ITEM_CATEGORY_COUNT);
    for (const auto* name : names)
    {
        const auto rows = bof3::NativeTextNames(name);
        CHECK(rows.count > 1U);
        CHECK(rows.base != nullptr);
        if (rows.count < 2U || rows.base == nullptr)
        {
            return;
        }
        CHECK(rows.base == Item_GetRecord(rows.group, 0));
        CHECK(static_cast<const volatile std::uint8_t*>(rows.base) + rows.stride ==
              Item_GetRecord(rows.group, 1));
    }
    const auto abilities = bof3::NativeTextNames("abilities");
    CHECK(abilities.base == &g_Abilities[0]);
    CHECK(abilities.stride == sizeof(g_Abilities[0]));
}

TEST_CASE("battle item feedback routes handle 0x7D ink blindness, proxies, and AP items")
{
    const auto saved_mode = g_GameMode;
    const auto saved_battle = g_Battle;
    const auto saved_member0 = g_Game.members[0];
    const auto saved_enemy0 = g_BattleEnemyBattlers[0];

    g_Battle = {};
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.round = 1U;
    g_Battle.active_battler = 0U;
    g_Battle.action_type = BATTLE_ACTION_ITEM;
    g_Game.members[0] = {};
    g_Game.members[0].chr.hp = 50;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_BattleEnemyBattlers[0] = {};
    g_BattleEnemyBattlers[0].hp = 300;
    g_BattleEnemyBattlers[0].stats.max_hp = 300;

    Bof3FeedbackSetEnabled(1U);
    Bof3FeedbackReset();
    Bof3FeedbackBattleReset();

    // 0x7D Ink Blindness (MartianSquid/Octopus): fresh STATUS_BLIND emits StatusInflict(Blind).
    g_Battle.target = 3U;
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 0, 63);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x7D, BATTLE_ACTION_ITEM, 63);
    g_Battle.pending_status = STATUS_BLIND;
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    DispatchBattleValueForTest(HOOK_HIT_AP, 0, 3);
    auto events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events[0].cue == FB_CUE_STATUS_INFLICT);
        CHECK(events[0].spell_id == ABILITY_BLIND);
        CHECK(events[0].status_mask == STATUS_BLIND);
    }

    // 0x7D miss (no fresh STATUS_BLIND): emits nothing.
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 0, 72);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x7D, BATTLE_ACTION_ITEM, 72);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    DispatchBattleValueForTest(HOOK_HIT_AP, 0, 3);
    CHECK(DrainFeedbackForTest().empty());

    // 0x7D already blind: emits nothing even if pending_status has STATUS_BLIND.
    g_BattleEnemyBattlers[0].status = STATUS_BLIND;
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 0, 63);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x7D, BATTLE_ACTION_ITEM, 63);
    g_Battle.pending_status = STATUS_BLIND;
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().empty());
    g_BattleEnemyBattlers[0].status = 0U;

    // 0x7D immune target: emits nothing.
    g_BattleEnemyBattlers[0].turn.damage_flags.value = BATTLER_DAMAGE_IMMUNE;
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 0, 63);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x7D, BATTLE_ACTION_ITEM, 63);
    g_Battle.pending_status = STATUS_BLIND;
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().empty());
    g_BattleEnemyBattlers[0].turn.damage_flags.value = 0U;
    g_Battle.pending_status = 0U;

    // 0x52 Angler (half-Quake): routes to ABILITY_QUAKE.
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 0, 82);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x52, BATTLE_ACTION_ITEM, 82);
    DispatchBattleValueForTest(HOOK_HIT_HP, 45, 3);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 2U);
    if (events.size() == 2U)
    {
        CHECK(events[1].cue == FB_CUE_SPELL_IMPACT);
        CHECK(events[1].spell_id == ABILITY_QUAKE);
    }

    // 0x5F Ivory Dice (double rewards): zero-HP impact routes to ABILITY_CHARM.
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 0, 95);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x5F, BATTLE_ACTION_ITEM, 95);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events[0].cue == FB_CUE_SPELL_IMPACT);
        CHECK(events[0].spell_id == ABILITY_CHARM);
    }

    // 0x76 Mandrake (full HP + fatigue): zero HP emits nothing; negative HP routes to Restore.
    g_Battle.target = 0U;
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 0, 0, 118);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x76, BATTLE_ACTION_ITEM, 118);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 0);
    CHECK(DrainFeedbackForTest().empty());
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 0, 0, 118);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x76, BATTLE_ACTION_ITEM, 118);
    DispatchBattleValueForTest(HOOK_HIT_HP, -150, 0);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events[0].cue == FB_CUE_HEAL);
        CHECK(events[0].spell_id == ABILITY_RESTORE);
    }

    // 0x14 pure AP restore item: HP(0) is quiet, AP(-20) emits AP-restore heal cue.
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 0, 0, 7);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x14, BATTLE_ACTION_ITEM, 7);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 0);
    CHECK(DrainFeedbackForTest().empty());
    DispatchBattleValueForTest(HOOK_HIT_AP, -20, 0);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events[0].cue == FB_CUE_HEAL);
        CHECK(events[0].status_mask == 2U);
    }

    // 0x17 Mind Shield AP drain: HP(0) is quiet, AP(+20) emits Leech Power impact.
    g_Battle.target = 3U;
    DispatchBattleEventForTest(HOOK_ITEM_USE, 0, 3, 2, 64);
    DispatchBattleEventForTest(HOOK_ABILITY_EFFECT, 0x17, BATTLE_ACTION_ITEM, 64);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().empty());
    DispatchBattleValueForTest(HOOK_HIT_AP, 20, 3);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events[0].cue == FB_CUE_SPELL_IMPACT);
        CHECK(events[0].spell_id == ABILITY_LEECH_POWER);
    }

    // Zero-HP attack ability receivers: RottenBreath 81, Depress 109, Temptation 225, plus
    // non-duplication on non-attack Depress skill 211.
    const std::uint8_t saved_type81 = g_Abilities[81].type;
    const std::uint8_t saved_type109 = g_Abilities[109].type;
    const std::uint8_t saved_type211 = g_Abilities[211].type;
    const std::uint8_t saved_type225 = g_Abilities[225].type;
    g_Abilities[81].type = ABILITY_TYPE_ATTACK;
    g_Abilities[109].type = ABILITY_TYPE_ATTACK;
    g_Abilities[211].type = ABILITY_TYPE_ASSIST;
    g_Abilities[225].type = ABILITY_TYPE_ATTACK;
    BattleTurn turn{};
    g_Battle.target_record = &turn;
    g_Battle.action_type = BATTLE_ACTION_ABILITY;
    g_Battle.target = 3U;

    // RottenBreath 81: fresh pending_status=128 emits impact; unchanged status emits cast only.
    g_Battle.action_id = 81U;
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 81);
    g_Battle.pending_status = 128U;
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 2U);
    if (events.size() == 2U)
    {
        CHECK(events[1].cue == FB_CUE_SPELL_IMPACT);
        CHECK(events[1].spell_id == 81U);
    }
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 81);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().size() == 1U);

    // Depress 109: non-zero ap_change emits impact; zero ap_change emits cast only.
    g_Battle.action_id = 109U;
    turn.ap_change = 38;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 109);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 2U);
    if (events.size() == 2U)
    {
        CHECK(events[1].cue == FB_CUE_SPELL_IMPACT);
        CHECK(events[1].spell_id == 109U);
    }
    turn.ap_change = 0;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 109);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().size() == 1U);

    // Temptation 225: fresh pending_status=32 emits impact; unchanged status emits cast only.
    g_Battle.action_id = 225U;
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 225);
    g_Battle.pending_status = 32U;
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    events = DrainFeedbackForTest();
    CHECK(events.size() == 2U);
    if (events.size() == 2U)
    {
        CHECK(events[1].cue == FB_CUE_SPELL_IMPACT);
        CHECK(events[1].spell_id == 225U);
    }
    g_Battle.pending_status = 0U;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 225);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().size() == 1U);

    // Non-attack Depress skill 211 with ap_change=38 still emits exactly one impact.
    g_Battle.action_id = 211U;
    turn.ap_change = 38;
    DispatchBattleEventForTest(HOOK_ABILITY_USE, 0, 3, 211);
    DispatchBattleValueForTest(HOOK_HIT_HP, 0, 3);
    CHECK(DrainFeedbackForTest().size() == 2U);
    turn.ap_change = 0;

    // 5 overlay stat-buff items via HOOK_HIT_CHANCE kind 4 (Battle_AddStatClamped).
    BattleAction action{};
    g_Battle.action = &action;
    g_Battle.action_type = BATTLE_ACTION_ITEM;
    g_Battle.target = 0U;

    struct OverlayBuffCase
    {
        std::uint16_t packed_item;
        std::uint16_t ability_id;
    };

    constexpr OverlayBuffCase kOverlayBuffs[] = {
        {0x0014U, ABILITY_MIGHT},  {0x010BU, ABILITY_PROTECT}, {0x0117U, ABILITY_MIGHT},
        {0x0136U, ABILITY_SHIELD}, {0x0211U, ABILITY_SPEED},
    };
    for (const auto& tc : kOverlayBuffs)
    {
        action.ability_id = tc.packed_item;
        g_Battle.action_id = tc.ability_id;
        DispatchBattleValueForTest(HOOK_HIT_CHANCE, 12, 0, 0, 4);
        events = DrainFeedbackForTest();
        CHECK(events.size() == 1U);
        if (!events.empty())
        {
            CHECK(events[0].cue == FB_CUE_SPELL_IMPACT);
            CHECK(events[0].spell_id == tc.ability_id);
        }
    }
    // Reject non-positive delta, non-4 kind, and mismatched packed/ability pairs.
    action.ability_id = 0x0014U;
    g_Battle.action_id = ABILITY_MIGHT;
    DispatchBattleValueForTest(HOOK_HIT_CHANCE, 0, 0, 0, 4);
    DispatchBattleValueForTest(HOOK_HIT_CHANCE, 12, 0, 0, 3);
    g_Battle.action_id = ABILITY_PROTECT;
    DispatchBattleValueForTest(HOOK_HIT_CHANCE, 12, 0, 0, 4);
    CHECK(DrainFeedbackForTest().empty());

    g_Abilities[81].type = saved_type81;
    g_Abilities[109].type = saved_type109;
    g_Abilities[211].type = saved_type211;
    g_Abilities[225].type = saved_type225;

    Bof3FeedbackReset();
    Bof3FeedbackBattleReset();
    Bof3FeedbackSetEnabled(0U);
    g_GameMode = saved_mode;
    g_Battle = saved_battle;
    g_Game.members[0] = saved_member0;
    g_BattleEnemyBattlers[0] = saved_enemy0;
}

TEST_CASE("ScopedFeedbackSuppress nests cleanly and preserves enabled mask updates")
{
    const uint32_t saved_mask = Bof3FeedbackEnabledMask();
    constexpr uint32_t kFieldMask = 1U << static_cast<uint32_t>(FB_CAT_FIELD);
    constexpr uint32_t kCombatMask = 1U << static_cast<uint32_t>(FB_CAT_COMBAT);

    Bof3FeedbackReset();
    Bof3FeedbackSetEnabled(kFieldMask);

    {
        bof3::ScopedFeedbackSuppress outer(false);
        CHECK(!outer.Active());
        outer.Engage();
        CHECK(outer.Active());

        Bof3FeedbackPush(FB_CUE_DOOR_WARP, FB_CAT_FIELD, 0.85F);
        Bof3FeedbackPush(FB_CUE_AREA_TRANSITION, FB_CAT_FIELD, 1.0F);
        CHECK(DrainFeedbackForTest().empty());

        {
            const bof3::ScopedFeedbackSuppress inner;
            CHECK(inner.Active());
            Bof3FeedbackSetEnabled(kFieldMask | kCombatMask);
            Bof3FeedbackPush(FB_CUE_DOOR_WARP, FB_CAT_FIELD, 0.85F);
            CHECK(DrainFeedbackForTest().empty());
        }

        // Outer guard is still active after inner releases.
        Bof3FeedbackPush(FB_CUE_DOOR_WARP, FB_CAT_FIELD, 0.85F);
        CHECK(DrainFeedbackForTest().empty());
        CHECK(Bof3FeedbackEnabledMask() == (kFieldMask | kCombatMask));

        outer.Release();
        CHECK(!outer.Active());
    }

    // Enabled mask updated while suppressed is preserved and normal gameplay events flow again.
    CHECK(Bof3FeedbackEnabledMask() == (kFieldMask | kCombatMask));
    Bof3FeedbackPush(FB_CUE_DOOR_WARP, FB_CAT_FIELD, 0.85F);
    const auto events = DrainFeedbackForTest();
    CHECK(events.size() == 1U);
    if (!events.empty())
    {
        CHECK(events[0].cue == FB_CUE_DOOR_WARP);
    }

    Bof3FeedbackReset();
    Bof3FeedbackSetEnabled(saved_mask);
}

TEST_CASE("QolReadBattleInspect [EX] matches retail Battle_CanBattlerAct and 8-enemy agility scan")
{
    const auto saved_mode = g_GameMode;
    const auto saved_substate = g_GameEntrySubstate;
    const auto saved_party_size = g_Game.party_size;
    const auto saved_member0 = g_Game.members[0];
    const auto saved_battle = g_Battle;
    std::array<EnemyBattler, ARRAY_COUNT(g_BattleEnemyBattlers)> saved_enemies{};
    std::memcpy(saved_enemies.data(), g_BattleEnemyBattlers, sizeof(saved_enemies));

    g_GameMode = GAME_MODE_BATTLE;
    g_GameEntrySubstate = 0;
    g_Game.party_size = 1;
    g_Game.members[0] = {};
    g_Game.members[0].header.flags = ACTOR_FLAG_IN_USE;
    g_Game.members[0].character_index = CHAR_INDEX_RYU;
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].chr.stats.agility = 50;

    g_Battle = {};
    g_Battle.phase.mode = BATTLE_MODE_COMMANDS;
    g_Battle.party_count = 1;
    g_Battle.enemy_count = 2;
    std::memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    g_BattleEnemyBattlers[0].header.flags = ACTOR_FLAG_IN_USE;
    g_BattleEnemyBattlers[0].hp = 50;
    g_BattleEnemyBattlers[0].stats.max_hp = 50;
    g_BattleEnemyBattlers[0].stats.agility = 10;
    g_BattleEnemyBattlers[1].header.flags = ACTOR_FLAG_IN_USE;
    g_BattleEnemyBattlers[1].hp = 50;
    g_BattleEnemyBattlers[1].stats.max_hp = 50;
    g_BattleEnemyBattlers[1].stats.agility = 40;

    // 50 >= 2 * floor((10 + 40) / 2) = 50 AND 50 >= max(10, 40) = 40 -> EX active.
    QolBattleInspect inspect{};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.ex_turn_active == 1);

    // Enemy ambush (surprise == 2) suppresses party acting -> no EX.
    g_Battle.outcome.surprise = 2;
    inspect = {};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.ex_turn_active == 0);
    g_Battle.outcome.surprise = 0;

    // Action lock without exemption suppresses party acting -> no EX.
    g_Battle.action_lock = 1;
    inspect = {};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.ex_turn_active == 0);
    g_Battle.action_lock = 0;

    // A 7th enemy (slot 6, beyond 6-row display cap) with agility 90 prevents false EX.
    g_Battle.enemy_count = 7;
    for (unsigned slot = 2; slot < 6; ++slot)
    {
        g_BattleEnemyBattlers[slot].header.flags = ACTOR_FLAG_IN_USE;
        g_BattleEnemyBattlers[slot].hp = 50;
        g_BattleEnemyBattlers[slot].stats.max_hp = 50;
        g_BattleEnemyBattlers[slot].stats.agility = 10;
    }
    g_BattleEnemyBattlers[6].header.flags = ACTOR_FLAG_IN_USE;
    g_BattleEnemyBattlers[6].hp = 50;
    g_BattleEnemyBattlers[6].stats.max_hp = 50;
    g_BattleEnemyBattlers[6].stats.agility = 90;
    inspect = {};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.enemy_count == kQolEnemyMax);
    CHECK(inspect.ex_turn_active == 0);

    // Zero-agility able enemy: blocked party must NOT trigger EX (no eligible party member),
    // while an eligible party member with AGL=0 vs enemy AGL=0 still matches retail EX=1.
    std::memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    g_Battle.enemy_count = 1;
    g_BattleEnemyBattlers[0].header.flags = ACTOR_FLAG_IN_USE;
    g_BattleEnemyBattlers[0].hp = 50;
    g_BattleEnemyBattlers[0].stats.max_hp = 50;
    g_BattleEnemyBattlers[0].stats.agility = 0;
    g_Game.members[0].chr.stats.agility = 0;

    g_Battle.action_lock = 1;
    inspect = {};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.ex_turn_active == 0);
    g_Battle.action_lock = 0;

    g_Battle.outcome.surprise = 2;
    inspect = {};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.ex_turn_active == 0);
    g_Battle.outcome.surprise = 0;

    inspect = {};
    CHECK(QolReadBattleInspect(&inspect) == 1);
    CHECK(inspect.ex_turn_active == 1);

    std::memcpy(g_BattleEnemyBattlers, saved_enemies.data(), sizeof(saved_enemies));
    g_Battle = saved_battle;
    g_Game.members[0] = saved_member0;
    g_Game.party_size = saved_party_size;
    g_GameEntrySubstate = saved_substate;
    g_GameMode = saved_mode;
}
} // namespace

TEST_CASE("Battle preview states keep their own motifs across rigs and actions")
{
    using State = bof3::AuraStatusState;
    using Rig = bof3::AuraArchetype;
    using Action = bof3::AuraActionType;
    constexpr std::array expected{
        State::kParalysis, State::kBlind,     State::kSilence,   State::kConfusion, State::kSleep,
        State::kPoison,    State::kPetrified, State::kEgg,       State::kBarrier,   State::kFocus,
        State::kExamine,   State::kLearn,     State::kOffenseUp, State::kDefenseUp, State::kSpeedUp,
        State::kMindUp,    State::kStatDown,  State::kHolyVuln,  State::kFireVuln};
    static_assert(expected.size() == runtime::kPreviewAuras.size());
    BattleCombatantVisual actor{};
    actor.slot_id = 1U;
    actor.instance_key = 0x2000U;
    EngineAuraSample sample{};
    const auto build = [&](Rig rig, State state, Action action = Action::kIdle)
    {
        return bof3::BuildTailoredAuraSample(actor, rig, state, action, 1, 0.7F, 2.0F, 9U, 1U,
                                             sample);
    };
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto& preview = runtime::kPreviewAuras[i];
        CAPTURE(preview.label);
        actor.aura_flags = SceneAuraActive | preview.flags;
        actor.status_flags = preview.status;
        actor.form_or_stat_hint = preview.hint;
        const auto state = bof3::ResolveAuraStatus(actor);
        CHECK(state == expected[i]);
        CHECK(build(Rig::kGarr, state));
        CHECK(psx::ValidateEngineAuraSamples(&sample, 1, 1));
    }
    for (unsigned i = 0; i < static_cast<unsigned>(Rig::kCount); ++i)
    {
        CAPTURE(i);
        CHECK(build(static_cast<Rig>(i), State::kNone, Action::kChannel));
        CHECK(psx::ValidateEngineAuraSamples(&sample, 1, 1));
    }
    CHECK(build(Rig::kNinaAdult, State::kBarrier));
    CHECK(sample.layer[0].motion[0] == 5.0F);
    CHECK(build(Rig::kGarr, State::kBarrier));
    CHECK(sample.layer[0].motion[0] == 2.0F);
    CHECK(build(Rig::kPeco, State::kBarrier));
    CHECK(sample.layer[0].motion[0] == 4.0F);
    CHECK(build(Rig::kPeco, State::kBarrier, Action::kGuard));
    CHECK(sample.layer[1].motion[0] == 6.0F);
    CHECK(build(Rig::kDragonPygmy, State::kBarrier));
    CHECK(sample.layer[0].motion[3] == 2.0F);
    actor.aura_flags = SceneAuraActive | SceneAuraDragonForm | SceneAuraWardBarrier;
    CHECK(bof3::ResolveAuraArchetype(actor) == Rig::kDragonWhelp);
    CHECK(bof3::ResolveAuraStatus(actor) == State::kBarrier);
    actor.aura_flags = SceneAuraActive | SceneAuraDragonForm | SceneAuraStanceFocus;
    actor.form_or_stat_hint = 10U;
    CHECK(bof3::ResolveAuraStatus(actor) == State::kFocus);
    actor.aura_flags = SceneAuraActive;
    actor.form_or_stat_hint = SceneCombatantEnemyFlag;
    actor.instance_key = static_cast<std::uint32_t>(ENEMY_ID_MYRIA) << 16U;
    CHECK(bof3::ResolveAuraArchetype(actor) == Rig::kBossMyria);
    actor.instance_key = static_cast<std::uint32_t>(ENEMY_ID_GAZER) << 16U;
    CHECK(bof3::ResolveAuraArchetype(actor) == Rig::kBossGazer);
    CHECK_FALSE(build(Rig::kBossGazer, State::kNone, Action::kRelease));
    CHECK_FALSE(build(Rig::kGarr, State::kNone));
    CHECK_FALSE(build(Rig::kCount, State::kBarrier));
    CHECK_FALSE(bof3::BuildTailoredAuraSample(actor, Rig::kGarr, State::kBarrier, Action::kIdle, 1,
                                              std::numeric_limits<float>::quiet_NaN(), 2.0F, 9U, 1U,
                                              sample));
}
