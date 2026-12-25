#include "console/gpu/precision.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"
#include "console/psyq/libgpu.h"
#include "console/psyq/libgte.h"
#include "console/psyq/precision.h"

#include "base/os/cpu.h"
#include "gpu_conformance_test_common.h"
#include "platform/video/hdr_color.h"
#include "platform/video/mpeg1.h"
#include "platform/video/render_overrides.h"
#include "platform/video/sdl/internal.h"
#include "platform/video/shader_hot_reload.h"
#include "platform/video/tex_upscale.h"
#include "platform/video/texture_source.h"
#include "platform/video/video.h"
#include "platform/video/weather_particles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace psx::test
{
void TestDaylight()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    const auto noon = RenderDaylightScene(2, 0, SceneRoad);
    const auto night = RenderDaylightScene(4, 0, SceneRoad);
    const auto golden = RenderDaylightScene(7, 0, SceneRoad);
    CHECK(noon != night);
    CHECK((golden != noon && golden != night));
    CHECK(RenderDaylightScene(5, 2250, SceneRoad) == noon);
    CHECK(RenderDaylightScene(5, 6750, SceneRoad, 2250U,
                              SceneEnvFlagHasClock | SceneEnvFlagPaused) == noon);
    CHECK(RenderDaylightScene(4, 0, SceneMap) == night);
    CHECK(RenderDaylightScene(4, 0, SceneOutdoorBattle) == night);
    CHECK(RenderDaylightScene(4, 0, SceneBattle) != night);
    CHECK(RenderDaylightScene(5, 6750, SceneRoad) == night);
    CHECK(RenderDaylightScene(6, 27000, SceneRoad) == night);
    CHECK(RenderDaylightScene(5, 0, SceneRoad) == RenderDaylightScene(5, 9000, SceneRoad));
    CHECK(RenderDaylightScene(1, 0, SceneMine) == RenderDaylightScene(4, 0, SceneMine));
    const auto ui_pixel = GridIdx(110, 110, kSwapBufferWidth) * 3U;
    CHECK(noon.at(ui_pixel) == night.at(ui_pixel));
    platform::gfx::SetSceneLighting(0, 2);
    const auto dawn = RenderDaylightScene(1, 0, SceneRoad);
    const auto dusk = RenderDaylightScene(3, 0, SceneRoad);
    const auto left = GridIdx(178, 118, kSwapBufferWidth) * 3U;
    const auto right = GridIdx(193, 118, kSwapBufferWidth) * 3U;
    CHECK(dawn.at(left) > dawn.at(right));
    CHECK(dusk.at(left) < dusk.at(right));
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void TestPausedLightAndSecondaryOt()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetSceneLighting(0, 0);
    g_field_environment = MakeFieldEnv(SceneCamp, 1U);
    DrawLightScene(false, 100, 0);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    // Toggle shadows ON while paused and confirm live replay updates the displayed frame.
    platform::gfx::SetSceneLighting(0, 2);
    platform::gfx::PresentPausedFrame();
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) < unlit.at(feet));

    // A secondary Inactive DrawOTag on the same tick must not wipe the just-rendered light page.
    DrawLightScene(false, 100, 0);
    const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    std::array<std::uint64_t, 1> secondary{};
    ClearOTagR(secondary.data(), 1);
    DrawOTag(secondary.data());
    DrawSync(0);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == lit);

    // An Inactive DrawOTag on page 1 on a new tick must not wipe displayed page 0.
    ConsumeOneVBlank();
    DRAWENV draw1{};
    SetDefDrawEnv(&draw1, 0, kSwapBufferHeight, kSwapBufferWidth, kSwapBufferHeight);
    PutDrawEnv(&draw1);
    ClearOTagR(secondary.data(), 1);
    DrawOTag(secondary.data());
    DrawSync(0);
    ShowBuffer(0);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == lit);
    platform::gfx::SetSceneLighting(0, 0);
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void DrawDeferredActorOt()
{
    DRAWENV offscreen{};
    SetDefDrawEnv(&offscreen, 640, 0, 128, 128);
    PutDrawEnv(&offscreen);
    std::array<std::uint64_t, 2> deferred{};
    ClearOTagR(deferred.data(), 2);
    auto* actor = AllocPrim<TILE>();
    SetTile(actor);
    setRGB0(actor, 200, 200, 200);
    setXY0(actor, 180, 90);
    setWH(actor, 12, 24);
    g_light_actor = &actor->r0;
    AddPrim(&deferred[1], actor);
    auto* bg = AllocPrim<TILE>();
    SetTile(bg);
    setRGB0(bg, 48, 96, 128);
    setXY0(bg, 0, 0);
    setWH(bg, 320, 240);
    AddPrim(&deferred[1], bg);
    auto* env = AllocPrim<DR_ENV>();
    DRAWENV main_env{};
    SetDefDrawEnv(&main_env, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
    main_env.isbg = 1;
    SetDrawEnv(env, &main_env);
    AddPrim(&deferred[1], env);
    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(root) - 1;
        });
    psx::SetPrimitiveOwner(&LightActor);
    DrawOTag(&deferred[1]);
    psx::SetPrimitiveOwner(nullptr);
    psx::SetOrderingTableWorldEnd(nullptr);
    g_light_actor = nullptr;
    DrawSync(0);
}

void CheckExplicitSceneAspectFlags(int extra)
{
    int w = 0;
    int h = 0;
    FieldEnvironment wide_env{};
    wide_env.flags = SceneEnvFlagWidescreenScene;
    platform::gfx::DefaultVideo().SetSceneLayer(psx::SceneLayer::Inactive, wide_env);
    for (int i = 0; i < 20; ++i)
    {
        ConsumeOneVBlank();
        RECT clear_area{0, 0, 320, 240};
        ClearImage(&clear_area, 32U, 64U, 96U);
        DrawSync(0);
    }
    (void)CaptureFrameVec(w, h);
    CHECK(w == 320 + (2 * extra));
    FieldEnvironment std_env{};
    std_env.flags = SceneEnvFlagStandard4x3Scene;
    platform::gfx::DefaultVideo().SetSceneLayer(psx::SceneLayer::Inactive, std_env);
    (void)CaptureFrameVec(w, h);
    CHECK(w == 320);
}

void TestDeferredLightAndWidescreenRetention()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetSceneLighting(0, 0);
    g_field_environment = MakeFieldEnv(SceneCamp, 1U);
    DrawLightScene(false, 100, 0);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetSceneLighting(0, 2);
    // Deferred BeginLightPage: OT starts while scissor is offscreen, then DR_AREA binds page 0.
    DrawDeferredActorOt();
    ShowBuffer(0);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) < unlit.at(feet));

    // SetSceneLayer(World) refreshes widescreen across >4 VBlanks without Port_OnFieldCamera.
    constexpr int kExtra = 54;
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(kExtra);
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    for (int i = 0; i < 6; ++i)
    {
        ConsumeOneVBlank();
        DrawLightScene(false, 100, 0);
    }
    int w = 0;
    int h = 0;
    (void)CaptureFrameVec(w, h);
    CHECK(w == 320 + (2 * kExtra));
    CheckExplicitSceneAspectFlags(kExtra);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
    platform::gfx::SetSceneLighting(0, 0);
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void TestFractionalMotionModes()
{
    for (const int mode : {static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
                           static_cast<int>(platform::gfx::MotionInterpolationMode::Fluid)})
    {
        BeginCanvas(4U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        platform::gfx::SetMotionInterpolationMode(mode);
        CHECK(platform::gfx::MotionInterpolationModeValue() == mode);
        platform::gfx::SetMotionInterpolationAlpha(0.0F);
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        int w = 0;
        int h = 0;
        ConsumeOneVBlank();
        const auto a0 = CaptureFrameVec(w, h);
        platform::gfx::SetMotionInterpolationAlpha(0.5F);
        const auto a25 = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        platform::gfx::SetMotionInterpolationAlpha(0.0F);
        const auto a50 = CaptureFrameVec(w, h);
        platform::gfx::SetMotionInterpolationAlpha(0.5F);
        const auto a75 = CaptureFrameVec(w, h);
        CHECK((!a0.empty() && !a25.empty() && !a50.empty() && !a75.empty()));
        CHECK((a25 != a0 && a25 != a50 && a75 != a50 && a75 != a25));
        // On a 60 Hz cadence (va == 0.0), dt == 1 must stay at the endpoint without backward jumps.
        platform::gfx::SetMotionInterpolationAlpha(0.0F);
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        ConsumeOneVBlank();
        const auto hold0 = CaptureFrameVec(w, h);
        const auto hold1 = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        const auto mid = CaptureFrameVec(w, h);
        CHECK((hold0 == hold1 && mid != hold0));
        platform::gfx::SetMotionInterpolationMode(0);
        platform::gfx::SetMotionInterpolationAlpha(0.0F);
    }
    platform::gfx::SetInternalResolution(1U);
}

void TestInternalResNoOpDoesNotRebuild()
{
    BeginCanvas(2U);
    int rebuilds = 0;
    platform::gfx::SetGPURebuildCallback(
        +[](void* user) noexcept { ++(*static_cast<int*>(user)); }, &rebuilds);
    platform::gfx::PresentDisplay(false);
    const int baseline = rebuilds;
    platform::gfx::SetDitherMode(1);
    platform::gfx::SetColor24Bit(true);
    platform::gfx::SetTextureFilter(1);
    platform::gfx::SetSceneLighting(1, 1);
    platform::gfx::SetFieldEffects({.color_grade = 1});
    platform::gfx::PresentDisplay(false);
    CHECK(rebuilds == baseline);
    platform::gfx::SetGPURebuildCallback(nullptr, nullptr);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetDitherMode(0);
    platform::gfx::SetColor24Bit(false);
    platform::gfx::SetTextureFilter(0);
    platform::gfx::SetInternalResolution(1U);
}

TILE* AddTestTile(OT_TYPE* ot, int x, int y, int w, int h, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b, bool semi = false)
{
    auto* tile = AllocPrim<TILE>();
    SetTile(tile);
    if (semi)
    {
        SetSemiTrans(tile, 1);
    }
    setRGB0(tile, r, g, b);
    setXY0(tile, static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
    setWH(tile, static_cast<std::int16_t>(w), static_cast<std::int16_t>(h));
    AddPrim(ot, tile);
    return tile;
}

void DrawWorldOt(OT_TYPE* root, const std::uint8_t* actor_rgb)
{
    g_light_actor = actor_rgb;
    psx::SetOrderingTableWorldEnd(
        [](const void* r, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(r) - 1;
        });
    psx::SetPrimitiveOwner(&LightActor);
    DrawOTag(root);
    psx::SetPrimitiveOwner(nullptr);
    psx::SetOrderingTableWorldEnd(nullptr);
    g_light_actor = nullptr;
    DrawSync(0);
}

void TestSemiTransOverlayPreservesActorShadow()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    g_field_environment = MakeFieldEnv(SceneOutdoorBattle, 1U);
    platform::gfx::SetSceneLighting(0, 0);
    DrawLightScene(false, 100, 0);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetSceneLighting(0, 2);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), 2);
    // Battle flash/afterimage companion sprite drawn semi-transparently over the opaque actor.
    (void)AddTestTile(&ot[1], 180, 90, 12, 24, 0, 0, 0, true);
    const auto* actor = AddTestTile(&ot[1], 180, 90, 12, 24, 200, 200, 200);
    (void)AddTestTile(&ot[1], 0, 0, 320, 240, 48, 96, 128);
    DrawWorldOt(&ot[1], &actor->r0);
    ShowBuffer(0);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) < unlit.at(feet));
    platform::gfx::SetSceneLighting(0, 0);
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void DrawOverlayFadeScene(bool semi, std::uint8_t shade, int page = 0)
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(page);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    (void)AddTestTile(ot.data(), 0, 0, kSwapBufferWidth, kSwapBufferHeight, shade, shade, shade,
                      semi);
    auto* mode = AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, GetTPage(1, 2, 320, 0), nullptr);
    AddPrim(ot.data(), mode);
    (void)AddTestTile(ot.data(), 108, 108, 20, 12, 32, 96, 128, true);
    (void)AddTestTile(&ot[1], 128, 0, 8, 240, 0, 0, 0, false);
    (void)AddTestTile(&ot[1], 100, 100, 10, 10, 192, 64, 0, true);
    const auto* actor = AddTestTile(&ot[1], 180, 90, 12, 24, 240, 240, 240, false);
    (void)AddTestTile(&ot[1], 0, 0, 320, 240, 48, 96, 128, false);
    auto* light_mode = AllocPrim<DR_MODE>();
    SetDrawMode(light_mode, 0, 0, GetTPage(0, 1, 0, 0), nullptr);
    AddPrim(&ot[1], light_mode);
    DrawWorldOt(&ot[1], &actor->r0);
}

void DrawWorldDimScene()
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(0);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    (void)AddTestTile(&ot[1], 0, 0, kSwapBufferWidth, kSwapBufferHeight, 24, 24, 24, true);
    auto* mode = AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, GetTPage(1, 2, 320, 0), nullptr);
    AddPrim(&ot[1], mode);
    const auto* actor = AddTestTile(&ot[1], 180, 90, 12, 24, 240, 240, 240, false);
    (void)AddTestTile(&ot[1], 0, 0, 320, 240, 48, 96, 128, false);
    auto* light_mode = AllocPrim<DR_MODE>();
    SetDrawMode(light_mode, 0, 0, GetTPage(0, 1, 0, 0), nullptr);
    AddPrim(&ot[1], light_mode);
    DrawWorldOt(&ot[1], &actor->r0);
}

void DrawWideFadeScene(int extra, int wide_w)
{
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(0);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    (void)AddTestTile(ot.data(), 0, 0, kSwapBufferWidth, kSwapBufferHeight, 24, 24, 24, true);
    auto* mode = AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, GetTPage(1, 2, 320, 0), nullptr);
    AddPrim(ot.data(), mode);
    (void)AddTestTile(&ot[1], -extra, 0, wide_w, kSwapBufferHeight, 64, 96, 128, false);
    DrawWorldOt(&ot[1], nullptr);
}

void CheckUITileMatches(const std::vector<std::uint8_t>& actual,
                        const std::vector<std::uint8_t>& expected)
{
    for (int y = 108; y < 120; ++y)
    {
        const auto offset = GridIdx(108, y, kSwapBufferWidth) * 3U;
        CHECK(std::memcmp(actual.data() + offset, expected.data() + offset, std::size_t{20} * 3U) ==
              0);
    }
}

void TestOverlayFadePreservesShaders()
{
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    DrawOverlayFadeScene(true, 32);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);

    platform::gfx::SetSceneLighting(2, 2);
    platform::gfx::SetFieldEffects({});
    DrawOverlayFadeScene(true, 32);
    const auto faded_lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto feet_pixel = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(faded_lit != base);
    CHECK(faded_lit.at(near_pixel) > base.at(near_pixel));
    CHECK(faded_lit.at(feet_pixel) < base.at(feet_pixel));
    CheckUITileMatches(faded_lit, base);

    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({.weather = 3, .color_grade = 1});
    DrawOverlayFadeScene(true, 32);
    const auto faded_fx = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(faded_fx != base);
    CheckUITileMatches(faded_fx, base);

    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    DrawOverlayFadeScene(false, 0);
    const auto blackout_base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetSceneLighting(2, 2);
    platform::gfx::SetFieldEffects({.weather = 3, .color_grade = 1});
    DrawOverlayFadeScene(false, 0);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == blackout_base);
}

void TestWideFadeWingsPreserveEffects()
{
    constexpr int kExtra = 54;
    const int wide_w = kSwapBufferWidth + (2 * kExtra);
    g_field_environment = MakeFieldEnv(SceneRoad, 64U);
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(kExtra);
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    DrawWideFadeScene(kExtra, wide_w);
    const auto wide_base = CapturePresentVec(wide_w, kSwapBufferHeight);
    platform::gfx::SetFieldEffects({.color_grade = 1});
    DrawWideFadeScene(kExtra, wide_w);
    const auto wide_lit = CapturePresentVec(wide_w, kSwapBufferHeight);
    for (const int x : {16, wide_w / 2, wide_w - 16})
    {
        const auto px = GridIdx(x, 120, wide_w) * 3U;
        CHECK(std::memcmp(wide_lit.data() + px, wide_base.data() + px, 3U) != 0);
    }
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
}

void TestWorldDimAndMoveImagePreserveShaders()
{
    const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto feet_pixel = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    g_field_environment = MakeFieldEnv(SceneCamp, 64U);
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetSceneLighting(0, 0);
    DrawWorldDimScene();
    const auto world_dim_base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetSceneLighting(0, 2);
    DrawWorldDimScene();
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet_pixel) <
          world_dim_base.at(feet_pixel));

    platform::gfx::SetSceneLighting(2, 2);
    platform::gfx::SetFieldEffects({});
    DrawLightScene(true, 100, 0);
    RECT copy_src{0, 0, kSwapBufferWidth, kSwapBufferHeight};
    MoveImage(&copy_src, 0, kSwapBufferHeight);
    DrawSync(0);
    ShowBuffer(kSwapBufferHeight);
    const auto moved_lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetFieldEffects({.color_grade = 1});
    platform::gfx::SetSceneLighting(0, 0);
    const auto moved_fx = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetFieldEffects({});
    const auto moved_unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(moved_lit != moved_unlit);
    CHECK(moved_lit.at(near_pixel) > moved_unlit.at(near_pixel));
    CHECK(moved_lit.at(feet_pixel) < moved_unlit.at(feet_pixel));
    CHECK(moved_fx != moved_unlit);
}

void TestTransitionShaderPersistence()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    g_field_environment = MakeFieldEnv(SceneCamp, 64U);
    TestOverlayFadePreservesShaders();
    TestWideFadeWingsPreserveEffects();
    TestWorldDimAndMoveImagePreserveShaders();
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void TestNightSpellLightingSmoothness()
{
    const FieldEnvironment prev_env = g_field_environment;
    BeginCanvas(2U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    g_field_environment = MakeFieldEnv(SceneOutdoorBattle, 1U);
    platform::gfx::SetSceneLighting(2, 0);
    platform::gfx::FieldEffects fx{};
    fx.weather = 2;
    fx.day_night_cycle = 4;
    platform::gfx::SetFieldEffects(fx);

    auto* spell = AllocPrim<POLY_G4>();
    SetPolyG4(spell);
    SetSemiTrans(spell, 1);
    setRGB0(spell, 0, 0, 0);
    setRGB1(spell, 255, 255, 255);
    setRGB2(spell, 64, 64, 64);
    setRGB3(spell, 255, 255, 255);
    setXY4(spell, 20, 40, 100, 40, 20, 120, 100, 120);
    DrawLightScene(false, 100, 0, {}, {spell, GetTPage(0, 1, 320, 256)});
    const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    auto luma_at = [&image](int x, int y)
    {
        const auto off = GridIdx(x, y, kSwapBufferWidth) * 3U;
        return (2126 * static_cast<int>(image.at(off))) +
               (7152 * static_cast<int>(image.at(off + 1U))) +
               (722 * static_cast<int>(image.at(off + 2U)));
    };
    const int outside_luma = luma_at(16, 60);
    const int skirt_luma = luma_at(22, 60);
    const int core_luma = luma_at(94, 80);
    // Faint translucent skirt must blend smoothly with night ground without a harsh daytime box.
    CHECK(std::abs(skirt_luma - outside_luma) < 350000);
    // Bright spell core must stay vividly brighter than the night-darkened ground.
    CHECK(core_luma > outside_luma + 800000);

    platform::gfx::SetFieldEffects({});
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
    g_field_environment = prev_env;
}

void TestSceneLighting()
{
    TestRadianceCascades();
    TestEffectLighting();
    TestSpellLighting();
    TestNightSpellLightingSmoothness();
    TestSpriteLightResponse();
    TestSoftShadows();
    TestPausedShadows();
    TestPausedLightAndSecondaryOt();
    TestDeferredLightAndWidescreenRetention();
    TestSemiTransOverlayPreservesActorShadow();
    TestTransitionShaderPersistence();
    TestRestoredLighting();
    TestLightDirection();
    TestLightControls();
    TestSceneLightLimits();
    TestFieldEffects();
    TestDaylight();
}

void TestMotionDirectionReversal()
{
    for (const int mode : {static_cast<int>(platform::gfx::MotionInterpolationMode::Standard),
                           static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
                           static_cast<int>(platform::gfx::MotionInterpolationMode::Fluid)})
    {
        BeginCanvas(4U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        platform::gfx::SetMotionInterpolationMode(mode);
        platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
        // Move +8 px (10 -> 18) then reverse -8 px (18 -> 10).
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        DrawScrollingPage(0, 10, true, 24, 0, true);
        int w = 0;
        int h = 0;
        ConsumeOneVBlank();
        if (mode != static_cast<int>(platform::gfx::MotionInterpolationMode::Standard))
        {
            platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
            const auto q25 = CaptureFrameVec(w, h);
            CHECK((w == 320 * 4 && h == 240 * 4 && !q25.empty()));
            if (w == 320 * 4 && h == 240 * 4 && !q25.empty())
            {
                const auto px = [&](int x) { return GridIdx((x * 4) + 2, (12 * 4) + 2, w) * 3U; };
                // At alpha=0.25 from 18 toward 10, tile sits at [16, 20): no backward lurch >18.
                CHECK(q25[px(16)] == 255U);
                CHECK(q25[px(21)] == 0U);
            }
        }
        ConsumeOneVBlank();
        platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
        const auto mid = CaptureFrameVec(w, h);
        CHECK((w == 320 * 4 && h == 240 * 4 && !mid.empty()));
        if (w == 320 * 4 && h == 240 * 4 && !mid.empty())
        {
            const auto px = [&](int x) { return GridIdx((x * 4) + 2, (12 * 4) + 2, w) * 3U; };
            // At alpha=0.5 from 18 toward 10, tile sits cleanly at [14, 18).
            CHECK(mid[px(15)] == 255U);
            CHECK(mid[px(19)] == 0U);
            CHECK(mid[px(21)] == 0U);
        }
        platform::gfx::SetMotionInterpolationMode(0);
        platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    }
    platform::gfx::SetInternalResolution(1U);
}

void TestFixed60HzCadenceLocksAlpha()
{
    for (const int mode : {static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
                           static_cast<int>(platform::gfx::MotionInterpolationMode::Fluid)})
    {
        BeginCanvas(4U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        platform::gfx::SetMotionInterpolationMode(mode);
        platform::gfx::SetMotionInterpolationAlpha(0.0F, false);
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        int w = 0;
        int h = 0;
        ConsumeOneVBlank();
        const auto endpoint = CaptureFrameVec(w, h);
        CHECK(!endpoint.empty());
        for (const float va : {0.25F, 0.5F, 0.75F, 0.99F})
        {
            platform::gfx::SetMotionInterpolationAlpha(va, false);
            CHECK(CaptureFrameVec(w, h) == endpoint);
        }
        ConsumeOneVBlank();
        platform::gfx::SetMotionInterpolationAlpha(0.0F, false);
        const auto midpoint = CaptureFrameVec(w, h);
        CHECK((!midpoint.empty() && midpoint != endpoint));
        for (const float va : {0.25F, 0.5F, 0.75F, 0.99F})
        {
            platform::gfx::SetMotionInterpolationAlpha(va, false);
            CHECK(CaptureFrameVec(w, h) == midpoint);
        }
        platform::gfx::SetMotionInterpolationMode(0);
        platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    }
    platform::gfx::SetInternalResolution(1U);
}

std::vector<std::uint8_t> RenderStripedQuadAtDepth(const std::vector<std::uint16_t>& stripes,
                                                   unsigned scale, float depth)
{
    BeginCanvas(scale);
    UploadTexPage16(stripes);
    const auto tpage = static_cast<std::uint16_t>(GetTPage(2, 0, kTexPageX, kTexPageY) | 0x2000U);
    std::array<platform::gfx::detail::GPUVertex, 4> q{};
    constexpr std::array<std::int16_t, 4> kXs{16, 32, 16, 32};
    constexpr std::array<std::int16_t, 4> kYs{16, 16, 32, 32};
    constexpr std::array<std::int16_t, 4> kUs{0, 16, 0, 16};
    constexpr std::array<std::int16_t, 4> kVs{0, 0, 16, 16};
    for (std::size_t i = 0; i < q.size(); ++i)
    {
        q[i].x = kXs[i];
        q[i].y = kYs[i];
        q[i].u = kUs[i];
        q[i].v = kVs[i];
        q[i].tpage = tpage;
        q[i].r = q[i].g = q[i].b = 128U;
        q[i].a = 255U;
        q[i].twin = platform::gfx::detail::kDefaultTwin;
        q[i].u_max = 16;
        q[i].v_max = 16;
        q[i].projected =
            depth != 0.0F ? platform::gfx::detail::ProjectedPoint{static_cast<float>(kXs[i]),
                                                                  static_cast<float>(kYs[i]), depth}
                          : platform::gfx::detail::ProjectedPoint{};
    }
    constexpr std::array<std::uint16_t, 6> kIdx = {0, 1, 2, 2, 1, 3};
    platform::gfx::detail::AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), true, false,
                                          platform::gfx::detail::PsxBlendMode::Opaque,
                                          {16, 16, 16, 16}, {0, 0, 0, 0});
    Draw_FlushBuffer();
    int w = 0;
    int h = 0;
    return CaptureFrameVec(w, h);
}

void TestSubpixelOrthographicUvMatchesInteger()
{
    constexpr unsigned kScale = 4U;
    std::vector<std::uint16_t> stripes(static_cast<std::size_t>(kTexPageSize) * kTexPageSize,
                                       Rgb5551(0, 0, 31));
    for (int y = 0; y < kTexPageSize; ++y)
    {
        for (int x = 0; x < kTexPageSize; x += 2)
        {
            stripes[GridIdx(x, y, kTexPageSize)] = Rgb5551(31, 0, 0);
        }
    }
    const auto integer_frame = RenderStripedQuadAtDepth(stripes, kScale, 0.0F);
    const auto subpixel_ortho = RenderStripedQuadAtDepth(stripes, kScale, -1.0F);
    CHECK((!integer_frame.empty() && subpixel_ortho == integer_frame));
    platform::gfx::SetInternalResolution(1U);
}

void CheckAllPositiveDepth(std::span<const PreciseVertex> verts)
{
    for (const auto& pv : verts)
    {
        CHECK(pv.depth > 0.0F);
    }
}

void CheckPgxpCPUOverwriteAndClamp(POLY_F4* f4)
{
    int32_t p = 0;
    int32_t flag = 0;
    f4->x0 = static_cast<std::int16_t>(f4->x0 + 4);
    Draw_ResetBuffer();
    (void)Draw_PushPrim(reinterpret_cast<const std::uint32_t*>(&f4->r0), 5, 0U);
    CHECK(platform::gfx::detail::ActiveGPU().batch.vertex_count == 4U);
    CHECK(platform::gfx::detail::ActiveGPU().batch.vertices[0].projected.depth == 0.0F);
    Draw_ResetBuffer();

    SVECTOR off0{-1500, -10, 0, 0};
    SVECTOR off1{-220, -10, 0, 0};
    SVECTOR off2{-1500, 10, 0, 0};
    SVECTOR off3{-220, 10, 0, 0};
    auto* clamped = AllocPrim<POLY_F4>();
    SetPolyF4(clamped);
    PsxPrecision_RotTransPers4(&off0, &off1, &off2, &off3, reinterpret_cast<int32_t*>(&clamped->x0),
                               reinterpret_cast<int32_t*>(&clamped->x1),
                               reinterpret_cast<int32_t*>(&clamped->x2),
                               reinterpret_cast<int32_t*>(&clamped->x3), &p, &flag);
    CHECK((clamped->x0 == -1024 && clamped->x2 == -1024));
    Draw_SetAreaStart(0, 0);
    Draw_SetAreaEnd(1023, 511);
    Draw_SetOffset(512, 0);
    Draw_ResetBuffer();
    (void)Draw_PushPrim(reinterpret_cast<const std::uint32_t*>(&clamped->r0), 5, 0U);
    CHECK(platform::gfx::detail::ActiveGPU().batch.vertex_count == 4U);
    CHECK(platform::gfx::detail::ActiveGPU().batch.vertices[0].projected.depth > 0.0F);
    CHECK(platform::gfx::detail::ActiveGPU().batch.vertices[0].projected.x < -1024.0F);
    Draw_ResetBuffer();
    Draw_SetOffset(0, 0);
}

POLY_F4* CheckPgxpQuadCaptures(SVECTOR& v0, SVECTOR& v1, SVECTOR& v2, SVECTOR& v3)
{
    int32_t p = 0;
    int32_t flag = 0;
    auto* f4 = AllocPrim<POLY_F4>();
    SetPolyF4(f4);
    setRGB0(f4, 200, 100, 50);
    PsxPrecision_RotTransPers4(&v0, &v1, &v2, &v3, reinterpret_cast<int32_t*>(&f4->x0),
                               reinterpret_cast<int32_t*>(&f4->x1),
                               reinterpret_cast<int32_t*>(&f4->x2),
                               reinterpret_cast<int32_t*>(&f4->x3), &p, &flag);
    std::array<const void*, 4> addrs4{&f4->x0, &f4->x1, &f4->x2, &f4->x3};
    std::array<PreciseVertex, 4> out4{};
    CHECK(psx::FindProjectedVertices(addrs4.data(), 4U, out4.data()));
    CheckAllPositiveDepth(out4);

    auto* f3 = AllocPrim<POLY_F3>();
    SetPolyF3(f3);
    PsxPrecision_RotTransPers3(&v0, &v1, &v2, reinterpret_cast<int32_t*>(&f3->x0),
                               reinterpret_cast<int32_t*>(&f3->x1),
                               reinterpret_cast<int32_t*>(&f3->x2), &p, &flag);
    std::array<const void*, 3> addrs3{&f3->x0, &f3->x1, &f3->x2};
    std::array<PreciseVertex, 3> out3{};
    CHECK(psx::FindProjectedVertices(addrs3.data(), 3U, out3.data()));
    CheckAllPositiveDepth(out3);
    return f4;
}

void TestPgxpMemoryCaptureAndClamping()
{
    BeginCanvas(4U);
    psx::SetProjectionHooks({});
    psx::SetPrecision(true);
    InitGeom();
    SetGeomOffset(160, 120);
    SetGeomScreen(160);
    MATRIX id{};
    id.m[0][0] = id.m[1][1] = id.m[2][2] = ONE;
    id.t[2] = 200;
    SetRotMatrix(&id);
    SetTransMatrix(&id);
    SVECTOR v0{-40, -20, 0, 0};
    SVECTOR v1{40, -20, 0, 0};
    SVECTOR v2{-40, 20, 0, 0};
    SVECTOR v3{40, 20, 0, 0};
    auto* f4 = CheckPgxpQuadCaptures(v0, v1, v2, v3);

    int32_t p = 0;
    int32_t flag = 0;
    auto* avg4 = AllocPrim<POLY_F4>();
    SetPolyF4(avg4);
    PsxPrecision_RotAverage4(&v0, &v1, &v2, &v3, reinterpret_cast<int32_t*>(&avg4->x0),
                             reinterpret_cast<int32_t*>(&avg4->x1),
                             reinterpret_cast<int32_t*>(&avg4->x2),
                             reinterpret_cast<int32_t*>(&avg4->x3), &p, &flag);
    std::array<const void*, 4> avg_addrs{&avg4->x0, &avg4->x1, &avg4->x2, &avg4->x3};
    std::array<PreciseVertex, 4> avg_out{};
    CHECK(psx::FindProjectedVertices(avg_addrs.data(), 4U, avg_out.data()));
    CheckAllPositiveDepth(avg_out);
    CheckPgxpCPUOverwriteAndClamp(f4);
    psx::InvalidateTransientProjections();
    psx::InvalidateTransientProjections();
    CHECK(!psx::FindProjectedVertices(avg_addrs.data(), 4U, avg_out.data()));
    psx::SetPrecision(false);
    psx::SetProjectionHooks({});
    platform::gfx::SetInternalResolution(1U);
}

void EmitFlatQuad(int x0, int x1, int y0, int y1, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                  bool semi)
{
    auto* q = AllocPrim<POLY_F4>();
    SetPolyF4(q);
    SetSemiTrans(q, semi ? 1 : 0);
    setRGB0(q, r, g, b);
    setXY4(q, static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y1),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y1));
    SubmitPrim(q);
}

void CheckUnclippedAfterStretchedOverlay(int extra, int full_w, int height)
{
    int w = 0;
    int h = 0;
    platform::gfx::DefaultVideo().SetViewportClip(false);
    // Regression: a stretched semi-transparent textured overlay while unclipped must not latch
    // clip_to_viewport=true and clip subsequent unclipped draws out of the widescreen margins.
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 31)));
    EmitFlatQuad(-extra, 320 + extra, 0, height, 200U, 0U, 0U, false);
    auto* overlay = AllocPrim<POLY_FT4>();
    SetPolyFT4(overlay);
    SetSemiTrans(overlay, 1);
    SetShadeTex(overlay, 1);
    overlay->tpage = GetTPage(2, 1, kTexPageX, kTexPageY);
    overlay->clut = 0U;
    setXY4(overlay, 0, 0, 319, 0, 0, 239, 319, 239);
    setUV4(overlay, 0, 0, 15, 0, 0, 15, 15, 15);
    SubmitPrim(overlay);
    EmitFlatQuad(-extra, -10, 0, height, 0U, 200U, 0U, false);
    EmitFlatQuad(330, 320 + extra, 0, height, 0U, 200U, 0U, false);
    const auto frame_c = CaptureFrameVec(w, h);
    CHECK((w == full_w && h == height && !frame_c.empty()));
    if (w == full_w && h == height && !frame_c.empty())
    {
        for (const int x : {10, full_w - 10})
        {
            const auto idx = GridIdx(x, 120, w) * 3U;
            CHECK((frame_c[idx] < 16U && frame_c[idx + 1U] > 120U && frame_c[idx + 2U] < 16U));
        }
    }
}

void TestWideBypassClipSemiTransMargins()
{
    constexpr int kExtra = 54;
    constexpr int kFullW = 320 + (2 * kExtra);
    constexpr int kHeight = 240;
    BeginCanvas(1U);
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(kExtra);
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, kHeight);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, kHeight);
    draw.tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    PutDrawEnv(&draw);

    platform::gfx::DefaultVideo().SetViewportClip(false);
    EmitFlatQuad(-kExtra, 320 + kExtra, 0, kHeight, 0U, 0U, 198U, false);
    platform::gfx::DefaultVideo().SetViewportClip(true);
    EmitFlatQuad(0, 319, 0, 239, 198U, 0U, 0U, true);
    int w = 0;
    int h = 0;
    const auto frame_a = CaptureFrameVec(w, h);
    CHECK((w == kFullW && h == kHeight && !frame_a.empty()));
    if (w == kFullW && h == kHeight && !frame_a.empty())
    {
        for (const int x : {10, kExtra + 160, kExtra + 319, kFullW - 10})
        {
            const auto idx = GridIdx(x, 120, w) * 3U;
            CHECK((frame_a[idx] > 60U && frame_a[idx + 1U] < 16U && frame_a[idx + 2U] > 60U));
        }
    }
    platform::gfx::DefaultVideo().SetViewportClip(false);
    EmitFlatQuad(-kExtra, 320 + kExtra, 0, kHeight, 0U, 198U, 0U, false);
    platform::gfx::DefaultVideo().SetViewportClip(true);
    EmitFlatQuad(-kExtra, 320 + kExtra, 0, 239, 198U, 0U, 0U, true);
    const auto frame_b = CaptureFrameVec(w, h);
    CHECK((w == kFullW && h == kHeight && !frame_b.empty()));
    if (w == kFullW && h == kHeight && !frame_b.empty())
    {
        for (const int x : {10, kExtra + 160, kFullW - 10})
        {
            const auto idx = GridIdx(x, 120, w) * 3U;
            CHECK((frame_b[idx] > 60U && frame_b[idx + 1U] > 60U && frame_b[idx + 2U] < 16U));
        }
    }
    CheckUnclippedAfterStretchedOverlay(kExtra, kFullW, kHeight);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
}

std::uint64_t FixedModelOwner([[maybe_unused]] const void* packet,
                              [[maybe_unused]] const std::int16_t** anchor)
{
    constexpr std::uint64_t kModelName = 0x1234U;
    return kModelName;
}

void BeginMotionPage(int page, int page_height, bool scrolling)
{
    platform::gfx::QueueFieldMotion(VSyncCount(), scrolling);
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    DISPENV display{};
    SetDefDispEnv(&display, 0, page_height - page, 320, page_height);
    PutDispEnv(&display);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, 320, page_height);
    draw.isbg = 1;
    PutDrawEnv(&draw);
}

void TestNamedModelCullShiftNoWarp()
{
    constexpr int kPageHeight = 240;
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolation(true);
    psx::SetPrimitiveOwner(&FixedModelOwner);
    const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);

    BeginMotionPage(0, kPageHeight, false);
    EmitFt4(20, 40, 36, 40, 20, 56, 36, 56, 0, 0, 16, 16, tpage);
    EmitFt4(120, 40, 136, 40, 120, 56, 136, 56, 32, 0, 48, 16, tpage);
    EmitFt4(20, 120, 36, 120, 20, 136, 36, 136, 64, 0, 80, 16, tpage);
    EmitFt4(20, 150, 36, 150, 20, 166, 36, 166, 80, 0, 96, 16, tpage);
    EmitFt4(20, 180, 36, 180, 20, 196, 36, 196, 96, 0, 112, 16, tpage);

    BeginMotionPage(kPageHeight, kPageHeight, true);
    EmitFt4(122, 40, 138, 40, 122, 56, 138, 56, 32, 0, 48, 16, tpage);
    EmitFt4(22, 120, 38, 120, 22, 136, 38, 136, 64, 0, 80, 16, tpage);
    EmitFt4(22, 150, 38, 150, 22, 166, 38, 166, 80, 0, 96, 16, tpage);
    EmitFt4(22, 180, 38, 180, 22, 196, 38, 196, 96, 0, 112, 16, tpage);

    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    const auto mid = CaptureFrameVec(w, h);
    CHECK((w == 320 && h == kPageHeight && !mid.empty()));
    if (w == 320 && h == kPageHeight && !mid.empty())
    {
        CHECK(mid[GridIdx(75, 48, w) * 3U] == 0U);
        CHECK(mid[GridIdx(120, 48, w) * 3U] == 0U);
        CHECK(mid[GridIdx(121, 48, w) * 3U] == 255U);
        CHECK(mid[GridIdx(129, 48, w) * 3U] == 255U);
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::gfx::SetMotionInterpolation(false);
}

struct RotationTestEntry
{
    const void* packet = nullptr;
    std::array<PreciseVertex, 4> verts{};
};

std::vector<RotationTestEntry> s_rot_entries;
std::uint64_t s_rot_owner = 0U;

const PreciseVertex* LookupRotationEntry(const void* packet)
{
    for (const auto& e : s_rot_entries)
    {
        if (e.packet == packet)
        {
            return e.verts.data();
        }
    }
    return nullptr;
}

std::uint64_t RotationModelOwner([[maybe_unused]] const void* packet,
                                 [[maybe_unused]] const std::int16_t** anchor)
{
    return s_rot_owner;
}

void SaveMotionPpmIfRequested(const char* name, int w, int h, const std::vector<std::uint8_t>& rgb)
{
    const char* dir = std::getenv("TEST_GPU_MOTION_SHOTS");
    if (dir == nullptr || dir[0] == '\0' || w <= 0 || h <= 0 || rgb.empty())
    {
        return;
    }
    const std::string path = std::string(dir) + "/" + name + ".ppm";
    if (std::FILE* fp = std::fopen(path.c_str(), "wb"))
    {
        std::fprintf(fp, "P6\n%d %d\n255\n", w, h);
        (void)std::fwrite(rgb.data(), 1U, rgb.size(), fp);
        std::fclose(fp);
    }
}

void BeginMotionCameraPage(int page, int page_height, bool scrolling,
                           const psx::FieldCameraSnapshot& camera)
{
    platform::gfx::QueueFieldMotion(VSyncCount(), scrolling, &camera);
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    DISPENV display{};
    SetDefDispEnv(&display, 0, page_height - page, 320, page_height);
    PutDispEnv(&display);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, 320, page_height);
    draw.isbg = 1;
    PutDrawEnv(&draw);
}

psx::FieldCameraSnapshot MakeTestFieldCamera(std::int16_t yaw, std::uint64_t epoch) noexcept
{
    return psx::FieldCameraSnapshot{
        .x = 0,
        .y = 0U,
        .height = 0,
        .pitch = 0,
        .roll = 0,
        .yaw = yaw,
        .offset_x = 0,
        .offset_y = 0,
        .offset_z = 0,
        .focal = 1000.0F,
        .cx = 159.5F,
        .cy = 119.5F,
        .epoch = epoch,
        .valid = true,
    };
}

void EmitCameraWorldQuad(std::uint64_t owner, float wx, float wy, float wz, float half,
                         const psx::FieldCameraSnapshot& cam, std::uint8_t r, std::uint8_t g,
                         std::uint8_t b)
{
    // Matches PsyQ RotMatrix where angle.vz is yaw (Z-axis rotation).
    constexpr double kAngleToRad = (2.0 * std::numbers::pi) / 4096.0;
    const double sz = std::sin(static_cast<double>(cam.yaw) * kAngleToRad);
    const double cz = std::cos(static_cast<double>(cam.yaw) * kAngleToRad);
    const std::array<std::pair<float, float>, 4> corners{{
        {wx - half, wy - half},
        {wx + half, wy - half},
        {wx - half, wy + half},
        {wx + half, wy + half},
    }};
    s_rot_owner = owner;
    auto* q = AllocPrim<POLY_F4>();
    SetPolyF4(q);
    setRGB0(q, r, g, b);
    RotationTestEntry entry{.packet = &q->r0, .verts = {}};
    std::array<std::int16_t, 4> xs{};
    std::array<std::int16_t, 4> ys{};
    for (std::size_t i = 0; i < 4U; ++i)
    {
        const double vx = (cz * corners[i].first) - (sz * corners[i].second);
        const double vy = (sz * corners[i].first) + (cz * corners[i].second);
        const double vz = wz + 4500.0;
        const auto px = static_cast<float>(cam.cx + (vx * cam.focal / vz));
        const auto py = static_cast<float>(cam.cy + (vy * cam.focal / vz));
        xs[i] = static_cast<std::int16_t>(std::lround(px));
        ys[i] = static_cast<std::int16_t>(std::lround(py));
        const auto packed =
            static_cast<std::uint16_t>(xs[i]) | (static_cast<std::uint32_t>(ys[i]) << 16U);
        entry.verts[i] = {px,
                          py,
                          static_cast<float>(vz),
                          packed,
                          0U,
                          static_cast<float>(vx),
                          static_cast<float>(vy),
                          cam.focal,
                          cam.cx,
                          cam.cy};
    }
    setXY4(q, xs[0], ys[0], xs[1], ys[1], xs[2], ys[2], xs[3], ys[3]);
    s_rot_entries.push_back(entry);
    SubmitPrim(q);
}

void EmitDepthQuad(std::uint64_t owner, float view_x, float view_y, float view_z, float half,
                   std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    constexpr float kFocal = 250.0F;
    constexpr float kCx = 160.0F;
    constexpr float kCy = 120.0F;
    const std::array<std::pair<float, float>, 4> corners{{
        {view_x - half, view_y - half},
        {view_x + half, view_y - half},
        {view_x - half, view_y + half},
        {view_x + half, view_y + half},
    }};
    s_rot_owner = owner;
    auto* q = AllocPrim<POLY_F4>();
    SetPolyF4(q);
    setRGB0(q, r, g, b);
    RotationTestEntry entry{.packet = &q->r0, .verts = {}};
    std::array<std::int16_t, 4> xs{};
    std::array<std::int16_t, 4> ys{};
    for (std::size_t i = 0; i < 4U; ++i)
    {
        const float px = kCx + (corners[i].first * kFocal / view_z);
        const float py = kCy + (corners[i].second * kFocal / view_z);
        xs[i] = static_cast<std::int16_t>(std::lround(px));
        ys[i] = static_cast<std::int16_t>(std::lround(py));
        const auto packed =
            static_cast<std::uint16_t>(xs[i]) | (static_cast<std::uint32_t>(ys[i]) << 16U);
        entry.verts[i] = {px,     py,  view_z, packed, 0U, corners[i].first, corners[i].second,
                          kFocal, kCx, kCy};
    }
    setXY4(q, xs[0], ys[0], xs[1], ys[1], xs[2], ys[2], xs[3], ys[3]);
    s_rot_entries.push_back(entry);
    SubmitPrim(q);
}

void EmitFluidCameraRotationScene(int page_height, std::int16_t yaw)
{
    const auto cam0 = MakeTestFieldCamera(0, 1U);
    const auto cam1 = MakeTestFieldCamera(yaw, 1U);
    BeginMotionCameraPage(0, page_height, false, cam0);
    EmitCameraWorldQuad(1U, -160.0F, -120.0F, -2000.0F, 30.0F, cam0, 200U, 0U, 0U);
    EmitCameraWorldQuad(2U, -160.0F, 120.0F, -2000.0F, 30.0F, cam0, 200U, 0U, 0U);
    EmitCameraWorldQuad(3U, 0.0F, 0.0F, -2000.0F, 30.0F, cam0, 200U, 0U, 0U);
    BeginMotionCameraPage(page_height, page_height, true, cam1);
    EmitCameraWorldQuad(1U, -160.0F, -120.0F, -2000.0F, 30.0F, cam1, 200U, 0U, 0U);
    EmitCameraWorldQuad(2U, -160.0F, 120.0F, -2000.0F, 30.0F, cam1, 200U, 0U, 0U);
    EmitCameraWorldQuad(3U, 0.0F, 0.0F, -2000.0F, 30.0F, cam1, 200U, 0U, 0U);
    // Newly entering outer-edge quad present only on cam1: must reproject via SE(3) cam(alpha).
    EmitCameraWorldQuad(4U, 250.0F, 0.0F, -2000.0F, 12.0F, cam1, 0U, 255U, 0U);
}

void TestFluidCameraRotationBackfill()
{
    constexpr int kPageHeight = 240;
    constexpr int kScale = 4;
    constexpr std::int16_t kYaw = 128;
    BeginCanvas(static_cast<unsigned>(kScale));
    psx::SetPrecision(true);
    psx::SetProjectionHooks({nullptr, &LookupRotationEntry});
    psx::SetPrimitiveOwner(&RotationModelOwner);
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Fluid));
    s_rot_entries.clear();
    EmitFluidCameraRotationScene(kPageHeight, kYaw);
    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    // At dt=1, pending_alpha=0.0 must hold alpha=0.0 (not flash cam1 at alpha=1.0).
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    const auto q0 = CaptureFrameVec(w, h);
    CHECK((w == 320 * kScale && h == kPageHeight * kScale && !q0.empty()));
    if (w == 320 * kScale && h == kPageHeight * kScale && !q0.empty())
    {
        CHECK(q0[(GridIdx((259 * kScale) + 2, (115 * kScale) + 2, w) * 3U) + 1U] == 255U);
        CHECK(q0[(GridIdx((259 * kScale) + 2, (145 * kScale) + 2, w) * 3U) + 1U] == 0U);
    }
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    const auto q25 = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_se3_rotation_q25", w, h, q25);
    CHECK((w == 320 * kScale && h == kPageHeight * kScale && !q25.empty()));
    if (w == 320 * kScale && h == kPageHeight * kScale && !q25.empty())
    {
        // Under PsyQ Z-axis yaw=0->128 (alpha=0.25), quad spans y~[112,136] vs cam1 y~[127,151].
        CHECK(q25[(GridIdx((259 * kScale) + 2, (120 * kScale) + 2, w) * 3U) + 1U] == 255U);
        CHECK(q25[(GridIdx((259 * kScale) + 2, (145 * kScale) + 2, w) * 3U) + 1U] == 0U);
    }
    s_rot_entries.clear();
    psx::SetPrimitiveOwner(nullptr);
    psx::SetProjectionHooks({});
    psx::SetPrecision(false);
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    platform::gfx::SetInternalResolution(1U);
}

void TestPreProjectionPerspectiveMidpoint()
{
    constexpr int kPageHeight = 240;
    constexpr int kScale = 4;
    BeginCanvas(static_cast<unsigned>(kScale));
    psx::SetPrecision(true);
    psx::SetProjectionHooks({nullptr, &LookupRotationEntry});
    psx::SetPrimitiveOwner(&RotationModelOwner);
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    s_rot_entries.clear();
    BeginMotionPage(0, kPageHeight, false);
    EmitDepthQuad(10U, 20.0F, 0.0F, 200.0F, 10.0F, 255U, 80U, 0U);
    BeginMotionPage(kPageHeight, kPageHeight, true);
    EmitDepthQuad(10U, 20.0F, 0.0F, 600.0F, 10.0F, 255U, 80U, 0U);
    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    const auto mid = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_preproj_persp_mid", w, h, mid);
    CHECK((w == 320 * kScale && h == kPageHeight * kScale && !mid.empty()));
    if (w == 320 * kScale && h == kPageHeight * kScale && !mid.empty())
    {
        // True 3D midpoint Z=400 -> [166.25, 178.75]; naive 2D midpoint overhangs to x=185.0.
        CHECK(mid[GridIdx((172 * kScale) + 2, (120 * kScale) + 2, w) * 3U] == 255U);
        CHECK(mid[GridIdx((182 * kScale) + 2, (120 * kScale) + 2, w) * 3U] == 0U);
    }
    s_rot_entries.clear();
    psx::SetPrimitiveOwner(nullptr);
    psx::SetProjectionHooks({});
    psx::SetPrecision(false);
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    platform::gfx::SetInternalResolution(1U);
}

void TestDiscontinuityEpochSuppressesCutBlend()
{
    constexpr int kPageHeight = 240;
    constexpr int kScale = 4;
    const auto cam_a = MakeTestFieldCamera(0, 1U);
    const auto cam_b = MakeTestFieldCamera(0, 2U);
    BeginCanvas(static_cast<unsigned>(kScale));
    psx::SetPrecision(true);
    psx::SetProjectionHooks({nullptr, &LookupRotationEntry});
    psx::SetPrimitiveOwner(&RotationModelOwner);
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    s_rot_entries.clear();
    BeginMotionCameraPage(0, kPageHeight, false, cam_a);
    EmitCameraWorldQuad(1U, -200.0F, 0.0F, -2000.0F, 40.0F, cam_a, 255U, 0U, 0U);
    BeginMotionCameraPage(kPageHeight, kPageHeight, true, cam_b);
    EmitCameraWorldQuad(1U, 200.0F, 0.0F, -2000.0F, 40.0F, cam_b, 0U, 0U, 255U);
    // Flip to the committed post-cut page: epoch 1 -> 2 must suppress cross-cut blending.
    DISPENV post_cut{};
    SetDefDispEnv(&post_cut, 0, kPageHeight, 320, kPageHeight);
    PutDispEnv(&post_cut);
    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    const auto cut = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_epoch_hard_cut", w, h, cut);
    CHECK((w == 320 * kScale && h == kPageHeight * kScale && !cut.empty()));
    if (w == 320 * kScale && h == kPageHeight * kScale && !cut.empty())
    {
        // At cut boundary (epoch 1 -> 2), red frame-0 quad must NOT leak and midpoint x=160 stays
        // empty.
        CHECK(cut[GridIdx((160 * kScale) + 2, (120 * kScale) + 2, w) * 3U] == 0U);
        CHECK(cut[GridIdx((79 * kScale) + 2, (120 * kScale) + 2, w) * 3U] == 0U);
        CHECK(cut[(GridIdx((240 * kScale) + 2, (120 * kScale) + 2, w) * 3U) + 2U] == 255U);
    }
    s_rot_entries.clear();
    psx::SetPrimitiveOwner(nullptr);
    psx::SetProjectionHooks({});
    psx::SetPrecision(false);
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    platform::gfx::SetInternalResolution(1U);
}

const void* s_test_world_end = nullptr;

const void* TestOverlayWorldEnd(const void* /*root*/, FieldEnvironment* /*env*/)
{
    return s_test_world_end;
}

void TestOverlayHUDStaysCrispDuringMotion()
{
    constexpr int kPageHeight = 240;
    constexpr int kScale = 4;
    BeginCanvas(static_cast<unsigned>(kScale));
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Fluid));
    psx::SetOrderingTableWorldEnd(&TestOverlayWorldEnd);

    const auto emit_frame = [&](int page, bool scrolling, int field_x)
    {
        static OT_TYPE s_ot[2]{};
        ClearOTagR(s_ot, 2);
        auto* field = AllocPrim<POLY_F4>();
        SetPolyF4(field);
        setRGB0(field, 255U, 0U, 0U);
        setXY4(field, field_x, 40, field_x + 24, 40, field_x, 64, field_x + 24, 64);
        AddPrim(&s_ot[0], field);
        auto* hud = AllocPrim<POLY_F4>();
        SetPolyF4(hud);
        setRGB0(hud, 0U, 255U, 255U);
        setXY4(hud, 200, 180, 224, 180, 200, 204, 224, 204);
        AddPrim(&s_ot[1], hud);
        s_test_world_end = &s_ot[1];
        BeginMotionPage(page, kPageHeight, scrolling);
        DrawOTag(&s_ot[1]);
    };
    emit_frame(0, false, 20);
    emit_frame(kPageHeight, true, 32);
    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    const auto q25 = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_hud_crisp_q25", w, h, q25);
    CHECK((w == 320 * kScale && h == kPageHeight * kScale && !q25.empty()));
    if (w == 320 * kScale && h == kPageHeight * kScale && !q25.empty())
    {
        // HUD quad stays locked at [200, 224) across every fractional alpha.
        CHECK(q25[(GridIdx((202 * kScale) + 2, (190 * kScale) + 2, w) * 3U) + 1U] == 255U);
        CHECK(q25[(GridIdx((222 * kScale) + 2, (190 * kScale) + 2, w) * 3U) + 2U] == 255U);
    }
    s_test_world_end = nullptr;
    psx::SetOrderingTableWorldEnd(nullptr);
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    platform::gfx::SetInternalResolution(1U);
}

void EmitSolidTile(int x, int y, int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    auto* t = AllocPrim<TILE>();
    SetTile(t);
    t->x0 = static_cast<std::int16_t>(x);
    t->y0 = static_cast<std::int16_t>(y);
    t->w = static_cast<std::int16_t>(w);
    t->h = static_cast<std::int16_t>(h);
    t->r0 = r;
    t->g0 = g;
    t->b0 = b;
    SubmitPrim(t);
}

void CheckWidescreenUltraWings(int height, int max_extra, int presented_w)
{
    int cw = 0;
    int ch = 0;
    constexpr int kExtra32x9 = 267;
    platform::gfx::KeepWidescreenOverscan(false);
    platform::gfx::SetWidescreenExtraCols(kExtra32x9);
    CHECK(psx::WidescreenHostExtraCols() == kExtra32x9 + psx::kWidescreenRenderGuardCols);
    constexpr int kW32x9 = 320 + (2 * kExtra32x9);
    EmitSolidTile(-kExtra32x9, 0, kW32x9, height, 0U, 180U, 220U);
    DrawSync(0);
    const auto wide_32x9 = CaptureFrameVec(cw, ch);
    CHECK((cw == kW32x9 && ch == height && !wide_32x9.empty()));
    if (cw == kW32x9 && ch == height && !wide_32x9.empty())
    {
        const auto left_px = SampleRgbPixel(wide_32x9, cw, 0, 120);
        const auto right_px = SampleRgbPixel(wide_32x9, cw, cw - 1, 120);
        CHECK((left_px[1] > 140U && left_px[2] > 180U && left_px[0] < 32U));
        CHECK((right_px[1] > 140U && right_px[2] > 180U && right_px[0] < 32U));
    }

    constexpr int kMaxRenderW = 320 + (2 * psx::kMaxWidescreenRenderExtraCols);
    platform::gfx::SetWidescreenExtraCols(max_extra);
    EmitSolidTile(-psx::kMaxWidescreenRenderExtraCols, 0, kMaxRenderW, height, 30U, 200U, 90U);
    DrawSync(0);
    const auto full_max = CaptureFrameVec(cw, ch);
    CHECK((cw == presented_w && ch == height && !full_max.empty()));
    if (cw == presented_w && ch == height && !full_max.empty())
    {
        const auto l = SampleRgbPixel(full_max, cw, 0, 120);
        const auto r = SampleRgbPixel(full_max, cw, cw - 1, 120);
        CHECK((l[1] > 160U && r[1] > 160U));
    }
}

void CheckWidescreenOverscanEdges(int height, int max_extra, int presented_w)
{
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, height);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, height);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    SetDispMask(1);

    EmitSolidTile(-max_extra, 0, presented_w, height, 0U, 240U, 0U);
    EmitSolidTile(-max_extra - 8, 0, 8, height, 240U, 0U, 0U);
    DrawSync(0);
    int cw = 0;
    int ch = 0;
    const auto cropped = CaptureFrameVec(cw, ch);
    CHECK((cw == presented_w && ch == height && !cropped.empty()));
    if (cw == presented_w && ch == height && !cropped.empty())
    {
        const auto edge = SampleRgbPixel(cropped, cw, 0, 120);
        const auto right_edge = SampleRgbPixel(cropped, cw, cw - 1, 120);
        CHECK((edge[1] > 200U && edge[0] < 32U && edge[2] < 32U));
        CHECK((right_edge[1] > 200U && right_edge[0] < 32U && right_edge[2] < 32U));
    }
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    platform::gfx::SetScreenShakeOffset(2.0F, 0.0F);
    const auto shaken = CapturePresentVec(presented_w, height);
    CHECK(!shaken.empty());
    if (!shaken.empty())
    {
        const auto left_guard = SampleRgbPixel(shaken, presented_w, 0, 120);
        const auto interior = SampleRgbPixel(shaken, presented_w, 10, 120);
        CHECK((left_guard[0] > 200U && left_guard[1] < 32U && left_guard[2] < 32U));
        CHECK((interior[1] > 200U && interior[0] < 32U && interior[2] < 32U));
    }
}

void TestWidescreenRenderGuardAndOverscanShake()
{
    constexpr int kMaxExtra = psx::kMaxWidescreenExtraCols;
    constexpr int kPresentedW = 320 + (2 * kMaxExtra);
    constexpr int kHeight = 240;
    BeginCanvas(1U);
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(kMaxExtra);
    CHECK(psx::kWidescreenRenderGuardCols == 48);
    CHECK(psx::WidescreenHostExtraCols() == psx::kMaxWidescreenRenderExtraCols);
    CHECK(psx::kMaxWidescreenRenderExtraCols == psx::kMaxWidescreenExtraCols + 48);
    CheckWidescreenOverscanEdges(kHeight, kMaxExtra, kPresentedW);
    CheckWidescreenUltraWings(kHeight, kMaxExtra, kPresentedW);
    platform::gfx::SetScreenShakeOffset(0.0F, 0.0F);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
}

void TestFieldMotionBlackFrameGuards()
{
    constexpr int kPageHeight = 240;
    const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const auto seed_page0 = [&]()
    {
        BeginCanvas(1U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    };

    // 1. BeginFieldPage without any DrawFieldMidpoint call must leave CanPresentFieldMotion false.
    seed_page0();
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Standard));
    BeginMotionPage(0, kPageHeight, false);
    EmitFt4(20, 40, 36, 40, 20, 56, 36, 56, 0, 0, 16, 16, tpage);
    BeginMotionPage(kPageHeight, kPageHeight, true);
    {
        auto& gpu = platform::gfx::detail::ActiveGPU();
        auto& motion = gpu.motion_state.motion;
        CHECK(motion.rendering);
        CHECK(!motion.target_is_midpoint);
        CHECK(motion.rendered_alpha < 0.0F);
        motion.tracked = 1U;
        motion.matched = 1U;
        motion.moved = 1U;
        motion.previous.remaining = 0U;
        ConsumeOneVBlank();
        ConsumeOneVBlank();
        float alpha = 0.0F;
        CHECK(!platform::gfx::detail::CanPresentFieldMotion(gpu, alpha));
    }
    platform::gfx::SetMotionInterpolationMode(0);

    // 2. RecordFractionalBatch vertex/delta mismatch invalidates fractional.valid and aborts
    // motion.
    seed_page0();
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    BeginMotionPage(0, kPageHeight, false);
    EmitFt4(20, 40, 36, 40, 20, 56, 36, 56, 0, 0, 16, 16, tpage);
    BeginMotionPage(kPageHeight, kPageHeight, true);
    {
        auto& gpu = platform::gfx::detail::ActiveGPU();
        auto& motion = gpu.motion_state.motion;
        CHECK(motion.rendering);
        CHECK(motion.fractional.valid);
        const std::size_t saved_vcount = gpu.batch.vertex_count;
        gpu.batch.vertex_count = 4U;
        motion.batch_deltas.assign(2U, {});
        platform::gfx::detail::DrawFieldMidpoint(nullptr, false, false);
        gpu.batch.vertex_count = saved_vcount;
        motion.batch_deltas.clear();
        CHECK(!motion.fractional.valid);
        CHECK(!motion.rendering);
        CHECK(motion.rendered_alpha < 0.0F);
        CHECK(!motion.target_is_midpoint);
        ConsumeOneVBlank();
        ConsumeOneVBlank();
        float alpha = 0.0F;
        CHECK(!platform::gfx::detail::CanPresentFieldMotion(gpu, alpha));
    }
    platform::gfx::SetMotionInterpolationMode(0);

    // 3a. PrepareFractionalMotionForPresent with empty frac.batches falls back cleanly.
    seed_page0();
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    BeginMotionPage(0, kPageHeight, false);
    EmitFt4(20, 40, 36, 40, 20, 56, 36, 56, 0, 0, 16, 16, tpage);
    BeginMotionPage(kPageHeight, kPageHeight, true);
    {
        auto& gpu = platform::gfx::detail::ActiveGPU();
        auto& motion = gpu.motion_state.motion;
        motion.tracked = 1U;
        motion.matched = 1U;
        motion.moved = 1U;
        motion.previous.remaining = 0U;
        motion.fractional.batches.clear();
        ConsumeOneVBlank();
        ConsumeOneVBlank();
        float alpha = 0.0F;
        CHECK(platform::gfx::detail::CanPresentFieldMotion(gpu, alpha));
        platform::gfx::detail::PrepareFractionalMotionForPresent(nullptr);
        CHECK(!motion.fractional.valid);
        CHECK(!motion.rendering);
        CHECK(motion.rendered_alpha < 0.0F);
        CHECK(!platform::gfx::detail::CanPresentFieldMotion(gpu, alpha));
    }

    // 3b. PrepareFractionalMotionForPresent with failed replay falls back cleanly.
    seed_page0();
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    BeginMotionPage(0, kPageHeight, false);
    EmitFt4(20, 40, 36, 40, 20, 56, 36, 56, 0, 0, 16, 16, tpage);
    BeginMotionPage(kPageHeight, kPageHeight, true);
    {
        auto& gpu = platform::gfx::detail::ActiveGPU();
        auto& motion = gpu.motion_state.motion;
        motion.tracked = 1U;
        motion.matched = 1U;
        motion.moved = 1U;
        motion.previous.remaining = 0U;
        motion.fractional.vertices.assign(1U, {});
        motion.fractional.deltas.assign(1U, {});
        motion.fractional.indices.assign(3U, 0U);
        motion.fractional.batches.assign(1U, platform::gfx::detail::FieldMotion::MotionBatch{
                                                 .vertex_count = 4U, .index_count = 3U});
        ConsumeOneVBlank();
        ConsumeOneVBlank();
        float alpha = 0.0F;
        CHECK(platform::gfx::detail::CanPresentFieldMotion(gpu, alpha));
        auto* cmd = platform::gfx::detail::AcquireCmd();
        CHECK(cmd != nullptr);
        if (cmd != nullptr)
        {
            platform::gfx::detail::PrepareFractionalMotionForPresent(cmd);
            platform::gfx::detail::SubmitCmd();
        }
        CHECK(!motion.fractional.valid);
        CHECK(!motion.rendering);
        CHECK(motion.rendered_alpha < 0.0F);
        CHECK(!platform::gfx::detail::CanPresentFieldMotion(gpu, alpha));
    }
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
}

void TestFastRunTerrainStitching()
{
    using platform::gfx::detail::FieldMotion;
    using platform::gfx::detail::GPUVertex;
    using platform::gfx::detail::kOpaqueAlpha;
    using platform::gfx::detail::kTpagePolygonBit;
    using platform::gfx::detail::TrackFieldVertices;

    BeginCanvas(1U);
    auto& gpu = platform::gfx::detail::ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    const auto saved_scissor = gpu.batch.scissor;
    const int saved_off_x = gpu.draw_offset_x;
    const int saved_off_y = gpu.draw_offset_y;
    const std::size_t saved_vcount = gpu.batch.vertex_count;

    gpu.batch.scissor = {0, 0, 320, 240};
    gpu.draw_offset_x = 0;
    gpu.draw_offset_y = 0;
    motion.page = 0;
    motion.scale = 2U;
    motion.in_overlay_layer = false;

    constexpr float kFocal = 256.0F;
    constexpr float kCx = 160.0F;
    constexpr float kCy = 120.0F;
    constexpr int kFastRunCamShiftX = -620; // view dx = -310 -> ~36 px fg, ~22 px mid-ground
    const psx::FieldCameraSnapshot prev_cam{
        .x = 0, .focal = kFocal, .cx = kCx, .cy = kCy, .epoch = 11U, .valid = true};
    psx::FieldCameraSnapshot cur_cam = prev_cam;
    cur_cam.x = kFastRunCamShiftX;

    const std::uint16_t tex_tpage = kTpagePolygonBit | 2U;
    auto make_tile = [&](float wx0, float wx1, float wy0, float wy1, float wz,
                         const psx::FieldCameraSnapshot& cam,
                         std::array<FieldMotion::PreProjVertex, 4>& out_pre)
    {
        const float tx =
            static_cast<float>(static_cast<std::int16_t>(static_cast<std::uint32_t>(cam.x) >> 1U));
        const std::array<std::pair<float, float>, 4> corners = {
            {{wx0, wy0}, {wx1, wy0}, {wx0, wy1}, {wx1, wy1}}};
        const std::array<std::pair<std::int16_t, std::int16_t>, 4> uvs = {
            {{0, 0}, {16, 0}, {0, 16}, {16, 16}}};
        std::array<GPUVertex, 4> q{};
        for (std::size_t i = 0; i < 4U; ++i)
        {
            const float vx = corners[i].first + tx;
            const float vy = corners[i].second;
            const float vz = wz;
            const float sx = kCx + (vx * kFocal / vz);
            const float sy = kCy + (vy * kFocal / vz);
            q[i] = {.x = static_cast<std::int16_t>(std::lround(sx)),
                    .y = static_cast<std::int16_t>(std::lround(sy)),
                    .u = uvs[i].first,
                    .v = uvs[i].second,
                    .clut = 1U,
                    .tpage = tex_tpage,
                    .a = kOpaqueAlpha,
                    .projected = {sx, sy, vz}};
            out_pre[i] = {vx, vy, vz, kFocal, kCx, kCy, true};
        }
        return q;
    };

    // Repeating 16px/32px terrain grid: 4 foreground tiles (z=2200, ~36 px/frame) +
    // 4 mid-ground tiles (z=3600, ~22 px/frame), all sharing identical UVs/tpage/clut.
    constexpr std::array<float, 2> kDepths = {2200.0F, 3600.0F};
    constexpr float kTileW = 140.0F;
    constexpr float kTileH = 140.0F;

    motion.prev_camera = prev_cam;
    motion.cur_camera = prev_cam;
    motion.previous.Begin();
    motion.current.Begin();
    motion.rendering = false;
    motion.vertices.clear();
    motion.owner = {};
    motion.sources = {};
    for (float wz : kDepths)
    {
        for (int col = 0; col < 4; ++col)
        {
            std::array<FieldMotion::PreProjVertex, 4> pre{};
            const float wx0 = -280.0F + (static_cast<float>(col) * kTileW);
            const auto q = make_tile(wx0, wx0 + kTileW, -70.0F, -70.0F + kTileH, wz, prev_cam, pre);
            motion.pending_preproj = pre;
            TrackFieldVertices(q.data(), q.size(), true);
        }
    }

    // Frame 1 at 300% fast-run camera translation: all 8 repeating tiles must match 100%,
    // and a 9th newly entering edge tile must reproject cleanly via cam.interp.
    motion.previous = std::move(motion.current);
    motion.current.Begin();
    motion.prev_camera = prev_cam;
    motion.cur_camera = cur_cam;
    motion.rendering = true;
    motion.tracked = 0U;
    motion.matched = 0U;
    motion.moved = 0U;
    motion.vertices.clear();
    gpu.batch.vertex_count = 0U;

    for (float wz : kDepths)
    {
        for (int col = 0; col < 4; ++col)
        {
            std::array<FieldMotion::PreProjVertex, 4> pre{};
            const float wx0 = -280.0F + (static_cast<float>(col) * kTileW);
            const auto q = make_tile(wx0, wx0 + kTileW, -70.0F, -70.0F + kTileH, wz, cur_cam, pre);
            motion.pending_preproj = pre;
            TrackFieldVertices(q.data(), q.size(), true);
            gpu.batch.vertex_count += q.size();
        }
    }
    CHECK(motion.tracked == 8U);
    CHECK(motion.matched == 8U);
    CHECK(motion.moved == 8U);

    // Adjacent foreground tiles (col 0 right edge vs col 1 left edge) must stitch seamlessly.
    CHECK(std::abs(motion.vertices[1].x - motion.vertices[4].x) <= 1);
    CHECK(std::abs(motion.vertices[3].x - motion.vertices[6].x) <= 1);

    // Newly entering foreground edge tile (col 4) reprojects identically via cam.interp.
    std::array<FieldMotion::PreProjVertex, 4> edge_pre{};
    const auto edge_q =
        make_tile(280.0F, 280.0F + kTileW, -70.0F, -70.0F + kTileH, kDepths[0], cur_cam, edge_pre);
    motion.pending_preproj = edge_pre;
    TrackFieldVertices(edge_q.data(), edge_q.size(), true);
    const float expected_mid_x = kCx + ((280.0F - 155.0F) * kFocal / kDepths[0]);
    CHECK(std::fabs(motion.vertices[32].projected.x - (expected_mid_x * 2.0F)) < 1.0F);

    motion.pending_preproj = {};
    motion.rendering = false;
    motion.vertices.clear();
    gpu.batch.vertex_count = saved_vcount;
    gpu.batch.scissor = saved_scissor;
    gpu.draw_offset_x = saved_off_x;
    gpu.draw_offset_y = saved_off_y;
}

void TestFieldMotionAndResNoOp()
{
    TestFieldMotion();
    TestFieldMotionBlackFrameGuards();
    TestFastRunTerrainStitching();
    TestFractionalMotionModes();
    TestMotionDirectionReversal();
    TestFixed60HzCadenceLocksAlpha();
    TestSubpixelOrthographicUvMatchesInteger();
    TestPgxpMemoryCaptureAndClamping();
    TestWideBypassClipSemiTransMargins();
    TestNamedModelCullShiftNoWarp();
    TestFluidCameraRotationBackfill();
    TestPreProjectionPerspectiveMidpoint();
    TestDiscontinuityEpochSuppressesCutBlend();
    TestOverlayHUDStaysCrispDuringMotion();
    TestWidescreenRenderGuardAndOverscanShake();
    TestInternalResNoOpDoesNotRebuild();
}

void TestPresentationPipeline()
{
    TestFieldMotionAndResNoOp();
    TestDiagonalFieldMotion();
    TestRepeatedTerrainMotion();
    TestNamedTerrainMotion();
    TestTurningSurfaceMotion();
    TestAnchoredSpriteMotion();
    TestFieldMotionFallbacks();
    TestPresentAspectModes();
    TestTextureFilterSelectors();
    TestSubpixelSlope();
    TestLayeredSlope();
    TestWallTileSeamSampling();
    TestOutputFilterSelectors();
    TestPostFilterChainAndLazyMemory();
    TestWidescreenViewportGeometry();
    TestAndroidRenderCompat();
    TestLeavingWideSceneAllocatesScaledTarget();
    TestWidescreenWideTargetAndSnapshot();
    TestWidescreenClippedLayerFullViewportPrimitives();
    TestWidescreenOutputFilters();
    TestTexUpscaleAlgorithm();
    TestTextureScalingCacheAndInvariance();
    TestShadowHashInvalidation();
    TestExtendedOutputAndPostMethods();
    TestSceneLighting();
    TestSelectiveGlow();
    TestGlowPalette();
    TestTextureBrightmap();
    TestAaAndCanonicalVRAMInvariance();
    TestSpriteMsaaNoEdgeBoxArtifact();
    TestMsaaAdjacentAdditiveQuadsNoDoubleBlendSeam();
    TestSpriteAtlasIsolation();
    TestTexUpscaleTransparentAndEdgeRules();
    TestForcedDitherSkipsRects();
    TestWidescreenDitherPhaseMatches4x3();
    TestDebandReducesDitherVariance();
    TestFaithfulMatchesOff();
    TestScaledDeband(platform::gfx::AntiAliasMode::Off);
    TestScaledDeband(platform::gfx::AntiAliasMode::Ssaa2x);
    TestTexturedGouraudPrecision();
    TestSmaaTargetReuse();
    TestWidescreenReleases43Targets();
    TestPausedWidescreenAndScale();
    TestPausedWidescreenRetainsGeometry();
    TestPausedWidescreenRescalesGeometry();
    TestWidescreenHoldsWhileGuestIdle();
    TestPausedResolutionRedrawsLastFrames();
    TestPausedItemIcon();
    TestMmpxScratchMatchesOwned();
}

void EmitHwBlendStack(OT_TYPE& ot, RefGPU& ref, std::uint16_t tpage, int x0, std::uint8_t r,
                      std::uint8_t g, std::uint8_t b, int abr)
{
    ref.abr = abr;
    ref.dither = false;
    for (int i = 0; i < 15; ++i)
    {
        auto* q = AllocPrim<POLY_F4>();
        SetPolyF4(q);
        SetSemiTrans(q, 1);
        setRGB0(q, r, g, b);
        setXY4(q, x0, 4, x0 + 16, 4, x0, 20, x0 + 16, 20);
        AddPrim(&ot, q);
        auto* dm = AllocPrim<DR_MODE>();
        SetDrawMode(dm, 0, 0, tpage, nullptr);
        AddPrim(&ot, dm);
        const RefVertex v0{.x = x0, .y = 4, .r = r, .g = g, .b = b};
        const RefVertex v1{.x = x0 + 16, .y = 4, .r = r, .g = g, .b = b};
        const RefVertex v2{.x = x0, .y = 20, .r = r, .g = g, .b = b};
        const RefVertex v3{.x = x0 + 16, .y = 20, .r = r, .g = g, .b = b};
        ref.DrawTri(v0, v1, v2, false, true, true, false);
        ref.DrawTri(v1, v3, v2, false, true, true, false);
    }
}

void TestHwBlendChainedExactnessForMode(std::uint32_t scale, platform::gfx::AntiAliasMode aa)
{
    platform::gfx::SetAntiAliasMode(static_cast<int>(aa));
    BeginCanvas(scale);
    RefGPU ref(static_cast<int>(scale));

    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, kRuleCanvas, 0U, 248U, 0U);

    // 15 stacked ABR 1/2/3 quads exercise the K=8 5-bit snap path with 0 drift and 0 hazards.
    OT_TYPE ot = 0U;
    ClearOTagR(&ot, 1);
    EmitHwBlendStack(ot, ref, GetTPage(2, 1, kTexPageX, kTexPageY), 4, 16U, 0U, 16U, 1);
    EmitHwBlendStack(ot, ref, GetTPage(2, 2, kTexPageX, kTexPageY), 24, 0U, 16U, 0U, 2);
    EmitHwBlendStack(ot, ref, GetTPage(2, 3, kTexPageX, kTexPageY), 44, 64U, 0U, 0U, 3);
    DrawOTag(&ot);
    DrawSync(0);
    platform::gfx::PresentDisplay(true);

    const platform::gfx::VideoStats stats = platform::gfx::GetVideoStats();
    CHECK(stats.gpu_hazard_flushes == 0U);
    if (scale == 1U)
    {
        CHECK(CompareVRAM1x(ref).count == 0);
    }
    CHECK(CompareCapturedNx(ref).count == 0);
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
}

void TestFoldedTexturedQuad()
{
    constexpr auto kBlended = Rgb5551(8, 12, 16, true);
    constexpr auto kOpaque = Rgb5551(3, 5, 7);
    constexpr std::array kExpected = {Rgb5551(10, 16, 22, true), Rgb5551(20, 31, 31, true),
                                      Rgb5551(4, 8, 12, true), Rgb5551(14, 23, 31, true)};
    constexpr std::uint16_t kTransparent = 0;
    constexpr std::array kPairs{std::pair{kBlended, kBlended}, std::pair{kOpaque, kBlended},
                                std::pair{kBlended, kOpaque}, std::pair{kBlended, kTransparent}};
    RefGPU ref(1);
    for (const auto& [first, last] : kPairs)
    {
        BeginCanvas(1U);
        std::ranges::fill(ref.tex, first);
        for (int y = 8; y <= 16; ++y)
        {
            std::fill_n(&ref.tex[GridIdx(8, y, kTexPageSize)], 9, last);
        }
        UploadTexPage16(ref.tex);
        for (std::size_t abr = 0; abr < kExpected.size(); ++abr)
        {
            const auto render = [&](bool check_mask)
            {
                SyncMaskBits(ref, false, false);
                EmitTile(0, 0, 40, 40, 96, 160, 224);
                SyncMaskBits(ref, false, check_mask);
                const auto page = GetTPage(2, static_cast<int>(abr), kTexPageX, kTexPageY);
                EmitFt4(8, 8, 32, 8, 8, 32, 12, 12, 0, 0, 16, 16, page, 0, true);
                return ReadVRAM(0, 0, 40, 40);
            };
            const auto actual = render(false);
            CHECK(actual == render(true));
            const auto expected = last == kOpaque ? kOpaque : kExpected[abr];
            CHECK(actual[GridIdx(14, 14, 40)] == expected);
        }
    }
    SyncMaskBits(ref, false, false);
}

void TestHwBlendTexturedMixedStp()
{
    BeginCanvas(4U);
    RefGPU ref(4);
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, kRuleCanvas, 64U, 64U, 64U);
    UploadSemiBandTexture(ref);

    // Textured semi-trans ABR 1 and ABR 3 with mixed transparent (0), opaque (STP=0),
    // and blended (STP=1) texels must match reference bit-for-bit via HwAddTex.
    for (int abr : {1, 3})
    {
        SyncDrawMode(ref, 2, abr, false, false, false);
        const int y0 = abr == 1 ? 8 : 28;
        const std::uint16_t tp = GetTPage(2, abr, kTexPageX, kTexPageY);
        for (int i = 0; i < 10; ++i)
        {
            const std::array<RefVertex, 4> q = {{
                {.x = 8, .y = y0, .u = 0, .v = 0, .r = 128U, .g = 128U, .b = 128U},
                {.x = 24, .y = y0, .u = 16, .v = 0, .r = 128U, .g = 128U, .b = 128U},
                {.x = 8, .y = y0 + 12, .u = 0, .v = 12, .r = 128U, .g = 128U, .b = 128U},
                {.x = 24, .y = y0 + 12, .u = 16, .v = 12, .r = 128U, .g = 128U, .b = 128U},
            }};
            EmitAndRefPolyFt4(ref, q, tp, 0U, false, true);
        }
    }
    const DiffSummary dn = CompareCapturedNx(ref);
    CHECK(dn.count == 0);
}

namespace
{

void UploadStpParityTestTexture()
{
    constexpr int kSize = 16;
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kSize) * kSize, 0U);
    for (int y = 0; y < kSize; ++y)
    {
        for (int x = 0; x < kSize; ++x)
        {
            std::uint16_t px = 0U;
            if (x < 4)
            {
                px = Rgb5551(28U, 4U, 4U, false);
            }
            else if (x < 8)
            {
                px = kStpBit;
            }
            else if (x < 12)
            {
                px = Rgb5551(4U, 28U, 4U, true);
            }
            tex[GridIdx(x, y, kSize)] = px;
        }
    }
    RECT rect{kTexPageX, kTexPageY, kSize, kSize};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(tex.data()));
    DrawSync(0);
}

void CheckStpBoundaryTransition(const std::vector<std::uint8_t>& rgb, int cw, int mid_x, int py)
{
    int red_count = 0;
    int bg_count = 0;
    for (int x = mid_x - 6; x <= mid_x + 6; ++x)
    {
        const std::size_t off = GridIdx(x, py, cw) * 3U;
        const int r = rgb[off];
        const int g = rgb[off + 1U];
        const int b = rgb[off + 2U];
        const bool is_red = r >= 180 && g <= 64 && b <= 64;
        const bool is_bg =
            std::abs(r - 128) <= 16 && std::abs(g - 128) <= 16 && std::abs(b - 128) <= 16;
        CHECK((is_red || is_bg));
        red_count += is_red ? 1 : 0;
        bg_count += is_bg ? 1 : 0;
    }
    CHECK((red_count > 0 && bg_count > 0));
}

void CheckStpParityBands(const std::vector<std::uint8_t>& rgb, int cw, int ch, int abr, int quad_y0,
                         int quad_w, int quad_h)
{
    constexpr int kScale = 4;
    const int min_w = (4 * kScale) + quad_w;
    const int min_h = quad_y0 + quad_h;
    CHECK((!rgb.empty() && cw >= min_w && ch >= min_h));
    if (rgb.empty() || cw < min_w || ch < min_h)
    {
        return;
    }
    const auto px_at = [&](int x, int y)
    {
        const std::size_t off = GridIdx(x, y, cw) * 3U;
        return std::array<int, 3>{rgb[off], rgb[off + 1U], rgb[off + 2U]};
    };
    const int py = quad_y0 + (quad_h / 2);
    const auto p_red = px_at((4 * kScale) + (quad_w / 8), py);
    const auto p_blk = px_at((4 * kScale) + ((quad_w * 3) / 8), py);
    const auto p_grn = px_at((4 * kScale) + ((quad_w * 5) / 8), py);
    const auto p_trn = px_at((4 * kScale) + ((quad_w * 7) / 8), py);
    CHECK((p_red[0] >= 180 && p_red[1] <= 64 && p_red[2] <= 64));
    CheckStpBoundaryTransition(rgb, cw, (4 * kScale) + (quad_w / 4), py);
    CHECK((std::abs(p_blk[0] - 128) <= 16 && std::abs(p_blk[1] - 128) <= 16 &&
           std::abs(p_blk[2] - 128) <= 16));
    CHECK((std::abs(p_trn[0] - 128) <= 16 && std::abs(p_trn[1] - 128) <= 16 &&
           std::abs(p_trn[2] - 128) <= 16));
    if (abr == 1)
    {
        CHECK((p_grn[1] >= 200 && p_grn[0] >= 100));
    }
    else
    {
        CHECK((p_grn[1] <= 48 && p_grn[0] >= 90 && p_grn[2] >= 90));
    }
}

void RunStpParityCase(platform::gfx::TexturePolicy policy, platform::gfx::TextureFilter filter,
                      int tex_scale)
{
    constexpr int kScale = 4;
    constexpr int kQuadW = 32;
    constexpr int kQuadH = 16;
    BeginCanvas(static_cast<unsigned>(kScale));
    UploadStpParityTestTexture();
    platform::gfx::SetTexturePolicy(static_cast<int>(policy));
    platform::gfx::SetTextureFilter(static_cast<int>(filter));
    platform::gfx::SetTextureScale(tex_scale);
    platform::gfx::SetTextureScaleAlgo(static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx));

    EmitTile(0, 0, kRuleCanvas, kRuleCanvas, 128U, 128U, 128U);
    for (int abr : {1, 2})
    {
        const int y0 = abr == 1 ? 8 : 32;
        auto* q = AllocPrim<POLY_FT4>();
        SetPolyFT4(q);
        SetSemiTrans(q, 1);
        SetShadeTex(q, 1);
        q->tpage = GetTPage(2, abr, kTexPageX, kTexPageY);
        q->x0 = q->x2 = 4;
        q->x1 = q->x3 = static_cast<std::int16_t>(4 + kQuadW);
        q->y0 = q->y1 = static_cast<std::int16_t>(y0);
        q->y2 = q->y3 = static_cast<std::int16_t>(y0 + kQuadH);
        q->u0 = q->u2 = 0U;
        q->u1 = q->u3 = 16U;
        q->v0 = q->v1 = 0U;
        q->v2 = q->v3 = 16U;
        SubmitPrim(q);
    }
    DrawSync(0);
    int cw = 0;
    int ch = 0;
    const auto rgb = CaptureFrameVec(cw, ch);
    CheckStpParityBands(rgb, cw, ch, 1, 8 * kScale, kQuadW * kScale, kQuadH * kScale);
    CheckStpParityBands(rgb, cw, ch, 2, 32 * kScale, kQuadW * kScale, kQuadH * kScale);
}

} // namespace

void TestSemiTransStpParityFiltering()
{
    RunStpParityCase(platform::gfx::TexturePolicy::Smart, platform::gfx::TextureFilter::Bilinear,
                     0);
    RunStpParityCase(platform::gfx::TexturePolicy::All, platform::gfx::TextureFilter::Bilinear, 0);
    RunStpParityCase(platform::gfx::TexturePolicy::All, platform::gfx::TextureFilter::PixelArtAA,
                     0);
    RunStpParityCase(platform::gfx::TexturePolicy::All, platform::gfx::TextureFilter::Bilinear, 2);
    RunStpParityCase(platform::gfx::TexturePolicy::Smart, platform::gfx::TextureFilter::Bilinear,
                     2);
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureFilter(0);
    platform::gfx::SetTexturePolicy(0);
}

void UploadDisjointPalettes()
{
    // Offscreen CLUT upload must not clobber MSAA display target or force broken seed.
    std::array<std::uint16_t, 16> clut{};
    clut.fill(Rgb5551(31U, 0U, 31U, true));
    RECT clut_rect{0, 480, 16, 1};
    LoadImage(&clut_rect, reinterpret_cast<std::uint32_t*>(clut.data()));

    // The uploads miss the display but their bounding box includes the pending MSAA tile.
    RECT second_clut{768, 0, 16, 1};
    LoadImage(&second_clut, reinterpret_cast<std::uint32_t*>(clut.data()));
}

void TestGouraudLineAndDeferredMsaa()
{
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Msaa4x));
    BeginCanvas(4U);
    RefGPU ref(4);
    SyncDrawMode(ref, 2, 1, false, false, false);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, kRuleCanvas, 16U, 16U, 32U);

    UploadDisjointPalettes();

    // Draw semi-transparent Gouraud line (diagonal + horizontal) and verify non-black blended
    // pixels.
    auto* lg = AllocPrim<LINE_G4>();
    SetLineG4(lg);
    SetSemiTrans(lg, 1);
    setRGB0(lg, 48U, 48U, 48U);
    setRGB1(lg, 8U, 8U, 8U);
    setRGB2(lg, 48U, 48U, 48U);
    setRGB3(lg, 8U, 8U, 8U);
    setXY4(lg, 8, 8, 40, 24, 56, 24, 56, 48);
    SubmitPrim(lg);
    platform::gfx::PresentDisplay(true);

    const auto vram = ReadVRAM(0, 0, kRuleCanvas, kRuleCanvas);
    // Start pixel (8,8): base (2,2,4) + (6,6,6) = (8,8,10).
    CHECK(vram[GridIdx(8, 8, kRuleCanvas)] == Rgb5551(8U, 8U, 10U, false));
    // End pixel (56,48): base (2,2,4) + (1,1,1) = (3,3,5).
    CHECK(vram[GridIdx(56, 48, kRuleCanvas)] == Rgb5551(3U, 3U, 5U, false));
    // Untouched background pixel (2,2): still (2,2,4).
    CHECK(vram[GridIdx(2, 2, kRuleCanvas)] == Rgb5551(2U, 2U, 4U, false));

    int cw = 0;
    int ch = 0;
    unsigned char* rgb = platform::gfx::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb != nullptr)
    {
        const std::size_t bg_off = GridIdx((2 * 4) + 2, (2 * 4) + 2, cw) * 3U;
        CHECK(PackRgb555(rgb[bg_off], rgb[bg_off + 1U], rgb[bg_off + 2U]) ==
              Rgb5551(2U, 2U, 4U, false));
        const std::size_t line_off = GridIdx((8 * 4) + 2, (8 * 4) + 2, cw) * 3U;
        CHECK(PackRgb555(rgb[line_off], rgb[line_off + 1U], rgb[line_off + 2U]) ==
              Rgb5551(8U, 8U, 10U, false));
        std::free(rgb);
    }
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
}

struct CompanionPbrSource final : platform::gfx::ITextureSource
{
    bool Resolve(int width, int height, const platform::gfx::TextureSourceInfo& info,
                 std::span<const std::uint32_t> original, std::span<std::uint32_t> output) override
    {
        if (info.authored_brightmap)
        {
            *info.authored_brightmap = false;
        }
        const std::size_t out_n =
            static_cast<std::size_t>(width * 4) * static_cast<std::size_t>(height * 4);
        if (output.size() < out_n || original.empty())
        {
            return false;
        }
        for (std::size_t i = 0; i < out_n; ++i)
        {
            output[i] = 0xFF808080U;
        }
        if (info.normal_rgba)
        {
            info.normal_rgba->assign(out_n, 0xFFFFB0C0U);
            if (info.has_normal)
            {
                *info.has_normal = true;
            }
        }
        if (info.orm_rgba)
        {
            info.orm_rgba->assign(out_n, 0xFF4060FFU);
            if (info.has_orm)
            {
                *info.has_orm = true;
            }
        }
        called = true;
        return true;
    }

    bool called = false;
};

void CheckRenderOverrideTOMLAndLayering()
{
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::SetPackRenderOverrides({});
    platform::gfx::RenderOverrides parsed{};
    constexpr std::string_view kTOML = "[atmosphere]\n"
                                       "fog_density = 0.2\n"
                                       "fog_color = 0x223344\n"
                                       "radiance_gain = 1.4\n"
                                       "[area.42]\n"
                                       "fog_density = 0.5\n"
                                       "[[spell_rules]]\n"
                                       "module_id = 0x16d\n"
                                       "suppress = false\n"
                                       "gain = 2.0\n"
                                       "[[lights]]\n"
                                       "x = 160.0\n"
                                       "y = 120.0\n"
                                       "radius = 48.0\n"
                                       "intensity = 1.5\n"
                                       "color = 0xffaa44\n"
                                       "[[vram_rules]]\n"
                                       "page = 0x35\n"
                                       "clut = -1\n"
                                       "color = 0x00ff88\n"
                                       "gain = 1.2\n"
                                       "[materials.ground]\n"
                                       "roughness = 0.35\n"
                                       "metallic = 0.4\n"
                                       "normal_strength = 0.8\n"
                                       "specular_strength = 0.6\n";
    CHECK(platform::gfx::ParseRenderOverridesTOML(kTOML, parsed));
    platform::gfx::SetPackRenderOverrides(parsed);
    CHECK(platform::gfx::HasAnyRenderOverrides());
    CHECK(platform::gfx::HasDynamicRenderLights());
    CHECK(platform::gfx::HasRenderVRAMLightRules());
    CHECK(platform::gfx::HasRenderMaterialOverrides());
    CHECK(platform::gfx::ResolveAtmosphereForArea(42U).fog_density.value_or(0.0F) > 0.45F);
    CHECK(platform::gfx::ResolveAtmosphereForArea(1U).fog_density.value_or(0.0F) < 0.25F);
    platform::gfx::SetRenderSpellRule(0x16DU, {.suppress = true, .gain = 0.5F});
    const auto s_rule = platform::gfx::ResolveRenderSpellRule(0x16DU);
    CHECK((s_rule.has_value() && s_rule->suppress.has_value() && *s_rule->suppress));
    platform::gfx::ClearRenderModOverrides();
    const auto p_rule = platform::gfx::ResolveRenderSpellRule(0x16DU);
    CHECK((p_rule.has_value() && p_rule->suppress.has_value() && !*p_rule->suppress));
    platform::gfx::SetPackRenderOverrides({});
    CHECK(!platform::gfx::HasAnyRenderOverrides());
}

void CheckRenderOverrideBulkRegistries()
{
    constexpr std::size_t kExtraEntries = 4U;
    const std::size_t total_lights = platform::gfx::kMaxDynamicLights + kExtraEntries;
    const std::size_t total_rules = platform::gfx::kMaxVRAMLightRules + kExtraEntries;
    std::string bulk_toml;
    for (std::size_t i = 0U; i < total_lights; ++i)
    {
        bulk_toml += "[[lights]]\nx = " + std::to_string(i) +
                     ".0\ny = 10.0\nradius = 32.0\nintensity = 1.0\n";
    }
    for (std::size_t i = 0U; i < total_rules; ++i)
    {
        bulk_toml += "[[vram_rules]]\npage = " + std::to_string(i) + "\nclut = -1\ngain = 1.0\n";
    }
    platform::gfx::RenderOverrides bulk_parsed{};
    CHECK(platform::gfx::ParseRenderOverridesTOML(bulk_toml, bulk_parsed));
    CHECK(bulk_parsed.dynamic_lights.size() == total_lights);
    CHECK(bulk_parsed.vram_light_rules.size() == total_rules);
    std::vector<std::uint32_t> added_lights;
    for (std::size_t i = 0U; i < total_lights; ++i)
    {
        const std::uint32_t id =
            platform::gfx::UpsertRenderDynamicLight({.space = platform::gfx::LightSpace::Screen,
                                                     .x = static_cast<float>(i),
                                                     .y = 12.0F,
                                                     .radius = 24.0F,
                                                     .intensity = 1.0F});
        CHECK(id != 0U);
        added_lights.push_back(id);
    }
    for (std::size_t i = 0U; i < total_rules; ++i)
    {
        CHECK(platform::gfx::AddRenderVRAMLightRule(
                  {.page = static_cast<std::uint16_t>(i), .clut = -1, .gain = 1.0F}) != 0U);
    }
    CHECK(platform::gfx::GetEffectiveDynamicLights().size() == total_lights);
    CHECK(platform::gfx::GetEffectiveVRAMLightRules().size() == total_rules);
    CHECK(platform::gfx::RemoveRenderDynamicLight(added_lights.front()));
    const auto after_remove = platform::gfx::GetEffectiveDynamicLights();
    CHECK(after_remove.size() == total_lights - 1U);
    CHECK(after_remove.back().id == added_lights.back());
}

std::uint32_t ApplyCompanionPbrSceneOverrides()
{
    auto pbr_src = std::make_unique<CompanionPbrSource>();
    platform::gfx::SetTextureSource(std::move(pbr_src));
    platform::gfx::SetTextureScale(4);
    const std::uint32_t light_id =
        platform::gfx::UpsertRenderDynamicLight({.space = platform::gfx::LightSpace::Screen,
                                                 .x = 160.0F,
                                                 .y = 120.0F,
                                                 .radius = 64.0F,
                                                 .intensity = 2.0F,
                                                 .color_rgb = 0xFFBB66U});
    CHECK(light_id != 0U);
    platform::gfx::RenderAtmosphereOverride atmo_patch;
    atmo_patch.fog_density = 0.15F;
    atmo_patch.fog_color = 0x112233U;
    platform::gfx::SetRenderAtmosphereOverride(atmo_patch);
    platform::gfx::RenderMaterialProfile mat_patch;
    mat_patch.roughness = 0.3F;
    mat_patch.metallic = 0.2F;
    mat_patch.normal_strength = 0.9F;
    mat_patch.specular_strength = 0.8F;
    platform::gfx::SetRenderMaterialProfile("ground", mat_patch);
    return light_id;
}

void TestRenderOverridesAndCompanionPbr()
{
    CheckRenderOverrideTOMLAndLayering();
    BeginCanvas(2U);
    platform::gfx::SetSceneLighting(1, 0, {.light_intensity = 80, .light_reach = 90});
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    g_field_environment = MakeFieldEnv(SceneWoods, 10U);
    g_field_environment.area_id = 7U;
    auto emit_scene = [&]()
    {
        DrawLightScene(false);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto base_frame = emit_scene();
    std::vector<std::uint8_t> vram_base;
    std::vector<std::uint8_t> gpu_base;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_base, gpu_base));

    const std::uint32_t light_id = ApplyCompanionPbrSceneOverrides();
    const auto mod_frame = emit_scene();
    std::vector<std::uint8_t> vram_mod;
    std::vector<std::uint8_t> gpu_mod;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_mod, gpu_mod));
    CHECK((mod_frame != base_frame && vram_mod == vram_base && gpu_mod == gpu_base));

    CHECK(platform::gfx::RemoveRenderDynamicLight(light_id));
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureSource(nullptr);
    CHECK(emit_scene() == base_frame);
    CheckRenderOverrideBulkRegistries();
    (void)emit_scene();
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::SetSceneLighting(0, 0);
}

std::uint64_t TestBattleOwnerLookup(const void* packet, const std::int16_t** anchor)
{
    static const std::int16_t s_party_anchor[2] = {120, 140};
    static const std::int16_t s_enemy_anchor[2] = {200, 140};
    const auto* tag = static_cast<const std::uint32_t*>(packet);
    if (tag == nullptr)
    {
        return 0U;
    }
    const auto code = static_cast<std::uint8_t>((tag[0] >> 24U) & 0xFFU);
    if (code == 0x2CU)
    {
        const auto x0 = static_cast<std::int16_t>(tag[1] & 0xFFFFU);
        if (x0 < 160)
        {
            *anchor = s_party_anchor;
            return 1ULL << 32U;
        }
        if (x0 >= 230)
        {
            return 4ULL << 32U; // Unanchored/raised battle combatant model.
        }
        *anchor = s_enemy_anchor;
        return 2ULL << 32U;
    }
    if (code == 0x28U)
    {
        return 3ULL << 32U;
    }
    return 0U;
}

bool TestBattleRaisedSurface(std::uint64_t name)
{
    const auto key = name >> 32U;
    return key == 3ULL || key == 4ULL;
}

std::uint8_t TestBattleRole(std::uint64_t name)
{
    const auto key = name >> 32U;
    if (key == 1ULL)
    {
        return 1U;
    }
    if (key == 2ULL || key == 4ULL)
    {
        return 2U;
    }
    return 0U;
}

void EmitBattleTexturedQuadToOt(OT_TYPE* ot, std::int16_t x, std::int16_t y, std::int16_t w,
                                std::int16_t h, std::uint16_t clut, std::uint16_t tpage)
{
    auto* q = AllocPrim<POLY_FT4>();
    setPolyFT4(q);
    q->r0 = 128;
    q->g0 = 128;
    q->b0 = 128;
    q->tpage = tpage;
    q->clut = clut;
    q->x0 = x;
    q->y0 = y;
    q->x1 = static_cast<std::int16_t>(x + w);
    q->y1 = y;
    q->x2 = x;
    q->y2 = static_cast<std::int16_t>(y + h);
    q->x3 = static_cast<std::int16_t>(x + w);
    q->y3 = static_cast<std::int16_t>(y + h);
    q->u0 = 0;
    q->v0 = 0;
    q->u1 = 8;
    q->v1 = 0;
    q->u2 = 0;
    q->v2 = 8;
    q->u3 = 8;
    q->v3 = 8;
    AddPrim(ot, q);
}

void EmitBattleFlatQuadToOt(OT_TYPE* ot, int x0, int x1, int y0, int y1, std::uint8_t r,
                            std::uint8_t g, std::uint8_t b)
{
    auto* q = AllocPrim<POLY_F4>();
    SetPolyF4(q);
    setRGB0(q, r, g, b);
    setXY4(q, static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y1),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y1));
    AddPrim(ot, q);
}

void WriteBattleOcclusionShotIfRequested(const char* name, const std::vector<std::uint8_t>& rgb,
                                         int w, int h)
{
    const char* dir = std::getenv("TEST_BATTLE_OCCLUSION_SHOTS");
    if (dir == nullptr || dir[0] == '\0' || w <= 0 || h <= 0 || rgb.empty())
    {
        return;
    }
    const std::string path = std::string(dir) + "/" + name + ".ppm";
    if (std::FILE* fp = std::fopen(path.c_str(), "wb"))
    {
        std::fprintf(fp, "P6\n%d %d\n255\n", w, h);
        (void)std::fwrite(rgb.data(), 1U, rgb.size(), fp);
        std::fclose(fp);
    }
}

void EmitBattleTestScene(int page_y, std::uint16_t clut, std::uint16_t tpage, int actor_dx = 0)
{
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, page_y, 320, 240);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page_y, 320, 240);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    SetDispMask(1);

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    // ClearOTagR / AddPrim is LIFO per slot; overlay goes in layers[0] (drawn last).
    EmitBattleFlatQuadToOt(layers.data(), 96, 220, 130, 146, 20, 40, 120);
    // Foreground pillars covering party right side, enemy left side, and raised model right side.
    EmitBattleFlatQuadToOt(&layers[1], 118, 200, 90, 150, 80, 80, 80);
    EmitBattleFlatQuadToOt(&layers[1], 264, 284, 90, 150, 80, 80, 80);
    // Unanchored/raised combatant (x>=230 -> key=4, raised=true, battle_role=2).
    EmitBattleTexturedQuadToOt(&layers[1], static_cast<std::int16_t>(240 + actor_dx), 100, 36, 40,
                               clut, tpage);
    // Anchored enemy (key=2, battle_role=2) and party (key=1, battle_role=1).
    EmitBattleTexturedQuadToOt(&layers[1], static_cast<std::int16_t>(180 + actor_dx), 100, 36, 40,
                               clut, tpage);
    EmitBattleTexturedQuadToOt(&layers[1], static_cast<std::int16_t>(100 + actor_dx), 100, 36, 40,
                               clut, tpage);
    EmitBattleFlatQuadToOt(&layers[1], 0, 320, 0, 240, 0, 0, 0);
    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(root) - 1;
        });
    DrawOTag(&layers[1]);
    psx::SetOrderingTableWorldEnd(nullptr);
    DrawSync(0);
}

bool BattlePixelDiff(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
                     int out_w, int x, int y)
{
    const auto off = GridIdx(x, y, out_w) * 3U;
    return a[off] != b[off] || a[off + 1] != b[off + 1] || a[off + 2] != b[off + 2];
}

void VerifyBattleRevealRims(const std::vector<std::uint8_t>& sil_frame,
                            const std::vector<std::uint8_t>& trn_frame, int out_w, int sx)
{
    auto b_minus_r = [out_w](const std::vector<std::uint8_t>& f, int x, int y)
    {
        const auto off = GridIdx(x, y, out_w) * 3U;
        return static_cast<int>(f[off + 2]) - static_cast<int>(f[off]);
    };
    auto pixel_luma = [out_w](const std::vector<std::uint8_t>& f, int x, int y)
    {
        const auto off = GridIdx(x, y, out_w) * 3U;
        return (2126 * static_cast<int>(f[off])) + (7152 * static_cast<int>(f[off + 1])) +
               (722 * static_cast<int>(f[off + 2]));
    };
    // Sculpted rim pixels must stand brighter than their interiors and keep strong hue separation.
    CHECK(pixel_luma(sil_frame, 135 + sx, 112) > pixel_luma(sil_frame, 126 + sx, 112));
    CHECK(pixel_luma(sil_frame, 180 + sx, 112) > pixel_luma(sil_frame, 190 + sx, 112));
    CHECK(b_minus_r(trn_frame, 135 + sx, 112) > b_minus_r(trn_frame, 180 + sx, 112));
    // Keep strong silhouette separation while allowing softer translucent occlusion borders
    // that tint the sprite edge without overpowering the character's own palette.
    constexpr int kMinSilhouetteRimChroma = 32;
    constexpr int kMinTranslucentRimShift = 24;
    CHECK(std::abs(b_minus_r(sil_frame, 135 + sx, 112)) >= kMinSilhouetteRimChroma);
    CHECK(std::abs(b_minus_r(sil_frame, 180 + sx, 112)) >= kMinSilhouetteRimChroma);
    CHECK(b_minus_r(trn_frame, 135 + sx, 112) - b_minus_r(trn_frame, 126 + sx, 112) >=
          kMinTranslucentRimShift);
    CHECK(std::abs(b_minus_r(trn_frame, 180 + sx, 112)) >= kMinTranslucentRimShift);
}

void VerifyBattleRevealFrame(const std::vector<std::uint8_t>& off_frame,
                             const std::vector<std::uint8_t>& sil_frame,
                             const std::vector<std::uint8_t>& trn_frame, int out_w, int extra_cols)
{
    const int sx = extra_cols;
    // Occluded party (126, 112), enemy (190, 112), and unanchored/raised combatant (270, 112)
    // must all reveal in both Silhouette and Translucent.
    CHECK(BattlePixelDiff(off_frame, sil_frame, out_w, 126 + sx, 112));
    CHECK(BattlePixelDiff(off_frame, sil_frame, out_w, 190 + sx, 112));
    CHECK(BattlePixelDiff(off_frame, sil_frame, out_w, 270 + sx, 112));
    CHECK(BattlePixelDiff(off_frame, trn_frame, out_w, 126 + sx, 112));
    CHECK(BattlePixelDiff(off_frame, trn_frame, out_w, 190 + sx, 112));
    CHECK(BattlePixelDiff(off_frame, trn_frame, out_w, 270 + sx, 112));
    CHECK(sil_frame != trn_frame);
    // Visible anchored party (106, 112), anchored enemy (206, 112), unanchored/raised visible
    // combatant (250, 112), background (20, 20 / 300, 200), and UI overlay (126, 138) must match
    // Off identically.
    constexpr std::array<std::pair<int, int>, 6> kUnchangedPoints = {{
        {106, 112},
        {206, 112},
        {250, 112},
        {20, 20},
        {300, 200},
        {126, 138},
    }};
    for (const auto& [vx, vy] : kUnchangedPoints)
    {
        CHECK(!BattlePixelDiff(off_frame, sil_frame, out_w, vx + sx, vy));
        CHECK(!BattlePixelDiff(off_frame, trn_frame, out_w, vx + sx, vy));
    }
    // Party tint is cooler (higher B-R delta) than enemy tint.
    auto b_minus_r = [out_w](const std::vector<std::uint8_t>& f, int x, int y)
    {
        const auto off = GridIdx(x, y, out_w) * 3U;
        return static_cast<int>(f[off + 2]) - static_cast<int>(f[off]);
    };
    CHECK(b_minus_r(sil_frame, 126 + sx, 112) > b_minus_r(sil_frame, 190 + sx, 112));
    CHECK(b_minus_r(sil_frame, 126 + sx, 112) > b_minus_r(sil_frame, 270 + sx, 112));
    VerifyBattleRevealRims(sil_frame, trn_frame, out_w, sx);
}

struct BattleRevealCase
{
    unsigned scale = 1U;
    int extra_cols = 0;
    int page_y = 0;
    bool lighting = false;
    bool field_fx = false;
    bool hdr_linear = false;
    bool dump_shots = false;
    const char* tag = "";
};

void DumpBattleRevealShots(const char* tag, const std::vector<std::uint8_t>& off_frame,
                           const std::vector<std::uint8_t>& sil_frame,
                           const std::vector<std::uint8_t>& trn_frame, int out_w)
{
    WriteBattleOcclusionShotIfRequested((std::string(tag) + "_off").c_str(), off_frame, out_w, 240);
    WriteBattleOcclusionShotIfRequested((std::string(tag) + "_sil").c_str(), sil_frame, out_w, 240);
    WriteBattleOcclusionShotIfRequested((std::string(tag) + "_trn").c_str(), trn_frame, out_w, 240);
}

void ConfigureBattleRevealState(const BattleRevealCase& cfg)
{
    BeginCanvas(cfg.scale);
    platform::gfx::SetWidescreenExtraCols(cfg.extra_cols);
    platform::gfx::SetSceneLighting(cfg.lighting ? 1 : 0, cfg.lighting ? 2 : 0);
    platform::gfx::FieldEffects fx{};
    if (cfg.field_fx)
    {
        fx.color_grade = 1;
        fx.scene_detail = 2;
        fx.ambient_particles = 2;
    }
    platform::gfx::SetFieldEffects(fx);
}

void RunBattleRevealCase(const BattleRevealCase& cfg)
{
    ConfigureBattleRevealState(cfg);
    auto& gpu = platform::gfx::detail::ActiveGPU();
    const auto prev_hdr_mode = gpu.present.active_hdr_mode;
    const auto prev_hdr_cfg = platform::gfx::GetHdrConfig();
    if (cfg.hdr_linear)
    {
        platform::gfx::SetHdrConfig({.mode = platform::gfx::HdrMode::On,
                                     .tonemap = platform::gfx::TonemapMode::Agx,
                                     .peak_nits = 1000.0F,
                                     .paper_white_nits = 200.0F});
        gpu.present.active_hdr_mode = platform::gfx::HdrSwapchainMode::ScRgbLinear;
    }
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    const std::uint16_t tpage = getTPage(0, 0, 320, 0);
    const int out_w = 320 + (2 * cfg.extra_cols);
    auto render_mode = [&](platform::gfx::BattleOcclusionMode mode)
    {
        platform::gfx::SetBattleOcclusionReveal(mode);
        EmitBattleTestScene(cfg.page_y, clut, tpage);
        return CapturePresentVec(out_w, 240);
    };
    const auto off_frame = render_mode(platform::gfx::BattleOcclusionMode::Off);
    std::vector<std::uint8_t> vram_off;
    std::vector<std::uint8_t> gpu_off;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_off, gpu_off));
    const auto sil_frame = render_mode(platform::gfx::BattleOcclusionMode::Silhouette);
    const auto trn_frame = render_mode(platform::gfx::BattleOcclusionMode::Translucent);
    const auto off_again = render_mode(platform::gfx::BattleOcclusionMode::Off);
    std::vector<std::uint8_t> vram_sil;
    std::vector<std::uint8_t> gpu_sil;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_sil, gpu_sil));
    CHECK((vram_sil == vram_off && gpu_sil == gpu_off && off_again == off_frame));
    if (cfg.hdr_linear)
    {
        CHECK(platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::BattleReveal)
                  .target_format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        gpu.present.active_hdr_mode = prev_hdr_mode;
        platform::gfx::SetHdrConfig(prev_hdr_cfg);
    }
    if (cfg.dump_shots)
    {
        DumpBattleRevealShots(cfg.tag, off_frame, sil_frame, trn_frame, out_w);
    }
    VerifyBattleRevealFrame(off_frame, sil_frame, trn_frame, out_w, cfg.extra_cols);
}

void CheckBattleOcclusionMotionReplay(std::uint16_t clut, std::uint16_t unused, std::uint16_t tpage)
{
    BeginCanvas(2U);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetSceneLighting(1, 2);
    platform::gfx::FieldEffects fx{};
    fx.color_grade = 1;
    fx.scene_detail = 2;
    platform::gfx::SetFieldEffects(fx);
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    UploadDiag4bppPageAndCluts(clut, unused);
    auto run_motion_mode = [&](platform::gfx::BattleOcclusionMode mode)
    {
        platform::gfx::SetBattleOcclusionReveal(mode);
        platform::gfx::SetMotionInterpolationAlpha(0.0F);
        EmitBattleTestScene(0, clut, tpage, 0);
        ConsumeOneVBlank();
        EmitBattleTestScene(240, clut, tpage, 4);
        ConsumeOneVBlank();
        platform::gfx::SetMotionInterpolationAlpha(0.5F);
        return CapturePresentVec(320, 240);
    };
    const auto m_off = run_motion_mode(platform::gfx::BattleOcclusionMode::Off);
    const auto m_sil = run_motion_mode(platform::gfx::BattleOcclusionMode::Silhouette);
    const auto m_trn = run_motion_mode(platform::gfx::BattleOcclusionMode::Translucent);
    CHECK((!m_off.empty() && !m_sil.empty() && !m_trn.empty()));
    CHECK((m_sil != m_off && m_trn != m_off && m_sil != m_trn));
    CHECK(BattlePixelDiff(m_off, m_sil, 320, 126, 112));
    CHECK(BattlePixelDiff(m_off, m_sil, 320, 190, 112));
    CHECK(BattlePixelDiff(m_off, m_trn, 320, 126, 112));
    CHECK(BattlePixelDiff(m_off, m_trn, 320, 190, 112));
    CHECK(!BattlePixelDiff(m_off, m_sil, 320, 126, 138));
    CHECK(!BattlePixelDiff(m_off, m_trn, 320, 126, 138));
    CHECK(!BattlePixelDiff(m_off, m_sil, 320, 20, 20));
    CHECK(!BattlePixelDiff(m_off, m_trn, 320, 20, 20));
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F);
}

void TestBattleOcclusionMoveImageAndMotion()
{
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetSceneLighting(1, 2);
    platform::gfx::SetFieldEffects({});
    platform::gfx::detail::ActiveGPU().targets.battle_actor_dst.Reset();
    platform::gfx::detail::ActiveGPU().targets.battle_actor_dst_w = 0U;
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    const std::uint16_t tpage = getTPage(0, 0, 320, 0);
    platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Off);
    EmitBattleTestScene(0, clut, tpage);
    const auto off_p0 = CapturePresentVec(320, 240);
    platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Silhouette);
    EmitBattleTestScene(0, clut, tpage);
    const auto sil_p0 = CapturePresentVec(320, 240);
    RECT src{0, 0, 320, 240};
    MoveImage(&src, 0, 240);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 240, 320, 240);
    PutDispEnv(&disp);
    DrawSync(0);
    const auto sil_p1_moved = CapturePresentVec(320, 240);
    CHECK(sil_p1_moved == sil_p0);
    CHECK(sil_p1_moved != off_p0);
    CheckBattleOcclusionMotionReplay(clut, unused, tpage);
}

void EmitBattleBuffGemToOt(OT_TYPE* ot, int x0, int y0, int x1, int y1, std::uint16_t tpage)
{
    auto* gem = AllocPrim<POLY_G3>();
    SetPolyG3(gem);
    setRGB0(gem, 40, 200, 240);
    setRGB1(gem, 180, 240, 255);
    setRGB2(gem, 40, 120, 220);
    setXY3(gem, static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>((x0 + x1) / 2), static_cast<std::int16_t>(y1));
    AddPrim(ot, gem);
    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 1, tpage, nullptr);
    AddPrim(ot, dm);
}

void EmitBattleForegroundSpellScene(std::uint16_t clut, std::uint16_t actor_tpage)
{
    constexpr int kOutW = 320;
    constexpr int kOutH = 240;
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kOutW, kOutH);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kOutW, kOutH);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    SetDispMask(1);

    // 4-slot OT: [0]=GameUI(unused), [1]=Effect, [2]=BattleScene, [3]=Backdrop.
    std::array<std::uint64_t, 4> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    EmitBattleFlatQuadToOt(&layers[1], 198, 214, 102, 126, 220, 180, 40);
    const std::uint16_t buff_tpage =
        getTPage(0, 0, 320, 256); // VRAM page 0x15 (Shield/Speed/Might)
    EmitBattleBuffGemToOt(&layers[2], 102, 102, 118, 128, buff_tpage);
    EmitBattleFlatQuadToOt(&layers[2], 122, 134, 90, 150, 80, 80, 80); // Terrain pillar
    EmitBattleTexturedQuadToOt(&layers[2], 180, 100, 36, 40, clut, actor_tpage);
    EmitBattleTexturedQuadToOt(&layers[2], 100, 100, 36, 40, clut, actor_tpage);
    EmitBattleFlatQuadToOt(&layers[3], 0, kOutW, 0, kOutH, 0, 0, 0);

    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(root) - 3;
        });
    psx::SetOrderingTableBuckets(
        [](const void* root, psx::OrderingTableBuckets* out) -> bool
        {
            const auto* base = static_cast<const OT_TYPE*>(root) - 3;
            out->heads.fill(nullptr);
            out->heads[static_cast<std::size_t>(psx::DrawBucket::Effect)] = &base[1];
            out->heads[static_cast<std::size_t>(psx::DrawBucket::BattleScene)] = &base[2];
            out->heads[static_cast<std::size_t>(psx::DrawBucket::Backdrop)] = &base[3];
            out->valid = true;
            return true;
        });
    DrawOTag(&layers[3]);
    psx::SetOrderingTableBuckets(nullptr);
    psx::SetOrderingTableWorldEnd(nullptr);
    DrawSync(0);
}

void TestBattleForegroundSpellsNotRevealed()
{
    constexpr int kOutW = 320;
    constexpr int kOutH = 240;
    BeginCanvas(2U);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetSceneLighting(1, 2);
    platform::gfx::SetFieldEffects({});
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    const std::uint16_t actor_tpage = getTPage(0, 0, 320, 0);
    auto render_mode = [&](platform::gfx::BattleOcclusionMode mode)
    {
        platform::gfx::SetBattleOcclusionReveal(mode);
        EmitBattleForegroundSpellScene(clut, actor_tpage);
        return CapturePresentVec(kOutW, kOutH);
    };
    const auto off_frame = render_mode(platform::gfx::BattleOcclusionMode::Off);
    const auto sil_frame = render_mode(platform::gfx::BattleOcclusionMode::Silhouette);
    const auto trn_frame = render_mode(platform::gfx::BattleOcclusionMode::Translucent);
    // Terrain pillar covering party right edge (128, 112) must still reveal.
    CHECK(BattlePixelDiff(off_frame, sil_frame, kOutW, 128, 112));
    CHECK(BattlePixelDiff(off_frame, trn_frame, kOutW, 128, 112));
    // Opaque foreground buff gem on page 0x15 (110, 108) and opaque Effect spell (206, 112)
    // must match Off identically with zero silhouette or translucent bleed-through.
    constexpr std::array<std::pair<int, int>, 2> kSpellPoints = {{
        {110, 108},
        {206, 112},
    }};
    for (const auto& [sx, sy] : kSpellPoints)
    {
        CHECK(!BattlePixelDiff(off_frame, sil_frame, kOutW, sx, sy));
        CHECK(!BattlePixelDiff(off_frame, trn_frame, kOutW, sx, sy));
    }
    WriteBattleOcclusionShotIfRequested("fg_spell_off", off_frame, kOutW, kOutH);
    WriteBattleOcclusionShotIfRequested("fg_spell_sil", sil_frame, kOutW, kOutH);
    WriteBattleOcclusionShotIfRequested("fg_spell_trn", trn_frame, kOutW, kOutH);
}

void RunBattleRevealMatrix()
{
    RunBattleRevealCase({.scale = 1U, .page_y = 0, .tag = "1x_p0_nolight"});
    RunBattleRevealCase({.scale = 1U, .page_y = 240, .tag = "1x_p1_nolight"});
    RunBattleRevealCase(
        {.scale = 1U, .page_y = 0, .lighting = true, .field_fx = true, .tag = "1x_p0_lit"});
    RunBattleRevealCase(
        {.scale = 1U, .page_y = 240, .lighting = true, .field_fx = true, .tag = "1x_p1_lit"});
    RunBattleRevealCase(
        {.scale = 2U, .page_y = 240, .lighting = true, .field_fx = true, .tag = "2x_p1_lit"});
    RunBattleRevealCase(
        {.scale = 4U, .page_y = 240, .lighting = true, .field_fx = true, .tag = "4x_p1_lit"});
    RunBattleRevealCase({.scale = 2U,
                         .extra_cols = 53,
                         .page_y = 0,
                         .lighting = true,
                         .field_fx = true,
                         .dump_shots = true,
                         .tag = "2x_16x9_p0_lit"});
    RunBattleRevealCase({.scale = 2U,
                         .extra_cols = 53,
                         .page_y = 240,
                         .lighting = true,
                         .field_fx = true,
                         .dump_shots = true,
                         .tag = "2x_16x9_p1_lit"});
    RunBattleRevealCase({.scale = 2U,
                         .extra_cols = 53,
                         .page_y = 240,
                         .lighting = true,
                         .field_fx = true,
                         .hdr_linear = true,
                         .tag = "2x_16x9_p1_hdr"});
    TestBattleForegroundSpellsNotRevealed();
}

void TestBattleOcclusionRevealAndOverdraw()
{
    const FieldEnvironment prev_env = g_field_environment;
    const platform::gfx::HdrConfig prev_hdr = platform::gfx::GetHdrConfig();
    psx::SetPrimitiveOwner(&TestBattleOwnerLookup,
                           {.raised = &TestBattleRaisedSurface, .battle_role = &TestBattleRole});
    g_field_environment = MakeFieldEnv(SceneBattle, 1U);
    RunBattleRevealMatrix();
    {
        g_field_environment.battle_visual_flags = SceneBattleVisBoss;
        BeginCanvas(1U);
        platform::gfx::SetWidescreenExtraCols(0);
        platform::gfx::SetSceneLighting(0, 0);
        platform::gfx::SetFieldEffects({});
        std::uint16_t clut = 0;
        std::uint16_t unused = 0;
        UploadDiag4bppPageAndCluts(clut, unused);
        const std::uint16_t tpage = getTPage(0, 0, 320, 0);
        platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Off);
        EmitBattleTestScene(0, clut, tpage);
        const auto off_frame = CapturePresentVec(320, 240);
        platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Silhouette);
        EmitBattleTestScene(0, clut, tpage);
        const auto sil_frame = CapturePresentVec(320, 240);
        platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Translucent);
        EmitBattleTestScene(0, clut, tpage);
        const auto trn_frame = CapturePresentVec(320, 240);
        VerifyBattleRevealFrame(off_frame, sil_frame, trn_frame, 320, 0);
        platform::gfx::SetSceneLighting(0, 0);
        g_field_environment.battle_visual_flags = 0U;
    }
    TestBattleOcclusionMoveImageAndMotion();
    CHECK(platform::gfx::detail::ComputeRenderExtraCols(0, false, false) == 0);
    CHECK(platform::gfx::detail::ComputeRenderExtraCols(53, false, false) ==
          53 + psx::kWidescreenRenderGuardCols);
    CHECK(platform::gfx::detail::ComputeRenderExtraCols(120, false, false) ==
          120 + psx::kWidescreenRenderGuardCols);
    CHECK(platform::gfx::detail::ComputeRenderExtraCols(120, true, false) ==
          psx::kMaxWidescreenRenderExtraCols);
    CHECK(platform::gfx::detail::ComputeRenderExtraCols(
              psx::kMaxWidescreenExtraCols, false, false) == psx::kMaxWidescreenRenderExtraCols);
    CHECK(platform::gfx::detail::ComputeRenderExtraCols(120, true, true) == 0);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetHdrConfig(prev_hdr);
    psx::SetPrimitiveOwner(nullptr, {});
    g_field_environment = prev_env;
    platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Silhouette);
}

void WriteZLayerShotIfRequested(const char* name, const std::vector<std::uint8_t>& rgb, int w,
                                int h)
{
    const char* dir = std::getenv("TEST_ZLAYER_SHOTS");
    if (dir == nullptr || dir[0] == '\0' || w <= 0 || h <= 0 || rgb.empty())
    {
        return;
    }
    const std::string path = std::string(dir) + "/" + name + ".ppm";
    if (std::FILE* fp = std::fopen(path.c_str(), "wb"))
    {
        std::fprintf(fp, "P6\n%d %d\n255\n", w, h);
        (void)std::fwrite(rgb.data(), 1U, rgb.size(), fp);
        std::fclose(fp);
    }
}

psx::OrderingTableBuckets s_test_ot_buckets{};

bool QueryTestOtBuckets(const void* /*root*/, psx::OrderingTableBuckets* out) noexcept
{
    if (out == nullptr || !s_test_ot_buckets.valid)
    {
        return false;
    }
    *out = s_test_ot_buckets;
    return true;
}

void EmitSemiTile(OT_TYPE* ot, int x0, int y0, int x1, int y1, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b, std::uint8_t abr)
{
    auto* dt = AllocPrim<DR_TPAGE>();
    setDrawTPage(dt, 0, 0, getTPage(0, static_cast<int>(abr), 0, 0));
    auto* q = AllocPrim<POLY_F4>();
    SetPolyF4(q);
    SetSemiTrans(q, 1);
    setRGB0(q, r, g, b);
    setXY4(q, static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y1),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y1));
    // AddPrim prepends LIFO, so add the quad before the DR_TPAGE that sets its ABR mode.
    AddPrim(ot, q);
    AddPrim(ot, dt);
}

std::vector<std::uint8_t> RenderZLayerScene(platform::gfx::LayerIsolationDebugMode mode,
                                            const char* shot_name)
{
    platform::gfx::SetLayerIsolationDebugMode(mode);
    g_prim_pool_used = 0U;
    OT_TYPE ot[8]{};
    ClearOTagR(ot, 8);
    EmitBattleFlatQuadToOt(&ot[7], 0, 320, 0, 240, 20, 26, 54);
    EmitBattleFlatQuadToOt(&ot[6], 140, 180, 60, 180, 90, 74, 60);
    EmitBattleFlatQuadToOt(&ot[6], 0, 320, 140, 240, 34, 62, 42);
    EmitSemiTile(&ot[1], 24, 184, 72, 220, 200, 100, 40, 0);
    EmitSemiTile(&ot[1], 88, 184, 136, 220, 60, 80, 40, 1);
    EmitSemiTile(&ot[1], 152, 184, 200, 220, 16, 32, 64, 2);
    EmitSemiTile(&ot[1], 216, 184, 264, 220, 80, 80, 80, 3);
    EmitBattleFlatQuadToOt(&ot[1], 16, 304, 176, 228, 28, 52, 128);
    EmitSemiTile(&ot[0], 270, 12, 308, 32, 120, 40, 20, 3);
    s_test_ot_buckets.valid = true;
    for (std::size_t i = 0; i < 8U; ++i)
    {
        s_test_ot_buckets.heads[i] = &ot[i];
    }
    DrawOTag(ot + 7);
    int cap_w = 0;
    int cap_h = 0;
    unsigned char* raw = platform::gfx::AllocCapturedCompositeFrame(cap_w, cap_h);
    CHECK((raw != nullptr && cap_w == 320 && cap_h == 240));
    std::vector<std::uint8_t> out;
    if (raw != nullptr && cap_w > 0 && cap_h > 0)
    {
        out.assign(raw,
                   raw + (static_cast<std::size_t>(cap_w) * static_cast<std::size_t>(cap_h) * 3U));
        WriteZLayerShotIfRequested(shot_name, out, cap_w, cap_h);
        std::free(raw);
    }
    return out;
}

void EmitZLayerWeatherParticles()
{
    platform::gfx::SeedWeatherParticles(4242U);
    platform::gfx::SetWeatherOverride(
        platform::gfx::MakeDefaultWeatherConfig(platform::gfx::WeatherPreset::Rain, 1.4F));
    platform::gfx::StepWeatherParticles(0.4F, 0U);
    (void)platform::gfx::EmitParticles({
        .kind = platform::gfx::ParticleKind::ChrysmSparkle,
        .layer = platform::gfx::ParticleLayer::EffectFront,
        .count = 36U,
        .origin_x = 0.5F,
        .origin_y = 0.45F,
        .spread_x = 0.42F,
        .spread_y = 0.35F,
        .speed = 0.02F,
        .size = 2.6F,
        .life_sec = 4.0F,
        .emissive = 1.6F,
        .color_rgb = 0x60EEFFU,
    });
    (void)platform::gfx::EmitParticles({
        .kind = platform::gfx::ParticleKind::Ember,
        .layer = platform::gfx::ParticleLayer::Effect,
        .count = 24U,
        .origin_x = 0.35F,
        .origin_y = 0.5F,
        .spread_x = 0.35F,
        .spread_y = 0.35F,
        .speed = 0.03F,
        .size = 2.4F,
        .life_sec = 4.0F,
        .emissive = 1.5F,
        .color_rgb = 0xFF9030U,
    });
}

void VerifyZLayerCompositeOutputs(const std::vector<std::uint8_t>& world_only,
                                  const std::vector<std::uint8_t>& ui_only,
                                  const std::vector<std::uint8_t>& composite)
{
    if (world_only.empty() || ui_only.empty() || composite.empty())
    {
        CHECK((!world_only.empty() && !ui_only.empty() && !composite.empty()));
        return;
    }
    const auto px_at = [](const std::vector<std::uint8_t>& f, int x, int y)
    {
        const auto off = GridIdx(x, y, 320) * 3U;
        return std::array<int, 3>{f[off], f[off + 1], f[off + 2]};
    };
    const auto world_hud = px_at(world_only, 40, 224);
    const auto comp_hud = px_at(composite, 40, 224);
    CHECK(world_hud[2] < comp_hud[2]);
    CHECK((comp_hud[0] == 28 || std::abs(comp_hud[0] - 28) <= 8));
    CHECK((comp_hud[1] == 52 || std::abs(comp_hud[1] - 52) <= 8));
    CHECK((comp_hud[2] == 128 || std::abs(comp_hud[2] - 128) <= 8));
    CHECK(px_at(composite, 48, 200)[0] > comp_hud[0]);
    CHECK(px_at(composite, 112, 200)[1] > comp_hud[1]);
    CHECK(px_at(composite, 176, 200)[2] < comp_hud[2]);
    CHECK(px_at(composite, 240, 200)[0] > comp_hud[0]);
    const auto ui_pill = px_at(ui_only, 288, 22);
    const auto comp_pill = px_at(composite, 288, 22);
    CHECK(comp_pill[0] > px_at(world_only, 288, 22)[0]);
    CHECK((ui_pill[0] != comp_pill[0] || ui_pill[2] != comp_pill[2]));
}

void TestZLayerIsolationAndWeather()
{
    BeginCanvas(1U);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1U;
    PutDrawEnv(&draw);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, 240);
    PutDispEnv(&disp);
    SetDispMask(1);
    DrawSync(0);
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetSceneLighting(1, 0);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::Fxaa));
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::SetWeatherVanillaDisabled(false);
    EmitZLayerWeatherParticles();
    const FieldEnvironment prev_env = g_field_environment;
    g_field_environment = MakeFieldEnv(SceneDefault, 1U);
    platform::gfx::SetRenderAtmosphereOverride({
        .shadow_strength = 1.3F,
        .shadow_softness = 1.6F,
        .reflection_strength = 0.85F,
        .reflection_ripple = 1.2F,
        .reflection_zone_mask = 3,
    });
    psx::SetOrderingTableBuckets(&QueryTestOtBuckets);
    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(root) - 6;
        });
    VerifyZLayerCompositeOutputs(
        RenderZLayerScene(platform::gfx::LayerIsolationDebugMode::WorldOnly, "zlayer_world_only"),
        RenderZLayerScene(platform::gfx::LayerIsolationDebugMode::GameUIOnly, "zlayer_ui_only"),
        RenderZLayerScene(platform::gfx::LayerIsolationDebugMode::Composite,
                          "zlayer_composite_weather"));
    psx::SetOrderingTableWorldEnd(nullptr);
    psx::SetOrderingTableBuckets(nullptr);
    g_field_environment = prev_env;
    platform::gfx::SetLayerIsolationDebugMode(platform::gfx::LayerIsolationDebugMode::Composite);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::ClearRenderAtmosphereOverride();
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::KeepWidescreenOverscan(false);
}

namespace
{

void UploadOverlaySubTexture()
{
    constexpr int kSize = 16;
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kSize) * kSize, 0U);
    for (int y = 0; y < kSize; ++y)
    {
        for (int x = 0; x < kSize; ++x)
        {
            tex[GridIdx(x, y, kSize)] =
                x < 8 ? Rgb5551(16U, 16U, 16U, true) : Rgb5551(0U, 0U, 28U, false);
        }
    }
    RECT rect{kTexPageX, kTexPageY, kSize, kSize};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(tex.data()));
    DrawSync(0);
}

void EmitTexturedSubQuad(OT_TYPE* ot, int x0, int y0, int x1, int y1)
{
    auto* q = AllocPrim<POLY_FT4>();
    SetPolyFT4(q);
    SetSemiTrans(q, 1);
    SetShadeTex(q, 1);
    q->tpage = GetTPage(2, 2, kTexPageX, kTexPageY);
    q->x0 = q->x2 = static_cast<std::int16_t>(x0);
    q->x1 = q->x3 = static_cast<std::int16_t>(x1);
    q->y0 = q->y1 = static_cast<std::int16_t>(y0);
    q->y2 = q->y3 = static_cast<std::int16_t>(y1);
    q->u0 = q->u2 = 0U;
    q->u1 = q->u3 = 16U;
    q->v0 = q->v1 = 0U;
    q->v2 = q->v3 = 16U;
    AddPrim(ot, q);
}

void VerifyOverlaySubBucket(int target_bucket)
{
    g_prim_pool_used = 0U;
    OT_TYPE ot[8]{};
    ClearOTagR(ot, 8);
    // World backdrop (200, 200, 200)
    EmitBattleFlatQuadToOt(&ot[7], 0, 320, 0, 240, 200U, 200U, 200U);
    // AddPrim prepends, so emit later-drawn primitives first into ot[target_bucket].
    // Drawn last: opaque green indicator on top of right edge of subtractive quad
    EmitBattleFlatQuadToOt(&ot[target_bucket], 180, 210, 90, 130, 20U, 220U, 20U);
    // Drawn third: untextured ABR=2 subtractive tile over world
    EmitSemiTile(&ot[target_bucket], 220, 80, 280, 160, 120U, 120U, 120U, 2);
    // Drawn second: textured ABR=2 sprite overlapping prior UI panel and raw world
    EmitTexturedSubQuad(&ot[target_bucket], 60, 90, 180, 150);
    // Drawn first: opaque UI panel (160, 160, 160)
    EmitBattleFlatQuadToOt(&ot[target_bucket], 20, 120, 80, 160, 160U, 160U, 160U);

    s_test_ot_buckets.valid = true;
    for (std::size_t i = 0; i < 8U; ++i)
    {
        s_test_ot_buckets.heads[i] = &ot[i];
    }
    DrawOTag(ot + 7);
    int cap_w = 0;
    int cap_h = 0;
    unsigned char* raw = platform::gfx::AllocCapturedCompositeFrame(cap_w, cap_h);
    CHECK((raw != nullptr && cap_w == 320 && cap_h == 240));
    if (raw != nullptr && cap_w == 320 && cap_h == 240)
    {
        const auto px_at = [&](int x, int y)
        {
            const auto off = GridIdx(x, y, cap_w) * 3U;
            return std::array<int, 3>{raw[off], raw[off + 1U], raw[off + 2U]};
        };
        const auto world_bg = px_at(10, 10);
        const auto ui_only = px_at(40, 120);
        const auto sub_over_ui = px_at(80, 120);
        const auto sub_opaque_blue = px_at(150, 120);
        const auto sub_untex = px_at(250, 120);
        const auto top_green = px_at(195, 110);
        CHECK(world_bg[0] >= 180);
        CHECK((ui_only[0] >= 140 && ui_only[0] <= 180));
        CHECK((sub_over_ui[0] < 90 && sub_over_ui[1] < 90 && sub_over_ui[2] < 90));
        CHECK((sub_opaque_blue[2] >= 185 && sub_opaque_blue[0] <= 48 && sub_opaque_blue[1] <= 48));
        CHECK((sub_untex[0] < 110 && sub_untex[1] < 110 && sub_untex[2] < 110));
        CHECK((top_green[1] >= 180 && top_green[0] <= 50 && top_green[2] <= 50));
        std::free(raw);
    }
}

} // namespace

void TestIsolatedOverlayTexturedSubtractive()
{
    BeginCanvas(1U);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1U;
    PutDrawEnv(&draw);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, 240);
    PutDispEnv(&disp);
    SetDispMask(1);
    DrawSync(0);
    UploadOverlaySubTexture();
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::Fxaa));
    platform::gfx::SetLayerIsolationDebugMode(platform::gfx::LayerIsolationDebugMode::Composite);
    psx::SetOrderingTableBuckets(&QueryTestOtBuckets);
    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(root) - 6;
        });
    VerifyOverlaySubBucket(1);
    VerifyOverlaySubBucket(0);
    psx::SetOrderingTableWorldEnd(nullptr);
    psx::SetOrderingTableBuckets(nullptr);
    platform::gfx::SetLayerIsolationDebugMode(platform::gfx::LayerIsolationDebugMode::Composite);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    platform::gfx::KeepWidescreenOverscan(false);
}

void CheckSceneDepthMrtReuse()
{
    BeginCanvas(2U);
    platform::gfx::SetWidescreenExtraCols(0);
    g_field_environment = MakeFieldEnv(SceneOutdoor, 1U);
    platform::gfx::SetSceneLighting(2, 1);
    platform::gfx::SetFieldEffects({.day_night_cycle = 8, .weather = 2});
    DrawLightScene(true, 100, 0);
    const auto& gpu = platform::gfx::detail::ActiveGPU();
    CHECK(gpu.targets.scene_depth_mrt_supported);
    const auto fmt = gpu.targets.scene_depth_format;
    CHECK((fmt == SDL_GPU_TEXTUREFORMAT_R32_FLOAT || fmt == SDL_GPU_TEXTUREFORMAT_R16_FLOAT ||
           fmt == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT));
    const auto& depth_slot =
        platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::SceneDepth);
    SDL_GPUTexture* first_tex = depth_slot.target.Get();
    CHECK(first_tex != nullptr);
    DrawLightScene(true, 110, 0);
    CHECK(depth_slot.target.Get() == first_tex);
    platform::gfx::SetRenderAtmosphereOverride({.fog_density = 0.08F});
    DrawLightScene(true, 110, 0);
    CHECK(depth_slot.target.Get() == first_tex);
    platform::gfx::ClearRenderAtmosphereOverride();
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetSceneLighting(0, 0);
}

void CheckModernAtmosphereModes()
{
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    g_field_environment = MakeFieldEnv(SceneOutdoor, 1U);
    platform::gfx::SetSceneLighting(1, 0);
    platform::gfx::SetFieldEffects({});
    DrawLightScene(false, 100, 0);
    const auto baseline = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    for (int time_mode : {8, 9, 10})
    {
        platform::gfx::SetFieldEffects({.day_night_cycle = time_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    for (int weather_mode : {5, 6, 7, 8})
    {
        platform::gfx::SetFieldEffects({.weather = weather_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    for (int grade_mode : {5, 6, 7, 8})
    {
        platform::gfx::SetFieldEffects({.color_grade = grade_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void CheckKhronosTonemapCmaa2AndCas()
{
    const auto black = platform::gfx::TonemapKhronosPbrNeutral({0.0F, 0.0F, 0.0F}, 1.0F);
    CHECK((black[0] == 0.0F && black[1] == 0.0F && black[2] == 0.0F));
    const auto bright = platform::gfx::TonemapKhronosPbrNeutral({4.0F, 2.0F, 1.0F}, 1.0F);
    CHECK((bright[0] <= 1.0F && bright[0] > bright[1] && bright[1] > bright[2]));
    const auto hdr = platform::gfx::TonemapKhronosPbrNeutral({4.0F, 2.0F, 1.0F}, 5.0F);
    CHECK((hdr[0] > 1.0F && hdr[0] <= 5.0F));

    BeginCanvas(2U);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetSceneLighting(1, 0);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    DrawLightScene(true, 100, 0);
    const auto aa_off = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::Cmaa2));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Cas));
    DrawLightScene(true, 100, 0);
    const auto aa_cmaa2 = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((!aa_cmaa2.empty() && aa_cmaa2 != aa_off));
    CHECK(platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::Cmaa2Edge).pipe.Get() !=
          nullptr);
    CHECK(platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::Cmaa2Blend).pipe.Get() !=
          nullptr);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::FourThree));
}

void CheckUltrawideBackdropWings()
{
    BeginCanvas(1U);
    constexpr int kExtraCols = 53;
    constexpr int kOutW = 320 + (2 * kExtraCols);
    platform::gfx::SetWidescreenExtraCols(kExtraCols);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, 240);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    SetDispMask(1);
    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    EmitBattleFlatQuadToOt(&layers[1], 0, 320, 40, 120, 60, 100, 180);
    EmitBattleFlatQuadToOt(&layers[1], 0, 320, 0, 240, 0, 0, 0);
    DrawOTag(&layers[1]);
    DrawSync(0);
    const auto frame = CapturePresentVec(kOutW, 240);
    const auto left_off = GridIdx(10, 80, kOutW) * 3U;
    const auto right_off = GridIdx(kOutW - 10, 80, kOutW) * 3U;
    CHECK((frame[left_off + 2U] > 120U && frame[left_off] > 30U));
    CHECK((frame[right_off + 2U] > 120U && frame[right_off] > 30U));
    platform::gfx::SetWidescreenExtraCols(0);
}

void TestModernShadersAndSceneDepth()
{
    const FieldEnvironment prev_env = g_field_environment;
    CheckSceneDepthMrtReuse();
    CheckModernAtmosphereModes();
    CheckKhronosTonemapCmaa2AndCas();
    CheckUltrawideBackdropWings();
    g_field_environment = prev_env;
}

void TestShaderHotReloadAtomicSwap()
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3_shader_hot_reload_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    platform::gfx::SetShaderOverrideDirectory(dir);
    const std::size_t gen_before = platform::gfx::ShaderReloadGeneration();
    const platform::gfx::ShaderReloadResult ok_res = platform::gfx::ReloadShaders();
    CHECK(ok_res.ok);
    CHECK(platform::gfx::ShaderReloadGeneration() == gen_before + 1U);

    // Corrupt override SPIR-V must fail cleanly and preserve the active generation/pipelines.
    const std::filesystem::path bad_spv = dir / "psx.frag.spv";
    if (std::FILE* fp = std::fopen(bad_spv.string().c_str(), "wb"))
    {
        const std::array<std::uint8_t, 8> garbage{{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U}};
        (void)std::fwrite(garbage.data(), 1U, garbage.size(), fp);
        std::fclose(fp);
    }
    const std::size_t gen_mid = platform::gfx::ShaderReloadGeneration();
    const platform::gfx::ShaderReloadResult bad_res = platform::gfx::ReloadShaders();
    CHECK(!bad_res.ok);
    CHECK(!bad_res.error.empty());
    CHECK(platform::gfx::ShaderReloadGeneration() == gen_mid);

    platform::gfx::SetShaderOverrideDirectory({});
    std::filesystem::remove_all(dir, ec);
}

struct SimdTier
{
    bool supported;
    core::CPUFeatureSet features;
    const char* vram_name;
    const char* yuv_name;
    const char* tex_name;
};

struct SimdParityInputs
{
    std::vector<std::uint16_t> all_words;
    std::vector<std::uint8_t> rgba_ref;
    std::vector<std::uint8_t> back_ref;
    std::vector<std::uint8_t> sweep;
    std::vector<std::uint8_t> sref;
    std::vector<std::uint16_t> vram;
    std::uint16_t clut = 0U;
};

SimdParityInputs MakeSimdParityInputs()
{
    SimdParityInputs in;
    in.all_words.resize(65536U);
    for (std::size_t i = 0; i < in.all_words.size(); ++i)
    {
        in.all_words[i] = static_cast<std::uint16_t>(i);
    }
    in.rgba_ref.resize(in.all_words.size() * 4U);
    platform::gfx::detail::ConvertRgb5551ToRgbaScalar(in.all_words.data(), in.rgba_ref.data(),
                                                      in.all_words.size());
    in.back_ref.resize(in.all_words.size() * 2U);
    platform::gfx::detail::ConvertRgbaToRgb5551Le16Scalar(in.rgba_ref.data(), in.back_ref.data(),
                                                          in.all_words.size());
    in.sweep.resize(std::size_t{512U} * 4U);
    for (std::size_t i = 0; i < 512U; ++i)
    {
        const auto c = static_cast<std::uint8_t>(i & 0xFFU);
        in.sweep[i * 4U] = c;
        in.sweep[(i * 4U) + 1U] = static_cast<std::uint8_t>(255U - c);
        in.sweep[(i * 4U) + 2U] = static_cast<std::uint8_t>(((c * 7U) + 3U) & 0xFFU);
        in.sweep[(i * 4U) + 3U] = i >= 256U ? 128U : 127U;
    }
    in.sref.resize(std::size_t{512U} * 2U);
    platform::gfx::detail::ConvertRgbaToRgb5551Le16Scalar(in.sweep.data(), in.sref.data(), 512U);
    in.vram.resize(std::size_t{1024U} * 512U);
    std::uint32_t vram_rng = 0xCAFEBABEU;
    for (std::size_t i = 0; i < in.vram.size(); ++i)
    {
        vram_rng = (vram_rng * 1664525U) + 1013904223U;
        in.vram[i] = (i % 13U == 0U) ? 0U : static_cast<std::uint16_t>(vram_rng >> 16U);
    }
    in.clut = static_cast<std::uint16_t>((480U << 6U) | 2U);
    return in;
}

void CheckYuvSimdTierParity()
{
#if defined(ENGINE_MOD_STORE_HTTP)
    std::uint32_t rng = 0x12345678U;
    auto next_byte = [&]() -> std::uint8_t
    {
        rng = (rng * 1664525U) + 1013904223U;
        return static_cast<std::uint8_t>(rng >> 24U);
    };
    constexpr std::array<std::uint8_t, 6> kExtremes{{0U, 16U, 128U, 235U, 240U, 255U}};
    for (auto [w, h] : {std::pair{2, 2}, std::pair{6, 4}, std::pair{14, 6}, std::pair{16, 4},
                        std::pair{18, 6}, std::pair{32, 4}, std::pair{34, 6}, std::pair{64, 32}})
    {
        const int y_stride = w + 3;
        const int c_stride = (w / 2) + 2;
        std::vector<std::uint8_t> y(static_cast<std::size_t>(y_stride * h));
        std::vector<std::uint8_t> cb(static_cast<std::size_t>(c_stride * (h / 2)));
        std::vector<std::uint8_t> cr(static_cast<std::size_t>(c_stride * (h / 2)));
        for (std::size_t i = 0; i < y.size(); ++i)
        {
            y[i] = i < 12U ? kExtremes[i % kExtremes.size()] : next_byte();
        }
        for (std::size_t i = 0; i < cb.size(); ++i)
        {
            cb[i] = i < 6U ? kExtremes[i] : next_byte();
            cr[i] = i < 6U ? kExtremes[5U - i] : next_byte();
        }
        const int dst_stride = (w * 4) + 8;
        std::vector<std::uint8_t> ref(static_cast<std::size_t>(dst_stride * h), 0xAAU);
        std::vector<std::uint8_t> simd(static_cast<std::size_t>(dst_stride * h), 0xAAU);
        platform::media::ConvertYuv420ToRgbaScalar(y.data(), y_stride, cb.data(), cr.data(),
                                                   c_stride, w, h, ref.data(), dst_stride);
        platform::media::ConvertYuv420ToRgba(y.data(), y_stride, cb.data(), cr.data(), c_stride, w,
                                             h, simd.data(), dst_stride);
        CHECK(simd == ref);
    }
#endif
}

void CheckDecodeRegionSimdTierParity(const SimdParityInputs& in)
{
    for (int bpp : {0, 1, 2})
    {
        for (int w : {1, 3, 7, 8, 15, 16, 17, 31, 32, 33, 64, 256})
        {
            for (int u0 : {0, 1, 2, 3})
            {
                constexpr int kH = 5;
                std::vector<std::uint32_t> ref(static_cast<std::size_t>(w * kH), 0xDEADBEEFU);
                std::vector<std::uint32_t> simd(static_cast<std::size_t>(w * kH), 0xDEADBEEFU);
                platform::gfx::DecodePsxRegionToRgbaScalar(in.vram, 128, 64, bpp, in.clut, u0, 10,
                                                           w, kH, ref);
                platform::gfx::DecodePsxRegionToRgba(in.vram, 128, 64, bpp, in.clut, u0, 10, w, kH,
                                                     simd);
                CHECK(simd == ref);
            }
        }
        std::vector<std::uint32_t> ref(std::size_t{48U} * 4U);
        std::vector<std::uint32_t> simd(std::size_t{48U} * 4U);
        platform::gfx::DecodePsxRegionToRgbaScalar(in.vram, 1020, 510, bpp, in.clut, 0, 0, 48, 4,
                                                   ref);
        platform::gfx::DecodePsxRegionToRgba(in.vram, 1020, 510, bpp, in.clut, 0, 0, 48, 4, simd);
        CHECK(simd == ref);
    }
}

void CheckSimdTierParity(const SimdTier& tier, const SimdParityInputs& in)
{
    core::SetCPUFeatures(tier.features);
    CHECK(std::strcmp(platform::gfx::detail::ActiveVRAMSimdName(), tier.vram_name) == 0);
#if defined(ENGINE_MOD_STORE_HTTP)
    CHECK(std::strcmp(platform::media::ActiveYuvSimdName(), tier.yuv_name) == 0);
#else
    (void)tier.yuv_name;
#endif
    CHECK(std::strcmp(platform::gfx::ActiveTexDecodeSimdName(), tier.tex_name) == 0);

    std::vector<std::uint8_t> rgba_simd(in.all_words.size() * 4U);
    platform::gfx::detail::ConvertRgb5551ToRgba(in.all_words.data(), rgba_simd.data(),
                                                in.all_words.size());
    CHECK(rgba_simd == in.rgba_ref);
    std::vector<std::uint8_t> back_simd(in.all_words.size() * 2U);
    platform::gfx::detail::ConvertRgbaToRgb5551Le16(in.rgba_ref.data(), back_simd.data(),
                                                    in.all_words.size());
    CHECK(back_simd == in.back_ref);
    std::vector<std::uint8_t> ssimd(std::size_t{512U} * 2U);
    platform::gfx::detail::ConvertRgbaToRgb5551Le16(in.sweep.data(), ssimd.data(), 512U);
    CHECK(ssimd == in.sref);
    for (std::size_t n : {0U, 1U, 2U, 3U, 7U, 8U, 15U, 16U, 17U, 31U, 32U, 33U, 64U})
    {
        std::vector<std::uint8_t> r1((n * 4U) + 1U);
        std::vector<std::uint8_t> s1((n * 4U) + 1U);
        platform::gfx::detail::ConvertRgb5551ToRgbaScalar(in.all_words.data() + 1U, r1.data() + 1U,
                                                          n);
        platform::gfx::detail::ConvertRgb5551ToRgba(in.all_words.data() + 1U, s1.data() + 1U, n);
        CHECK(s1 == r1);
        std::vector<std::uint8_t> r2((n * 2U) + 1U);
        std::vector<std::uint8_t> s2((n * 2U) + 1U);
        platform::gfx::detail::ConvertRgbaToRgb5551Le16Scalar(in.sweep.data() + 4U, r2.data() + 1U,
                                                              n);
        platform::gfx::detail::ConvertRgbaToRgb5551Le16(in.sweep.data() + 4U, s2.data() + 1U, n);
        CHECK(s2 == r2);
    }
    CheckYuvSimdTierParity();
    CheckDecodeRegionSimdTierParity(in);
}

void TestRuntimeSimdParity()
{
    const core::CPUFeatureSet saved = core::CPUFeatures();
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
    const std::array<SimdTier, 4> tiers = {{
        {true, {}, "scalar", "scalar", "scalar"},
        {saved.sse2, {.sse2 = true}, "sse2", "scalar", "sse2"},
        {saved.sse2 && saved.sse4_1, {.sse2 = true, .sse4_1 = true}, "sse2", "sse4.1", "sse4.1"},
        {saved.sse2 && saved.sse4_1 && saved.avx2,
         {.sse2 = true, .sse4_1 = true, .avx2 = true},
         "avx2",
         "avx2",
         "avx2"},
    }};
#elif defined(__ARM_NEON)
    const std::array<SimdTier, 2> tiers = {{
        {true, {}, "scalar", "scalar", "scalar"},
        {saved.neon, {.neon = true}, "neon", "neon", "neon"},
    }};
#else
    const std::array<SimdTier, 1> tiers = {{
        {true, {}, "scalar", "scalar", "scalar"},
    }};
#endif
    const SimdParityInputs in = MakeSimdParityInputs();
    for (const SimdTier& tier : tiers)
    {
        if (tier.supported)
        {
            CheckSimdTierParity(tier, in);
        }
    }
    core::SetCPUFeatures(saved);
}

} // namespace psx::test
