#include "engine/core/math/math.h"
#include "engine/platform/os/cpu.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/mpeg1.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/sdl/scene_lights.h"
#include "engine/platform/video/shader_contracts.h"
#include "engine/platform/video/shader_hot_reload.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "gpu_conformance_test_common.h"
#include "psx/gpu/precision.h"
#include "psx/gpu/scene.h"
#include "psx/gpu/video.h"
#include "psx/kernel/vsync.h"
#include "psx/psyq/libgpu.h"
#include "psx/psyq/libgte.h"
#include "psx/psyq/precision.h"

#include <algorithm>
#include <array>
#include <bit>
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
    // Warm sky light must preserve the cool channel of pigmented greens.
    auto* leaf = AllocPrim<TILE>();
    SetTile(leaf);
    setRGB0(leaf, 115, 178, 38);
    setXY0(leaf, 80, 100);
    setWH(leaf, 24, 16);
    g_field_environment = MakeFieldEnv(SceneRoad, 0);
    platform::gfx::SetFieldEffects({.day_night_cycle = 7});
    DrawLightScene(false, 100, 0, {}, {leaf});
    const auto leaves = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto grass = GridIdx(90, 108, kSwapBufferWidth) * 3U;
    CHECK(leaves.at(grass + 1U) > leaves.at(grass));
    CHECK(leaves.at(grass + 2U) > 0);
    platform::gfx::SetFieldEffects({.color_grade = 5});
    DrawLightScene(false);
    const auto film = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto edge = GridIdx(5, 12, kSwapBufferWidth) * 3U;
    const auto middle = GridIdx(145, 117, kSwapBufferWidth) * 3U;
    CHECK(film.at(edge + 1U) < film.at(middle + 1U));
    CHECK(film.at(ui_pixel) == noon.at(ui_pixel));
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
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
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

    // A graph register reset and a secondary table can precede the next
    // world draw while this same page is still on screen.
    for (int tick = 0; tick < 8; ++tick)
    {
        ConsumeOneVBlank();
    }
    ResetGraph(3);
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
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void DrawDeferredActorOt(DRAWENV& initial)
{
    PutDrawEnv(&initial);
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
    for (int i = 0; i < 6; ++i)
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
    DRAWENV initial{};
    SetDefDrawEnv(&initial, 640, 0, 128, 128);
    DrawDeferredActorOt(initial);
    ShowBuffer(0);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) < unlit.at(feet));

    // A valid but stale page at OT entry must not receive the new world's attachments.
    const auto& pages = platform::gfx::detail::ActiveGPU().present.pages;
    const auto other_frame = pages[1].environment.frame;
    ++g_field_environment.frame;
    SetDefDrawEnv(&initial, 0, kSwapBufferHeight, kSwapBufferWidth, kSwapBufferHeight);
    DrawDeferredActorOt(initial);
    CHECK(pages[1].environment.frame == other_frame);
    CHECK(pages[0].environment.frame == g_field_environment.frame);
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
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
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

    // Variable 2..4 VBlank stride is accepted in Smooth/Fluid mode (dt in [2, 4]) while
    // Standard mode strictly requires dt == 2 and Smooth rejects dt >= 5.
    {
        constexpr int kPageHeight = 240;
        const auto begin_with_stride = [](int page, int vblank_stride, bool continuous)
        {
            for (int i = 2; i < vblank_stride; ++i)
            {
                ConsumeOneVBlank();
            }
            platform::gfx::QueueFieldMotion(VSyncCount(), continuous);
            ConsumeOneVBlank();
            ConsumeOneVBlank();
            DISPENV display{};
            SetDefDispEnv(&display, 0, kPageHeight - page, 320, kPageHeight);
            PutDispEnv(&display);
            DRAWENV draw{};
            SetDefDrawEnv(&draw, 0, page, 320, kPageHeight);
            draw.isbg = 1;
            PutDrawEnv(&draw);
        };
        for (const int stride : {3, 4})
        {
            BeginCanvas(1U);
            platform::gfx::SetMotionInterpolationMode(
                static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
            begin_with_stride(0, 2, false);
            begin_with_stride(kPageHeight, stride, true);
            const auto& motion = platform::gfx::detail::ActiveGPU().motion_state.motion;
            CHECK(motion.rendering);
            CHECK(motion.fractional.valid);
        }
        BeginCanvas(1U);
        platform::gfx::SetMotionInterpolationMode(
            static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
        begin_with_stride(0, 2, false);
        begin_with_stride(kPageHeight, 5, true);
        CHECK(!platform::gfx::detail::ActiveGPU().motion_state.motion.rendering);

        BeginCanvas(1U);
        platform::gfx::SetMotionInterpolationMode(
            static_cast<int>(platform::gfx::MotionInterpolationMode::Standard));
        begin_with_stride(0, 2, false);
        begin_with_stride(kPageHeight, 3, true);
        CHECK(!platform::gfx::detail::ActiveGPU().motion_state.motion.rendering);
        platform::gfx::SetMotionInterpolationMode(0);
    }
    platform::gfx::SetInternalResolution(1U);
}

void TestInternalResNoOpDoesNotRebuild()
{
    BeginCanvas(2U);
    // A cold target can relocate an earlier pass on headless Vulkan. The frame must
    // follow the new command buffer across allocation, but stay batched on a hit.
    namespace gpu = platform::gfx::detail;
    gpu::PostPassResource source{};
    gpu::PostPassResource target{};
    auto* tex = gpu::EnsurePostTarget(source, 8U, 8U);
    CHECK(tex != nullptr);
    if (tex == nullptr)
    {
        return;
    }
    gpu::FillTargetRect(tex, 8U, 8U, {0, 0, 8, 8}, 48U, 96U, 144U);
    const auto frame = gpu::AcquireCmd();
    SDL_GPUCommandBuffer* before = frame;
    CHECK(before != nullptr);
    auto* other = gpu::EnsurePostTarget(target, 4U, 4U);
    CHECK(other != nullptr);
    SDL_GPUCommandBuffer* after = frame;
    CHECK((after != before) == !gpu::ActiveGPU().res.window_claim);
    CHECK(after == gpu::ActiveGPU().res.cmd);
    CHECK(gpu::EnsurePostTarget(target, 4U, 4U) == other);
    CHECK(after == gpu::ActiveGPU().res.cmd);
    std::array<std::uint8_t, 4> pixel{};
    CHECK(gpu::DownloadTextureRegion(tex, 2, 2, 1, 1, pixel.data()));
    CHECK(pixel[0] == 48U);
    CHECK(pixel[1] == 96U);
    CHECK(pixel[2] == 144U);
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

void CheckFishingGaugeCoverage()
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(0);
    // The fishing panel has a transparent skirt below its opaque rim.
    constexpr int kSize = 8;
    alignas(std::uint32_t) std::array<std::uint16_t, kSize * kSize> texels{};
    std::fill_n(texels.begin(), texels.size() / 2U, Rgb5551(24U, 22U, 16U));
    RECT rect{kTexPageX, kTexPageY, kSize, kSize};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(texels.data()));
    g_field_environment = MakeFieldEnv(SceneWater, 1U);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    (void)AddTestTile(&ot[1], 0, 0, 320, 240, 160, 160, 160);
    auto* gauge = AllocPrim<SPRT>();
    SetSprt(gauge);
    SetShadeTex(gauge, 1);
    gauge->x0 = 100;
    gauge->y0 = 200;
    gauge->w = gauge->h = kSize;
    gauge->u0 = gauge->v0 = 0;
    AddPrim(ot.data(), gauge);
    auto* mode = AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, GetTPage(2, 0, kTexPageX, kTexPageY), nullptr);
    AddPrim(ot.data(), mode);
    platform::gfx::SetFieldEffects({.day_night_cycle = 4});
    DrawWorldOt(&ot[1], nullptr);
    const auto night = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetFieldEffects({});
    const auto plain = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto rim = GridIdx(104, 202, kSwapBufferWidth) * 3U;
    const auto hole = GridIdx(104, 206, kSwapBufferWidth) * 3U;
    const auto bank = GridIdx(114, 206, kSwapBufferWidth) * 3U;
    CHECK(night.at(bank) < plain.at(bank));
    CHECK(plain.at(rim) > plain.at(hole));
    CHECK(night.at(rim) == plain.at(rim));
    CHECK(night.at(hole) < plain.at(hole));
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

    // A bright additive cell spans both the caster and its contact patch.
    // The mask and the unlit green channel must survive both ordering layers.
    platform::gfx::SetSceneLighting(0, 2, {.shadow_strength = 140, .modern_shadows = true});
    for (const std::size_t layer : {1UZ, 0UZ})
    {
        CAPTURE(layer);
        ClearOTagR(ot.data(), 2);
        (void)AddTestTile(&ot[layer], 170, 86, 38, 48, 240, 0, 0, true);
        auto* mode = AllocPrim<DR_MODE>();
        SetDrawMode(mode, 0, 0, GetTPage(0, 1, 320, 256), nullptr);
        AddPrim(&ot[layer], mode);
        const auto* body = AddTestTile(&ot[1], 180, 90, 12, 24, 200, 200, 200);
        (void)AddTestTile(&ot[1], 0, 0, 320, 240, 48, 96, 128);
        DrawWorldOt(&ot[1], &body->r0);
        const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(lit.at(feet) > unlit.at(feet));
        CHECK(lit.at(feet + 1U) < unlit.at(feet + 1U));
        namespace gpu = platform::gfx::detail;
        const auto& mask = gpu::PostPass(gpu::PostSlot::LightMask);
        std::array<std::uint8_t, 4 * gpu::kRgbaBytesPerPixel> samples{};
        CHECK(gpu::DownloadTextureRegion(mask.target.Get(), 186, 112, 1, 4, samples.data()));
        CHECK(samples[3] >= 26U);
        CHECK(samples[3] < 230U);
        CHECK(samples.back() == 255U);
    }
    platform::gfx::SetSceneLighting(0, 0);
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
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

void CheckWideSceneRestore(int extra)
{
    // Canonical VRAM has no side columns. The loaded frame must own both
    // wings before the first ordering table arrives, including an opaque HUD.
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(0);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    const int width = kSwapBufferWidth + 2 * extra;
    (void)AddTestTile(ot.data(), 115, 116, 90, 8, 248, 248, 248, false);
    (void)AddTestTile(&ot[1], -extra, 0, extra, kSwapBufferHeight, 216, 72, 32, false);
    (void)AddTestTile(&ot[1], kSwapBufferWidth, 0, extra, kSwapBufferHeight, 32, 96, 216, false);
    (void)AddTestTile(&ot[1], 0, 0, kSwapBufferWidth, kSwapBufferHeight, 64, 96, 128, false);
    DrawWorldOt(&ot[1], nullptr);
    const auto reference = CapturePresentVec(width, kSwapBufferHeight);
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    std::vector<std::uint8_t> scene;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram, gpu));
    platform::gfx::HostVideo().CaptureScene(scene);
    CHECK(!scene.empty());
    CHECK(platform::gfx::RestoreVRAMAndGPUSnapshot(vram, gpu));
    const auto plain = CapturePresentVec(width, kSwapBufferHeight);
    if (!scene.empty())
    {
        platform::gfx::HostVideo().RestoreScene(std::span(scene).first(scene.size() - 1));
        CHECK(CapturePresentVec(width, kSwapBufferHeight) == plain);
    }
    platform::gfx::HostVideo().RestoreScene(scene);
    const auto loaded = CapturePresentVec(width, kSwapBufferHeight);
    for (const int x : {extra / 2, width / 2, width - 1 - extra / 2})
    {
        const auto offset = GridIdx(x, 120, width) * 3U;
        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            CHECK(std::abs(loaded.at(offset + channel) - reference.at(offset + channel)) <= 1);
        }
    }
    CHECK(loaded.at(GridIdx(extra / 2, 120, width) * 3U) > 160U);
    CHECK(loaded.at(GridIdx(width - 1 - extra / 2, 120, width) * 3U + 2U) > 160U);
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
    CheckWideSceneRestore(kExtra);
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
    namespace gpu = platform::gfx::detail;
    const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    constexpr int kFeetX = 186;
    constexpr int kFeetY = 115;
    const auto feet_pixel = GridIdx(kFeetX, kFeetY, kSwapBufferWidth) * 3U;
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
    // A stale UI tag on the destination page would suppress the copied contact shadow.
    const auto& aux = gpu::PostPass(gpu::PostSlot::SurfaceAux);
    constexpr std::array<std::uint8_t, 4> kUiTag{platform::gfx::kSurfaceFlagUi, 0, 0, 255};
    Uint32 offset = 0;
    auto* tag = gpu::MapUploadTransfer(kUiTag.size(), offset);
    CHECK(tag != nullptr);
    if (tag)
    {
        std::ranges::copy(kUiTag, tag);
        auto& res = gpu::ActiveGPU().res;
        SDL_UnmapGPUTransferBuffer(res.device.get(), res.upload_transfer.Get());
        CHECK((aux.target &&
               gpu::UploadTransferToTexture(aux.target.Get(), offset, 1,
                                            {kFeetX, kSwapBufferHeight + kFeetY, 1, 1})));
    }
    RECT copy_src{0, 0, kSwapBufferWidth, kSwapBufferHeight};
    auto& pages = platform::gfx::HostVideo().Pages();
    pages.Submit(0);
    MoveImage(&copy_src, 0, kSwapBufferHeight);
    CHECK(pages.At(kSwapBufferHeight) == pages.At(0));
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
    CheckFishingGaugeCoverage();
    g_field_environment = MakeFieldEnv(SceneCamp, 64U);
    TestOverlayFadePreservesShaders();
    TestWideFadeWingsPreserveEffects();
    TestWorldDimAndMoveImagePreserveShaders();
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFieldEffects({});
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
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
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
    g_field_environment = prev_env;
}

void CheckBattleSpellWash()
{
    const FieldEnvironment saved = g_field_environment;
    g_field_environment = MakeFieldEnv(SceneOutdoorBattle, 1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    auto render = [](bool details, bool effects, bool reduced, int width = kSwapBufferWidth)
    {
        BeginCanvas(2U);
        platform::gfx::SetSceneLighting(
            0, 0, {.spell_impact_fx = effects ? 1 : 0, .diorama_details = details});
        platform::gfx::SetFlashReduction(reduced);
        // Chill mirrors the panel horizontally and puts the hot corners at 1 and 2.
        auto* wash = AllocPrim<POLY_G4>();
        SetPolyG4(wash);
        SetSemiTrans(wash, 1);
        setRGB0(wash, 28, 28, 28);
        setRGB1(wash, 224, 224, 224);
        setRGB2(wash, 224, 224, 224);
        setRGB3(wash, 28, 28, 28);
        const auto right = static_cast<std::int16_t>(width - 1);
        setXY4(wash, right, 0, 0, 0, right, 239, 0, 239);
        DrawLightScene(false, 100, 0, {}, {wash, GetTPage(0, 1, 320, 256)});
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto original = render(false, false, false);
    const auto vram = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
    CHECK((render(true, false, false) == original));
    const auto soft = render(true, true, false);
    CHECK((render(false, true, false) == soft));
    CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == vram);
    const auto reduced = render(true, true, true);
    CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == vram);
    const auto red = GridIdx(12, 12, kSwapBufferWidth) * 3U;
    CHECK(reduced.at(red) < soft.at(red));
    CHECK(soft.at(red) < original.at(red));
    // Traditional presentation uses the peak across all four corners. A wash
    // reduced at the source must leave the global HUD damping inactive.
    const auto& present = platform::gfx::detail::ActiveGPU().present;
    CHECK(present.frame_flash_peak == 0.0F);
    CHECK((render(false, true, true) == reduced));
    CHECK(present.frame_flash_peak == 0.0F);
    CHECK((render(false, false, true) == original));
    CHECK(present.frame_flash_peak == doctest::Approx(224.0F / 255.0F));
    // Thunder Clap uses the same additive ground fans as Jolt.
    const auto fan = [](std::uint16_t module)
    {
        BeginCanvas(2U);
        g_field_environment.active_bmagic_id = module;
        platform::gfx::SetSceneLighting(0, 0, {.spell_impact_fx = 1, .diorama_details = true});
        platform::gfx::SetFlashReduction(true);
        auto* flash = AllocPrim<POLY_G3>();
        SetPolyG3(flash);
        SetSemiTrans(flash, 1);
        setRGB0(flash, 128, 128, 96);
        setRGB1(flash, 1, 1, 1);
        setRGB2(flash, 1, 1, 1);
        setXY3(flash, 10, 10, 74, 10, 10, 74);
        DrawLightScene(false, 100, 0, {}, {flash, GetTPage(0, 1, 320, 256)});
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(red);
    };
    const auto jolt = fan(0x183U);
    CHECK(fan(0x1A5U) == jolt);
    CHECK(fan(0U) > jolt);
    // Thunder Strike draws two additive panels in front of the world on the UI layer.
    const auto split = [](int strength, bool reduce, std::int16_t right = 319)
    {
        BeginCanvas(2U);
        platform::gfx::SetSceneLighting(0, 0,
                                        {.spell_impact_fx = strength, .diorama_details = true});
        platform::gfx::SetFlashReduction(reduce);
        DRAWENV draw{};
        SetDefDrawEnv(&draw, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
        draw.isbg = 1;
        PutDrawEnv(&draw);
        ShowBuffer(0);
        std::array<std::uint64_t, 2> ot{};
        ClearOTagR(ot.data(), 2);
        for (const bool lower : {false, true})
        {
            auto* panel = AllocPrim<POLY_G4>();
            SetPolyG4(panel);
            SetSemiTrans(panel, 1);
            const std::int16_t top = lower ? 120 : 0;
            const std::int16_t bottom = lower ? 359 : 120;
            setXY4(panel, 0, top, right, top, 0, bottom, right, bottom);
            const std::uint8_t start = lower ? 64 : 128;
            const std::uint8_t end = lower ? 128 : 64;
            setRGB0(panel, start, start, start);
            setRGB1(panel, start, start, start);
            setRGB2(panel, end, end, end);
            setRGB3(panel, end, end, end);
            AddPrim(ot.data(), panel);
        }
        auto* mode = AllocPrim<DR_MODE>();
        SetDrawMode(mode, 0, 1, GetTPage(0, 1, 320, 256), nullptr);
        AddPrim(ot.data(), mode);
        psx::SetOrderingTableBuckets(
            [](const void* root, psx::OrderingTableBuckets* buckets)
            {
                buckets->heads[static_cast<std::size_t>(psx::DrawBucket::GameUI)] =
                    static_cast<const OT_TYPE*>(root) - 1;
                return true;
            });
        DrawWorldOt(&ot[1], nullptr);
        psx::SetOrderingTableBuckets(nullptr);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto full = split(0, false);
    const auto canonical = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
    const auto filtered = split(1, false);
    const auto dimmed = split(1, true);
    for (const int row : {60, 180})
    {
        const auto channel = GridIdx(100, row, kSwapBufferWidth) * 3U;
        CHECK(dimmed.at(channel) < filtered.at(channel));
        CHECK(filtered.at(channel) < full.at(channel));
    }
    CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == canonical);
    CHECK((split(1, false, 280) == split(0, false, 280)));
    const auto local = render(false, true, false, 80);
    CHECK((render(true, true, false, 80) == local));
    g_field_environment = MakeFieldEnv(SceneOutdoor, 1U);
    CHECK((render(true, true, false) == original));
    // UI alone over a blank field page must not start outdoor lighting or weather.
    (void)split(1, false);
    CHECK_FALSE(platform::gfx::detail::ActiveGPU().present.pages[0].light);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetFlashReduction(false);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
    g_field_environment = saved;
}

void TestSceneLighting()
{
    TestRadianceCascades();
    TestEffectLighting();
    TestSpellLighting();
    TestNightSpellLightingSmoothness();
    CheckBattleSpellWash();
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
        if (depth != 0.0F)
        {
            const float z = depth > 0.0F && kUs[i] != 0 ? depth * 2.0F : depth;
            q[i].projected = {static_cast<float>(kXs[i]), static_cast<float>(kYs[i]), z};
        }
    }
    constexpr std::array<std::uint16_t, 6> kIdx = {0, 1, 2, 2, 1, 3};
    platform::gfx::detail::CommitPrimitive(q, q.size(), kIdx.data(), kIdx.size(), true, false,
                                           tpage, 0U);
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
    CHECK(std::ranges::any_of(integer_frame, [](std::uint8_t channel) { return channel > 0U; }));
    CHECK((subpixel_ortho == integer_frame));
    // Lighting supplies depth even with precise geometry off. Only the UV mode changes.
    constexpr float kNearDepth = 256.0F;
    psx::SetPrecision(false, true);
    CHECK((RenderStripedQuadAtDepth(stripes, kScale, kNearDepth) == integer_frame));
    psx::SetPrecision(true);
    CHECK((RenderStripedQuadAtDepth(stripes, kScale, kNearDepth) != integer_frame));
    psx::SetPrecision(false);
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

void CheckProjectedBolt(SVECTOR& start, SVECTOR& end)
{
    // Jolt's Gouraud bolt uses two projected vertices. Every adjacent run shares its edge.
    auto* bolt = AllocPrim<LINE_G2>();
    SetLineG2(bolt);
    setRGB0(bolt, 32, 32, 64);
    setRGB1(bolt, 80, 80, 192);
    int32_t p = 0;
    int32_t flag = 0;
    PsxPrecision_RotTransPers(&start, reinterpret_cast<int32_t*>(&bolt->x0), &p, &flag);
    PsxPrecision_RotTransPers(&end, reinterpret_cast<int32_t*>(&bolt->x1), &p, &flag);
    Draw_SetAreaStart(0, 0);
    Draw_SetAreaEnd(319, 239);
    const auto* packet = reinterpret_cast<const std::uint32_t*>(&bolt->r0);
    const auto& batch = platform::gfx::detail::ActiveGPU().batch;
    Draw_ResetBuffer();
    (void)Draw_PushPrim(packet, 4, 0U);
    CHECK(batch.vertex_count > 4U);
    const auto& first = batch.vertices[0];
    CHECK(first.x == bolt->x0);
    CHECK(first.y == bolt->y0);
    CHECK(first.projected.depth == -1.0F);
    const auto& edge = batch.vertices[1].projected;
    CHECK(edge.x > first.projected.x);
    CHECK(std::abs((edge.y - first.projected.y) - (edge.x - first.projected.x) * 0.5F) < 0.0001F);
    CHECK(batch.vertices[1].projected.y == batch.vertices[4].projected.y);
    Draw_ResetBuffer();
    ++bolt->x1;
    (void)Draw_PushPrim(packet, 4, 0U);
    CHECK(batch.vertices[0].projected.depth == 0.0F);
    Draw_ResetBuffer();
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
    CheckProjectedBolt(v0, v3);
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

void CheckWidescreenCloudQuad()
{
    // At the edge of the Rhapala cloud only its diagonal spans the retail screen.
    auto* cloud = AllocPrim<POLY_FT4>();
    SetPolyFT4(cloud);
    SetSemiTrans(cloud, 1);
    setRGB0(cloud, 80, 80, 80);
    cloud->tpage = 0x3B;
    cloud->clut = 0x78CB;
    setUV4(cloud, 0, 160, 79, 160, 0, 239, 79, 239);
    setXY4(cloud, 227, 0, 465, 89, 14, 89, 259, 223);
    const auto* packet = reinterpret_cast<const std::uint32_t*>(&cloud->r0);
    const auto& batch = platform::gfx::detail::ActiveGPU().batch;
    Draw_ResetBuffer();
    (void)Draw_PushPrim(packet, 9, 0U);
    CHECK(batch.vertex_count == 4U);
    CHECK(batch.vertices[1].x == cloud->x1);
    CHECK(batch.vertices[2].x == cloud->x2);
    Draw_ResetBuffer();

    // A screen-aligned spell strip still covers both widescreen margins.
    setXY4(cloud, 0, 80, 320, 80, 0, 160, 320, 160);
    (void)Draw_PushPrim(packet, 9, 0U);
    CHECK(batch.vertex_count == 4U);
    CHECK(batch.vertices[0].x == -psx::WidescreenHostExtraCols());
    CHECK(batch.vertices[1].x == 320 + psx::WidescreenHostExtraCols());
    Draw_ResetBuffer();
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
    CheckWidescreenCloudQuad();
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
    const char* dir = core::os::GetEnv("TEST_GPU_MOTION_SHOTS");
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
                         std::uint8_t b, float packet_bias = 0.0F)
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
        xs[i] = static_cast<std::int16_t>(std::lround(px + packet_bias));
        ys[i] = static_cast<std::int16_t>(std::lround(py + packet_bias));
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
                   std::uint8_t r, std::uint8_t g, std::uint8_t b, OT_TYPE* layer = nullptr)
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
    if (layer)
    {
        AddPrim(layer, q);
    }
    else
    {
        SubmitPrim(q);
    }
}

void EmitFluidCameraRotationScene(int page_height, std::int16_t yaw)
{
    // The quads are relative to the orbit target. Moving the entire scene far from the
    // world origin must leave their screen positions unchanged throughout the turn.
    constexpr int kYraallX = 27135;
    constexpr unsigned kYraallY = 26624U;
    auto cam0 = MakeTestFieldCamera(0, 1U);
    cam0.x = kYraallX;
    cam0.y = kYraallY;
    auto cam1 = cam0;
    cam1.yaw = yaw;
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
    // The logical lighting mask uses integer XY. Its reciprocal depth must
    // describe the same rotated corners even when the color target is scaled.
    const auto check_mask = []()
    {
        const auto& frame = platform::gfx::detail::ActiveGPU().motion_state.motion.fractional;
        CHECK(frame.scratch_vertices.size() == frame.deltas.size());
        if (frame.scratch_vertices.size() != frame.deltas.size())
        {
            return;
        }
        std::size_t count = 0;
        for (std::size_t i = 0; i < frame.deltas.size(); ++i)
        {
            if (!frame.deltas[i].to_preproj.valid)
            {
                continue;
            }
            const auto& vertex = frame.scratch_vertices[i];
            CHECK(vertex.projected.depth > 0.0F);
            CHECK(std::abs(vertex.projected.x - static_cast<float>(vertex.x)) <= 0.5F);
            CHECK(std::abs(vertex.projected.y - static_cast<float>(vertex.y)) <= 0.5F);
            ++count;
        }
        CHECK(count >= 4U);
    };
    // The effect plane and actor feet follow the same turn as the terrain.
    auto& gpu = platform::gfx::detail::ActiveGPU();
    auto& env = gpu.present.pages[1].environment;
    const auto saved_env = env;
    env.region = SceneMap;
    env.camera.focus_depth = 4500.0F;
    constexpr int kFootX = 260;
    constexpr int kFootY = kPageHeight / 2;
    constexpr float kFootDepth = 2500.0F;
    env.foot_x = kFootX;
    env.foot_y = kFootY;
    env.foot_view_z = kFootDepth;
    const auto sample = platform::gfx::detail::SampleFieldEnvironment(gpu, 1U, true);
    constexpr float kQuarterYaw = std::numbers::pi_v<float> / 64.0F;
    CHECK(core::math::NearlyEqual(sample.cam_yaw, kQuarterYaw));
    const auto& inverse = sample.camera.world_from_view;
    CHECK(inverse[0][1] == doctest::Approx(std::sin(kQuarterYaw)));
    CHECK(inverse[1][0] == doctest::Approx(-std::sin(kQuarterYaw)));
    CHECK(inverse[0][3] == doctest::Approx(-13567.0F));
    CHECK(inverse[1][3] == doctest::Approx(-13312.0F));
    // From the current page the foot rotates back through 3/4 of 11.25 degrees.
    constexpr int kQuarterFootY = 105;
    CHECK(sample.foot_y == kQuarterFootY);
    CHECK(env.foot_y == kFootY);
    env = saved_env;
    check_mask();
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    const auto mid = CaptureFrameVec(w, h);
    // The center of the outer quad follows a 100 px radius at half the turn angle.
    constexpr int kMidX = 259;
    constexpr int kMidY = 129;
    CHECK((!mid.empty() && mid.size() == q25.size() &&
           mid[GridIdx(kMidX * kScale, kMidY * kScale, w) * 3U + 1U] == 255U));
    s_rot_entries.clear();
    BeginCanvas(1U);
    EmitFluidCameraRotationScene(kPageHeight, kYaw);
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    CHECK(!CaptureFrameVec(w, h).empty());
    check_mask();
    s_rot_entries.clear();

    // Register truncation can put a stationary corner on the other side of a
    // half-pixel from the continuous projection. A held wall must stay still.
    BeginCanvas(1U);
    const auto fixed = MakeTestFieldCamera(0, 3U);
    for (int page : {0, kPageHeight})
    {
        BeginMotionCameraPage(page, kPageHeight, page != 0, fixed);
        EmitCameraWorldQuad(5U, 0.25F, 0.25F, -2000.0F, 30.0F, fixed, 200U, 0U, 0U, -0.25F);
        EmitCameraWorldQuad(6U, page == 0 ? 80.0F : 90.0F, 0.0F, -2000.0F, 20.0F, fixed, 0U, 255U,
                            0U);
    }
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    CHECK(!CaptureFrameVec(w, h).empty());
    const auto& fixed_frame = platform::gfx::detail::ActiveGPU().motion_state.motion.fractional;
    std::size_t wall_count = 0;
    CHECK(fixed_frame.vertices.size() == fixed_frame.scratch_vertices.size());
    for (std::size_t i = 0;
         i < std::min(fixed_frame.vertices.size(), fixed_frame.scratch_vertices.size()); ++i)
    {
        if (fixed_frame.vertices[i].g != 0U)
        {
            continue;
        }
        ++wall_count;
        CHECK(fixed_frame.vertices[i].x == fixed_frame.scratch_vertices[i].x);
        CHECK(fixed_frame.vertices[i].y == fixed_frame.scratch_vertices[i].y);
    }
    CHECK(wall_count == 4U);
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

void CheckMotionGauge(int scale, int left, int width, bool save)
{
    ConsumeOneVBlank();
    platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    int w = 0;
    int h = 0;
    const auto frame = CaptureFrameVec(w, h);
    const bool valid =
        w == kSwapBufferWidth * scale && h == kSwapBufferHeight * scale && !frame.empty();
    CHECK(valid);
    if (!valid)
    {
        return;
    }
    if (save)
    {
        SaveMotionPpmIfRequested("motion_hud_crisp_q25", w, h, frame);
    }
    const auto green = [&](int x)
    { return SampleRgbPixel(frame, w, x * scale + scale / 2, 190 * scale)[1]; };
    const auto alpha = platform::gfx::detail::ActiveGPU().motion_state.motion.rendered_alpha;
    CHECK((alpha > 0.0F && alpha < 1.0F));
    CHECK(green(left) == 255U);
    CHECK(green(left + width - 1) == 255U);
    CHECK(green(left + width) == 0U);
}

void TestOverlayHUDStaysCrispDuringMotion()
{
    constexpr int kScale = 4;
    constexpr int kBarLeft = 200;
    constexpr int kFullBar = 55;
    BeginCanvas(static_cast<unsigned>(kScale));
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Fluid));
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    psx::SetOrderingTableWorldEnd(&TestOverlayWorldEnd);

    const auto emit_frame = [&](int page, bool scrolling, int field_x, int bar_width)
    {
        DrawScrollingPage(page, field_x, scrolling, 24, 0, true);
        static OT_TYPE s_ot{};
        ClearOTagR(&s_ot, 1);
        auto* hud = AllocPrim<POLY_F4>();
        SetPolyF4(hud);
        setRGB0(hud, 0U, 255U, 255U);
        const int right = kBarLeft + bar_width;
        setXY4(hud, kBarLeft, 180, right, 180, kBarLeft, 204, right, 204);
        AddPrim(&s_ot, hud);
        s_test_world_end = &s_ot;
        DrawOTag(&s_ot);
    };
    // Accession and Restore Form change the health scale between two simulation ticks.
    // Fractional frames must display the whole gauge from one tick as the world moves.
    emit_frame(0, false, 10, kFullBar);
    for (const int width : {kFullBar / 2, kFullBar})
    {
        const bool shrinking = width < kFullBar;
        emit_frame(shrinking ? kSwapBufferHeight : 0, true, shrinking ? 18 : 26, width);
        for (int tick = 0; tick < 2; ++tick)
        {
            CheckMotionGauge(kScale, kBarLeft, width, shrinking && tick == 0);
        }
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

    // A compact set has a black surround. Only its scenery is bounded, never the incoming
    // scene, flashes or the display viewport. This also holds with lighting disabled.
    auto& video = platform::gfx::DefaultVideo();
    OT_TYPE strips = 0;
    ClearOTagR(&strips, 1);
    FieldEnvironment stage{};
    stage.flags = SceneEnvFlagWidescreenScene | SceneEnvFlagBoundedStage;
    video.SetSceneLayer(psx::SceneLayer::World, stage);
    video.SetDrawBucket(psx::DrawBucket::FieldScene);
    DrawPrim(AddTestTile(&strips, -kExtra32x9, 0, kW32x9, 60, 220U, 0U, 0U));
    video.SetDrawBucket(psx::DrawBucket::EffectFront);
    DrawPrim(AddTestTile(&strips, -kExtra32x9, 60, kW32x9, 60, 220U, 0U, 0U));
    video.SetSceneLayer(psx::SceneLayer::World, {});
    video.SetDrawBucket(psx::DrawBucket::FieldScene);
    DrawPrim(AddTestTile(&strips, -kExtra32x9, 120, kW32x9, 60, 220U, 0U, 0U));
    // Two adjoining rooms with opposite open sides must split an otherwise identical batch.
    stage.flags = SceneEnvFlagWidescreenScene;
    stage.scenery_limits = 1U;
    video.SetSceneLayer(psx::SceneLayer::World, stage);
    DrawPrim(AddTestTile(&strips, -kExtra32x9, 180, kW32x9, 30, 220U, 0U, 0U));
    stage.scenery_limits = 3U << SceneWingBits;
    video.SetSceneLayer(psx::SceneLayer::World, stage);
    DrawPrim(AddTestTile(&strips, -kExtra32x9, 210, kW32x9, 30, 220U, 0U, 0U));
    video.SetDrawBucket(psx::DrawBucket::Unknown);
    video.SetSceneLayer(psx::SceneLayer::Inactive, {});
    DrawSync(0);
    const auto staged = CaptureFrameVec(cw, ch);
    CHECK((cw == kW32x9 && ch == height && !staged.empty()));
    if (cw != kW32x9 || ch != height || staged.empty())
    {
        return;
    }
    CHECK(SampleRgbPixel(staged, cw, cw / 2, 30)[0] > 180U);
    for (const int x : {0, cw - 1})
    {
        CHECK(SampleRgbPixel(staged, cw, x, 30)[0] < 32U);
        CHECK(SampleRgbPixel(staged, cw, x, 90)[0] > 180U);
        CHECK(SampleRgbPixel(staged, cw, x, 150)[0] > 180U);
    }
    constexpr int kLeft = kExtra32x9 - SceneWingUnit;
    constexpr int kRight = kW32x9 - kExtra32x9 + 3 * SceneWingUnit;
    CHECK(SampleRgbPixel(staged, cw, kLeft - 1, 195)[0] < 32U);
    CHECK(SampleRgbPixel(staged, cw, kLeft, 195)[0] > 180U);
    CHECK(SampleRgbPixel(staged, cw, cw - 1, 195)[0] > 180U);
    CHECK(SampleRgbPixel(staged, cw, 0, 225)[0] > 180U);
    CHECK(SampleRgbPixel(staged, cw, kRight - 1, 225)[0] > 180U);
    CHECK(SampleRgbPixel(staged, cw, kRight, 225)[0] < 32U);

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
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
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
    CHECK(psx::WidescreenHostExtraCols() == psx::kMaxWidescreenRenderExtraCols);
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
        SDL_GPUCommandBuffer* missing = nullptr;
        platform::gfx::detail::DrawFieldMidpoint(platform::gfx::detail::FrameCommands{missing},
                                                 false, false);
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
        SDL_GPUCommandBuffer* missing = nullptr;
        platform::gfx::detail::PrepareFractionalMotionForPresent(
            platform::gfx::detail::FrameCommands{missing});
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
        const auto cmd = platform::gfx::detail::AcquireCmd();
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
    const float mid_x = kCx + ((-2.0F * kTileW + kFastRunCamShiftX / 4.0F) * kFocal / kDepths[0]);
    CHECK(motion.vertices.front().projected.x == doctest::Approx(2.0F * mid_x));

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

void TestOffscreenOverlayScaleSwitchVisibleBackground()
{
    struct TextureAllocatingOverlay final : platform::gfx::IOverlayHooks
    {
        platform::TextureFormat prepared_format = platform::kTextureFormatInvalid;
        psx::DisplayPages::Id visible = 0;

        void OnInit(platform::WindowHandle /*window*/,
                    platform::GpuDeviceHandle /*device*/) override
        {
        }

        bool OnPrepare(platform::gfx::OverlayPass pass) override
        {
            prepared_format = pass.format;
            visible = pass.game_frame;
            if (auto* dev = platform::gfx::detail::ActiveGPU().res.device.get())
            {
                SDL_GPUTextureCreateInfo info{};
                info.type = SDL_GPU_TEXTURETYPE_2D;
                info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
                info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
                info.width = 256;
                info.height = 256;
                info.layer_count_or_depth = 1;
                info.num_levels = 1;
                if (auto* tex = SDL_CreateGPUTexture(dev, &info))
                {
                    SDL_ReleaseGPUTexture(dev, tex);
                }
            }
            return true;
        }

        void OnRender(platform::CommandBufferHandle /*cmd*/,
                      platform::RenderPassHandle /*pass*/) override
        {
        }

        void OnFrame() override {}

        void OnDestroy() override {}
    };

    for (const auto aa : {platform::gfx::PostAaMode::Cmaa2, platform::gfx::PostAaMode::None})
    {
        platform::gfx::SetPostAaMode(static_cast<int>(aa));
        platform::gfx::SetInternalResolution(4U);
        platform::gfx::SetHeadlessPresentationSize(1280, 720);
        ResetGraph(0);
        DISPENV disp{};
        SetDefDispEnv(&disp, 0, 0, 320, 240);
        PutDispEnv(&disp);
        SetDispMask(1);
        RECT r{0, 0, 320, 240};
        ClearImage(&r, 160, 120, 80);
        Draw_FlushBuffer();

        // Simulate AUTO 4x -> 3x internal scale switch with an overlay creating GPU textures.
        platform::gfx::SetInternalResolution(0U);
        ClearImage(&r, 160, 120, 80);
        Draw_FlushBuffer();

        auto& pages = platform::gfx::HostVideo().Pages();
        const auto top = pages.Pending();
        pages.Submit(0);
        pages.Submit(240);
        TextureAllocatingOverlay overlay;
        platform::gfx::SetOverlayHooks(&overlay);
        unsigned char* rgb = platform::gfx::AllocCapturedPresentFrame(1280, 720);
        CHECK(overlay.visible == top);
        SetDispMask(0);
        std::free(platform::gfx::AllocCapturedPresentFrame(1280, 720));
        CHECK(overlay.visible == 0);
        SetDispMask(1);
        platform::gfx::SetOverlayHooks(nullptr);
        DR_MOVE move{};
        SetDrawMove(&move, &r, 0, 240);
        DrawPrim(&move);
        CHECK(pages.At(240) == top);
        RECT all{0, 0, 1024, 512};
        ClearImage(&all, 0, 0, 0);
        CHECK_FALSE(pages.Contains(top));
        CHECK(overlay.prepared_format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
        CHECK(rgb != nullptr);
        if (rgb != nullptr)
        {
            double sum = 0.0;
            std::size_t count = 0;
            for (int y = 165; y < 565; ++y)
            {
                for (int x = 164; x < 177; ++x)
                {
                    const std::size_t idx =
                        (static_cast<std::size_t>(y) * 1280U + static_cast<std::size_t>(x)) * 3U;
                    sum += static_cast<double>(rgb[idx]) + static_cast<double>(rgb[idx + 1U]) +
                           static_cast<double>(rgb[idx + 2U]);
                    count += 3U;
                }
            }
            CHECK((sum / static_cast<double>(count)) > 20.0);
            std::free(rgb);
        }
    }
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    platform::gfx::SetInternalResolution(1U);
    platform::gfx::SetHeadlessPresentationSize(0, 0);
}

void TestFlashGovernorXag118StrobeHold()
{
    platform::gfx::GPUPresentConfig cfg{};
    cfg.flash_reduction = true;
    constexpr std::uint64_t kMs = 1'000'000ULL;
    const auto pulse = [&](std::uint64_t t_ms)
    {
        cfg.RecordFlashSample(220 * 3, false);
        cfg.StepFlashGovernor(t_ms * kMs);
        const float on_alpha = cfg.flash_damp_alpha;
        cfg.StepFlashGovernor((t_ms + 32ULL) * kMs);
        return on_alpha;
    };
    const float first = pulse(100ULL);
    const float second = pulse(300ULL);
    const float third = pulse(500ULL);
    CHECK(first <= 1.0F);
    CHECK(second <= 1.0F);
    CHECK(third <= 1.0F);

    // 4th onset within 1 second breaches XAG 118 (<= 3 flashes/s): strictly increases damping
    // above single-flash max and holds >= 1.0 while the 1-second window stays full.
    const float fourth = pulse(700ULL);
    CHECK(fourth > first);
    CHECK(fourth > 1.0F);
    CHECK(cfg.flash_damp_alpha >= 1.0F);

    // After the oldest onset expires past 1 second, damping decays smoothly back to 0.
    cfg.StepFlashGovernor(1200ULL * kMs);
    const float after_window = cfg.flash_damp_alpha;
    CHECK(after_window < fourth);
    cfg.StepFlashGovernor(1450ULL * kMs);
    cfg.StepFlashGovernor(1700ULL * kMs);
    CHECK(cfg.flash_damp_alpha == doctest::Approx(0.0F));
}

void TestPresentationPipeline()
{
    const auto run = [](std::string_view group, std::initializer_list<void (*)()> cases)
    {
        CAPTURE(group);
        std::size_t index = 0;
        for (auto check : cases)
        {
            CAPTURE(index);
            check();
            ++index;
        }
    };
    run("field motion cases",
        {TestFieldMotionAndResNoOp, TestDiagonalFieldMotion, TestRepeatedTerrainMotion,
         TestNamedTerrainMotion, TestTurningSurfaceMotion, TestAnchoredSpriteMotion,
         TestFieldMotionFallbacks});
    run("viewport and filters",
        {TestPresentAspectModes, TestTextureFilterSelectors, TestSubpixelSlope, TestLayeredSlope,
         TestWallTileSeamSampling, TestOutputFilterSelectors, TestPostFilterChainAndLazyMemory,
         TestWidescreenViewportGeometry, TestAndroidRenderCompat,
         TestLeavingWideSceneAllocatesScaledTarget, TestWidescreenWideTargetAndSnapshot,
         TestWidescreenClippedLayerFullViewportPrimitives, TestWidescreenOutputFilters});
    run("texture and edge sampling",
        {TestTexUpscaleAlgorithm, TestTextureScalingCacheAndInvariance,
         TestExtendedOutputAndPostMethods, TestAaAndCanonicalVRAMInvariance,
         TestSpriteMsaaNoEdgeBoxArtifact, TestMsaaAdjacentAdditiveQuadsNoDoubleBlendSeam,
         TestSpriteAtlasIsolation, TestTexUpscaleTransparentAndEdgeRules});
    TestForcedDitherSkipsRects();
    TestWidescreenDitherPhaseMatches4x3();
    TestDebandReducesDitherVariance();
    using platform::gfx::AntiAliasMode;
    for (const auto mode : {AntiAliasMode::Off, AntiAliasMode::Ssaa2x})
    {
        CAPTURE(static_cast<int>(mode));
        TestScaledDeband(mode);
    }
    TestTexturedGouraudPrecision();
    TestSmaaTargetReuse();
    TestWidescreenReleases43Targets();
    TestPausedWidescreenAndScale();
    TestPausedWidescreenRetainsGeometry();
    TestWidescreenHoldsWhileGuestIdle();
    TestPausedResolutionRedrawsLastFrames();
    TestHiddenPaletteSlots();
    TestPausedItemIcon();
    TestMmpxScratchMatchesOwned();
    TestOffscreenOverlayScaleSwitchVisibleBackground();
    TestFlashGovernorXag118StrobeHold();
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

    // At 4x the last red pixel samples the black band with a 2 by 0.5 texel footprint.
    const auto terrain_edge = [](bool details)
    {
        platform::gfx::SetSceneLighting(0, 0, {.diorama_details = details});
        BeginCanvas(4U);
        UploadStpParityTestTexture();
        EmitFt4(0, 0, 8, 0, 0, 32, 8, 32, 0, 0, 16, 16, GetTPage(2, 0, kTexPageX, kTexPageY));
        DrawSync(0);
        int w = 0;
        int h = 0;
        const auto frame = CaptureFrameVec(w, h);
        return frame.at(GridIdx(8, 8, w) * 3U);
    };
    platform::gfx::SetColor24Bit(true);
    platform::gfx::SetTextureScale(4);
    const auto red = terrain_edge(false);
    CHECK(red > 180U);
    CHECK(terrain_edge(true) == red);
    platform::gfx::SetColor24Bit(false);
    platform::gfx::SetSceneLighting(0, 0);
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

enum class CompanionPattern
{
    Uniform,
    SplitOcclusion,
    Ridges,
};

void FillCompanionMap(std::vector<std::uint32_t>* pixels, bool* present, std::size_t count,
                      const std::array<std::uint32_t, 4>& row)
{
    if (!pixels)
    {
        return;
    }
    pixels->resize(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        (*pixels)[i] = row[i % row.size()];
    }
    if (present)
    {
        *present = true;
    }
}

struct CompanionPbrSource final : platform::gfx::ITextureSource
{
    std::optional<std::uint8_t> occlusion;
    CompanionPattern pattern = CompanionPattern::Uniform;
    bool called = false;

    bool Resolve(int width, int height, const platform::gfx::TextureSourceInfo& info,
                 std::span<const std::uint32_t> original, std::span<std::uint32_t> output) override
    {
        if (info.authored_brightmap)
        {
            *info.authored_brightmap = false;
        }
        const std::size_t count =
            static_cast<std::size_t>(width * 4) * static_cast<std::size_t>(height * 4);
        if (output.size() < count || original.empty())
        {
            return false;
        }
        std::fill_n(output.begin(), count, 0xFF808080U);
        // The middle pair shares a slope so level-zero bilinear taps cannot fake a mip average.
        constexpr auto kFlat = 0xFFFFB0C0U;
        const auto left = pattern == CompanionPattern::Ridges ? 0x40F28047U : kFlat;
        const auto right = pattern == CompanionPattern::Ridges ? 0x40F280B8U : kFlat;
        FillCompanionMap(info.normal_rgba, info.has_normal, count, {left, right, right, left});
        if (occlusion)
        {
            constexpr auto kRoughDielectric = (255U << 24U) | (217U << 8U);
            const auto exposed = kRoughDielectric | *occlusion;
            const auto shaded =
                pattern == CompanionPattern::SplitOcclusion ? kRoughDielectric : exposed;
            FillCompanionMap(info.orm_rgba, info.has_orm, count,
                             {shaded, shaded, exposed, exposed});
        }
        called = true;
        return true;
    }
};

const CompanionPbrSource& InstallCompanion(std::optional<std::uint8_t> ao = 255U,
                                           CompanionPattern pattern = CompanionPattern::Uniform)
{
    auto source = std::make_unique<CompanionPbrSource>();
    source->occlusion = ao;
    source->pattern = pattern;
    const auto& current = *source;
    platform::gfx::SetTextureSource(std::move(source));
    return current;
}

void CheckRenderOverrideTOMLAndLayering()
{
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::SetPackRenderOverrides({});
    platform::gfx::RenderOverrides parsed{};
    constexpr std::string_view kTOML = "[atmosphere]\n"
                                       "fog_density = 0.2\n"
                                       "fog_color = 0x223344\n"
                                       "ambient_color = 0x7890A0\n"
                                       "radiance_gain = 1.4\n"
                                       "[area.42]\n"
                                       "fog_density = 0.5\n"
                                       "key_color = 0xFFCE8B\n"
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
    std::array<platform::gfx::RenderDynamicLight, 4> check_lights{};
    std::array<platform::gfx::RenderVRAMLightRule, 4> check_rules{};
    CHECK(platform::gfx::detail::FillViewLights(check_lights.data(), check_lights.size(), nullptr) >
          0U);
    CHECK(platform::gfx::FillEffectiveVRAMLightRules(check_rules.data(), check_rules.size()) > 0U);
    CHECK(platform::gfx::HasRenderMaterialOverrides());
    CHECK(platform::gfx::ResolveAtmosphereForArea(42U).fog_density.value_or(0.0F) > 0.45F);
    CHECK(platform::gfx::ResolveAtmosphereForArea(42U).ambient_color == 0x7890A0U);
    CHECK(platform::gfx::ResolveAtmosphereForArea(42U).key_color == 0xFFCE8BU);
    CHECK_FALSE(platform::gfx::ResolveAtmosphereForArea(1U).key_color.has_value());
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
    std::vector<platform::gfx::RenderDynamicLight> lights_buf(total_lights + 8U);
    const std::size_t light_count =
        platform::gfx::detail::FillViewLights(lights_buf.data(), lights_buf.size(), nullptr);
    std::vector<platform::gfx::RenderVRAMLightRule> rules_buf(total_rules + 8U);
    const std::size_t rule_count =
        platform::gfx::FillEffectiveVRAMLightRules(rules_buf.data(), rules_buf.size());
    CHECK(light_count == total_lights);
    CHECK(rule_count == total_rules);
    CHECK(platform::gfx::RemoveRenderDynamicLight(added_lights.front()));
    const std::size_t after_count =
        platform::gfx::detail::FillViewLights(lights_buf.data(), lights_buf.size(), nullptr);
    CHECK(after_count == total_lights - 1U);
    CHECK(lights_buf[after_count - 1U].id == added_lights.back());
}

std::uint32_t ApplyCompanionPbrSceneOverrides()
{
    InstallCompanion();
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

void CheckCompanionSampling(std::uint16_t clut)
{
    using namespace platform::gfx;
    SetSceneLighting(2, 0, {.diorama_details = true});
    const auto& split = InstallCompanion(255U, CompanionPattern::SplitOcclusion);
    const auto draw = [clut](std::uint8_t span)
    {
        auto* quad = AllocPrim<POLY_FT4>();
        SetPolyFT4(quad);
        SetShadeTex(quad, 0);
        setRGB0(quad, 128, 128, 128);
        setXYWH(quad, 128, 88, 64, 64);
        setUVWH(quad, 0, 0, span, span);
        quad->tpage = GetTPage(0, 0, 320, 0);
        quad->clut = clut;
        DrawLightScene(false, 100, 0, {}, {quad, quad->tpage});
    };
    draw(16);
    CHECK(split.called);
    const auto frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    // POLY_FT4 adds +0.5 texel bias in resolveAuxStableUV, so native texel u=9 spans
    // screen x=162 (u=9.125 -> sub-texel 0, AO=0) and x=164 (u=9.625 -> sub-texel 2, AO=255).
    const auto left_sub = frame.at(GridIdx(162, 120, kSwapBufferWidth) * 3U);
    const auto right_sub = frame.at(GridIdx(164, 120, kSwapBufferWidth) * 3U);
    CHECK(left_sub < right_sub);

    InstallCompanion(255U, CompanionPattern::Ridges);
    const auto material = [&draw](std::uint8_t span)
    {
        draw(span);
        const auto& mask = detail::PostPass(detail::PostSlot::MaterialNormal);
        std::array<std::uint8_t, detail::kRgbaBytesPerPixel> pixel{};
        CHECK(detail::DownloadTextureRegion(mask.target.Get(), 162, 120, 1, 1, pixel.data()));
        return pixel;
    };
    // Magnified bilinear samples have shortened normals too, but only real
    // mip levels should widen the authored roughness of 217/255.
    CHECK(material(8)[2] == 217U);
    const auto mip = material(32);
    CHECK(mip[0] >= 126U);
    CHECK(mip[0] <= 129U);
    CHECK(mip[2] >= 235U);
    CHECK(mip[2] <= 240U);

    InstallCompanion(std::nullopt, CompanionPattern::Ridges);
    const auto normal_only = material(32);
    CHECK(normal_only[0] == mip[0]);
    CHECK(normal_only[3] == 1U);
    // The classifier receives 2 * (1 - 0.90) / 0.90 as a UNORM byte.
    CHECK(normal_only[2] >= 54U);
    CHECK(normal_only[2] <= 61U);
}

void CheckCompanionOcclusion(std::uint16_t clut)
{
    using namespace platform::gfx;
    const auto sample = [clut](std::optional<std::uint8_t> ao, bool details, int page, int gi = 2)
    {
        SetSceneLighting(gi, 0, {.pbr_shading = gi == 0 ? 1 : 0, .diorama_details = details});
        const auto& current = InstallCompanion(ao);
        auto* sprite = AllocPrim<SPRT>();
        SetSprt(sprite);
        SetShadeTex(sprite, 0);
        sprite->r0 = sprite->g0 = sprite->b0 = 128;
        sprite->x0 = 144;
        sprite->y0 = 104;
        sprite->w = sprite->h = 32;
        sprite->u0 = sprite->v0 = 0;
        sprite->clut = clut;
        DrawLightScene(false, 100, page, {}, {sprite, GetTPage(0, 0, 320, 0)});
        const auto frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(current.called);
        CHECK(detail::ActiveGPU().present.pages[page == 0 ? 0U : 1U].material_normal);
        return frame.at(GridIdx(158, 120, kSwapBufferWidth) * 3U);
    };
    const auto neutral = sample(std::nullopt, true, 0);
    CHECK(sample(255U, true, 0) == neutral);
    for (const int page : {0, kSwapBufferHeight})
    {
        CAPTURE(page);
        CHECK(sample(0U, true, page) < neutral);
        // Crevices also shade the baked ambient light when GI is disabled.
        CHECK(sample(0U, true, page, 0) < sample(255U, true, page, 0));
    }

    CheckCompanionSampling(clut);

    CHECK(sample(0U, false, 0) == sample(255U, false, 0));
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

    CheckCompanionOcclusion(clut);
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

void EmitBattleTestScene(int page_y, std::uint16_t clut, std::uint16_t tpage, int actor_dx = 0,
                         bool at_edge = false)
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
    if (at_edge)
    {
        const int row = page_y ? 0 : 224;
        EmitBattleFlatQuadToOt(&layers[1], 96, 144, row, row + 16, 80, 80, 80);
        EmitBattleTexturedQuadToOt(&layers[1], 100, static_cast<std::int16_t>(row), 36, 16, clut,
                                   tpage);
    }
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

using BattleRevealViews = std::array<std::vector<std::uint8_t>, 8>;

void VerifyBattleRevealFrame(const std::vector<std::uint8_t>& off_frame,
                             const std::vector<std::uint8_t>& sil_frame,
                             const std::vector<std::uint8_t>& trn_frame,
                             const BattleRevealViews& views, int out_w, int extra_cols)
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
    const auto& [contour, watercolor, window, glass, echo, backlit, stipple, cutaway] = views;
    for (const int x : {126, 190, 270})
    {
        CHECK(!BattlePixelDiff(off_frame, contour, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, watercolor, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, window, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(watercolor, window, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, glass, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, echo, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(glass, window, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(echo, glass, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, backlit, out_w, x + sx, 112));
    }
    for (const int x : {135, 180, 275})
    {
        CHECK(BattlePixelDiff(off_frame, contour, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, backlit, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, stipple, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, cutaway, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, glass, out_w, x + sx, 112));
        CHECK(BattlePixelDiff(off_frame, echo, out_w, x + sx, 112));
    }
    // Visible anchored party (106, 112), anchored enemy (206, 112), unanchored/raised visible
    // combatant (250, 112), background (20, 20 / 300, 200), and UI overlay (126, 138) must match
    // Off identically.
    constexpr std::array<std::pair<int, int>, 8> kUnchangedPoints = {{
        // Uncovered terrain next to visible sprite edges must never glow.
        {99, 112},
        {216, 112},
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
        for (const auto& frame : views)
        {
            CHECK(!BattlePixelDiff(off_frame, frame, out_w, vx + sx, vy));
        }
    }
    // Party tint is cooler (higher B-R delta) than enemy tint.
    auto b_minus_r = [out_w](const std::vector<std::uint8_t>& f, int x, int y)
    {
        const auto off = GridIdx(x, y, out_w) * 3U;
        return static_cast<int>(f[off + 2]) - static_cast<int>(f[off]);
    };
    CHECK(b_minus_r(sil_frame, 126 + sx, 112) > b_minus_r(sil_frame, 190 + sx, 112));
    CHECK(b_minus_r(sil_frame, 126 + sx, 112) > b_minus_r(sil_frame, 270 + sx, 112));
    // The test texture is red for the party, blue nearer the left of the enemy.
    // The window retains more of that palette than the desaturated wash.
    CHECK(b_minus_r(window, 126 + sx, 112) < b_minus_r(watercolor, 126 + sx, 112));
    CHECK(b_minus_r(window, 184 + sx, 120) > b_minus_r(watercolor, 184 + sx, 120));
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
};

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

void CheckChrysmEcho(const auto& render, const std::vector<std::uint8_t>& off, int out_w)
{
    using Mode = platform::gfx::BattleOcclusionMode;
    const auto tick = g_field_environment.frame;
    const auto echo = [&] { return render(Mode::ChrysmEcho); };
    const auto first = echo();
    g_field_environment.frame += 17U;
    const auto later = echo();
    int coverage = 0;
    int animated = 0;
    int outside = 0;
    for (int y = 0; y < 240; ++y)
    {
        for (int x = 0; x < out_w; ++x)
        {
            const bool hidden = BattlePixelDiff(first, off, out_w, x, y);
            coverage += hidden;
            if (BattlePixelDiff(first, later, out_w, x, y))
            {
                ++animated;
                outside += !hidden;
            }
        }
    }
    CHECK(animated > 0);
    CHECK(animated * 5 < coverage);
    CHECK(outside == 0);
    g_field_environment.frame = tick;
    CHECK((echo() == first));
    platform::gfx::SetFlashReduction(true);
    const auto quiet = echo();
    g_field_environment.frame += 31U;
    CHECK((echo() == quiet));
    platform::gfx::SetFlashReduction(false);
    platform::gfx::SetSceneLighting(0, 0, {.reduced_motion = true});
    CHECK((echo() == quiet));
    g_field_environment.frame = tick;
    CHECK((echo() == quiet));
    platform::gfx::SetSceneLighting(0, 0);
}

void RunBattleRevealCase(const BattleRevealCase& cfg)
{
    CAPTURE(cfg.scale);
    CAPTURE(cfg.page_y);
    CAPTURE(cfg.extra_cols);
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
        const bool staged =
            cfg.lighting || cfg.field_fx || mode != platform::gfx::BattleOcclusionMode::Off;
        CHECK(platform::gfx::UsesWideStage(SceneBattle) == staged);
        EmitBattleTestScene(cfg.page_y, clut, tpage);
        return CapturePresentVec(out_w, 240);
    };
    const auto off_frame = render_mode(platform::gfx::BattleOcclusionMode::Off);
    std::vector<std::uint8_t> vram_off;
    std::vector<std::uint8_t> gpu_off;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_off, gpu_off));
    const auto sil_frame = render_mode(platform::gfx::BattleOcclusionMode::Silhouette);
    const auto trn_frame = render_mode(platform::gfx::BattleOcclusionMode::Translucent);
    const BattleRevealViews views{render_mode(platform::gfx::BattleOcclusionMode::Contour),
                                  render_mode(platform::gfx::BattleOcclusionMode::Watercolor),
                                  render_mode(platform::gfx::BattleOcclusionMode::SoftWindow),
                                  render_mode(platform::gfx::BattleOcclusionMode::FresnelGlass),
                                  render_mode(platform::gfx::BattleOcclusionMode::ChrysmEcho),
                                  render_mode(platform::gfx::BattleOcclusionMode::BacklitRim),
                                  render_mode(platform::gfx::BattleOcclusionMode::DitherStipple),
                                  render_mode(platform::gfx::BattleOcclusionMode::SoftCutaway)};
    if (cfg.scale == 1U && cfg.page_y == 0 && !cfg.lighting && !cfg.field_fx)
    {
        CheckChrysmEcho(render_mode, off_frame, out_w);
        // Flat quads have no projected wall depth. Only the rim survives a cutaway.
        const auto& backlit = views[5];
        const auto& stipple = views[6];
        const auto& cutaway = views[7];
        int holes = 0;
        for (int y = 112; y < 116; ++y)
        {
            for (int x = 120; x < 124; ++x)
            {
                const auto offset = GridIdx(x, y, out_w) * 3U;
                for (std::size_t channel = offset; channel < offset + 3U; ++channel)
                {
                    CHECK(std::abs(backlit[channel] - off_frame[channel]) <= 31);
                }
                CHECK(!BattlePixelDiff(off_frame, cutaway, out_w, x, y));
                holes += BattlePixelDiff(off_frame, stipple, out_w, x, y);
            }
        }
        CHECK(holes > 0);
        CHECK(holes < 16);
    }
    const auto& reveal =
        platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::BattleReveal);
    if (cfg.hdr_linear)
    {
        CHECK(reveal.target_format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    }
    const auto off_again = render_mode(platform::gfx::BattleOcclusionMode::Off);
    CHECK(reveal.target.Get() == nullptr);
    std::vector<std::uint8_t> vram_sil;
    std::vector<std::uint8_t> gpu_sil;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_sil, gpu_sil));
    CHECK((vram_sil == vram_off));
    CHECK((gpu_sil == gpu_off));
    CHECK((off_again == off_frame));
    if (cfg.hdr_linear)
    {
        gpu.present.active_hdr_mode = prev_hdr_mode;
        platform::gfx::SetHdrConfig(prev_hdr_cfg);
    }
    VerifyBattleRevealFrame(off_frame, sil_frame, trn_frame, views, out_w, cfg.extra_cols);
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
    const auto& pages = platform::gfx::HostVideo().Pages();
    const auto built = pages.Pending();
    DrawOTag(&layers[3]);
    CHECK(pages.At(draw.clip.y) == built);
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
    // Foreground gem and spell pixels are always in front of the actor.
    using Mode = platform::gfx::BattleOcclusionMode;
    constexpr std::array<std::pair<int, int>, 2> kSpellPoints = {{
        {110, 108},
        {206, 112},
    }};
    for (const auto mode : {Mode::Silhouette, Mode::Translucent, Mode::Contour, Mode::Watercolor,
                            Mode::SoftWindow, Mode::FresnelGlass, Mode::ChrysmEcho,
                            Mode::BacklitRim, Mode::DitherStipple, Mode::SoftCutaway})
    {
        const auto frame = render_mode(mode);
        CHECK(!BattlePixelDiff(off_frame, frame, kOutW, 135, 112));
        CHECK(BattlePixelDiff(off_frame, frame, kOutW, 128, 100));
        CHECK(BattlePixelDiff(off_frame, frame, kOutW, 128, 112) ==
              (mode != Mode::Contour && mode != Mode::SoftCutaway));
        for (const auto& [sx, sy] : kSpellPoints)
        {
            CHECK(!BattlePixelDiff(off_frame, frame, kOutW, sx, sy));
        }
    }
}

// The opposite page may still hold the previous pose, including its first
// and last rows. Its coverage must not tint any part of the current view.
void CheckBattleRevealPageEdges()
{
    using Mode = platform::gfx::BattleOcclusionMode;
    ConfigureBattleRevealState({.scale = 2U});
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    const auto tpage = getTPage(0, 0, 320, 0);
    platform::gfx::SetBattleOcclusionReveal(Mode::Silhouette);
    for (const int page : {0, 240})
    {
        auto after = [&](bool at_edge)
        {
            EmitBattleTestScene(240 - page, clut, tpage, 0, at_edge);
            (void)CapturePresentVec(640, 480);
            EmitBattleTestScene(page, clut, tpage);
            return CapturePresentVec(640, 480);
        };
        const auto clean = after(false);
        CHECK((clean == after(true)));
    }
}

void RunBattleRevealMatrix()
{
    RunBattleRevealCase({.scale = 1U, .page_y = 0});
    RunBattleRevealCase({.scale = 1U, .page_y = 240});
    RunBattleRevealCase({.scale = 1U, .page_y = 0, .lighting = true, .field_fx = true});
    RunBattleRevealCase({.scale = 1U, .page_y = 240, .lighting = true, .field_fx = true});
    RunBattleRevealCase({.scale = 2U, .page_y = 240, .lighting = true, .field_fx = true});
    RunBattleRevealCase({.scale = 4U, .page_y = 240, .lighting = true, .field_fx = true});
    RunBattleRevealCase(
        {.scale = 2U, .extra_cols = 53, .page_y = 0, .lighting = true, .field_fx = true});
    RunBattleRevealCase({.scale = 2U,
                         .extra_cols = 53,
                         .page_y = 240,
                         .lighting = true,
                         .field_fx = true,
                         .hdr_linear = true});
    CheckBattleRevealPageEdges();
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
    g_field_environment.battle_visual_flags = SceneBattleVisBoss;
    RunBattleRevealCase({.scale = 1U, .page_y = 0});
    g_field_environment.battle_visual_flags = 0U;
    TestBattleOcclusionMoveImageAndMotion();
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
    const char* dir = core::os::GetEnv("TEST_ZLAYER_SHOTS");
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
    EmitBattleFlatQuadToOt(&ot[1], 276, 292, 194, 210, 255, 255, 255);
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
    CHECK((raw != nullptr && cap_w == platform::gfx::detail::EffectiveDisplayWidth() &&
           cap_h == 240));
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

void CheckUiPaperWhite(std::size_t page_index)
{
    using namespace platform::gfx;
    SetSceneLighting(0, 0, {.diorama_details = true});
    auto& present = detail::ActiveGPU().present;
    const auto saved_hdr = present.hdr;
    const auto saved_mode = present.active_hdr_mode;
    const auto saved_post = present.post_effects;
    SetPostEffects({.bloom = 1});
    for (const auto mode :
         {HdrSwapchainMode::Sdr, HdrSwapchainMode::ScRgbLinear, HdrSwapchainMode::Hdr10Pq})
    {
        CAPTURE(static_cast<int>(mode));
        present.active_hdr_mode = mode;
        // The offscreen target records scRGB code 1.0 at the 80 nit reference white.
        present.hdr.paper_white_nits =
            mode == HdrSwapchainMode::ScRgbLinear ? kScRgbRefNits : 200.0F;
        present.hdr.peak_nits = 1000.0F;
        present.hdr.tonemap = TonemapMode::None;
        const auto reference = CapturePresentVec(320, 240);
        const auto white = GridIdx(284, 202, 320) * 3U;
        const auto blue = GridIdx(40, 224, 320) * 3U;
        const float target = mode == HdrSwapchainMode::Hdr10Pq
                                 ? LinearToPq(present.hdr.paper_white_nits / kPqRefNits)
                                 : 1.0F;
        CHECK(std::abs(static_cast<float>(reference.at(white)) - 255.0F * target) <= 2.0F);
        CHECK(reference.at(blue + 2U) > reference.at(blue));
        if (present.feature_caps.supports_hdr_float)
        {
            CHECK(detail::PostPass(detail::PostSlot::BloomUp).target_format ==
                  SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
            int width = 0;
            int height = 0;
            auto* pixels = AllocCapturedCompositeFrame(width, height);
            CHECK((pixels != nullptr && width == 320 && height == 240));
            if (pixels != nullptr && width == 320 && height == 240)
            {
                CHECK(pixels[white] >= 253U);
                // PSX RGB555 expands blue 16/31 to 132/255.
                CHECK(std::abs(pixels[blue + 2U] - 132) <= 1);
            }
            std::free(pixels);
        }
        for (const auto curve : {TonemapMode::Reinhard, TonemapMode::Aces, TonemapMode::Agx,
                                 TonemapMode::KhronosPbrNeutral})
        {
            CAPTURE(static_cast<int>(curve));
            present.hdr.tonemap = curve;
            const auto mapped = CapturePresentVec(320, 240);
            for (const auto offset : {white, blue})
            {
                for (std::size_t channel = offset; channel < offset + 3U; ++channel)
                {
                    CHECK(std::abs(mapped.at(channel) - reference.at(channel)) <= 1);
                }
            }
            if (curve == TonemapMode::Agx)
            {
                const auto world = GridIdx(152, 100, 320) * 3U;
                CHECK(mapped.at(world) != reference.at(world));
                const int saved_filter = static_cast<int>(present.present_shader);
                SetOutputFilter(static_cast<int>(OutputFilter::Fsr1));
                for (const auto display :
                     {DisplayEffect::None, DisplayEffect::Lcd, DisplayEffect::NtscCrt})
                {
                    CAPTURE(static_cast<int>(display));
                    SetDisplayEffect(static_cast<int>(display));
                    present.hdr.tonemap = TonemapMode::None;
                    const auto neutral = CapturePresentVec(800, 600);
                    present.hdr.tonemap = curve;
                    const auto film = CapturePresentVec(800, 600);
                    for (const auto sample : {GridIdx(710, 505, 800), GridIdx(100, 560, 800)})
                    {
                        for (std::size_t i = sample * 3U; i < (sample + 1U) * 3U; ++i)
                        {
                            CHECK(std::abs(neutral.at(i) - film.at(i)) <= 1);
                        }
                    }
                    const auto floor = GridIdx(380, 250, 800) * 3U;
                    CHECK(neutral.at(floor) != film.at(floor));
                }
                SetDisplayEffect(static_cast<int>(DisplayEffect::None));
                if (mode == HdrSwapchainMode::Sdr)
                {
                    // Opening a menu must not change the transfer function of a world edge.
                    auto& page = present.pages[page_index];
                    const auto saved_page = page;
                    for (const auto filter : {OutputFilter::Cas, OutputFilter::Bilinear,
                                              OutputFilter::PixelArtAA, OutputFilter::Lanczos})
                    {
                        CAPTURE(static_cast<int>(filter));
                        SetOutputFilter(static_cast<int>(filter));
                        const auto with_ui = CapturePresentVec(800, 600);
                        page.ClearOverlayLayers();
                        const auto without_ui = CapturePresentVec(800, 600);
                        page = saved_page;
                        int difference = 0;
                        for (auto k = GridIdx(346, 250, 800) * 3U; k < GridIdx(354, 250, 800) * 3U;
                             ++k)
                        {
                            difference =
                                std::max(difference, std::abs(with_ui.at(k) - without_ui.at(k)));
                        }
                        CHECK(difference <= 1);
                    }
                }
                SetOutputFilter(saved_filter);
            }
        }
    }
    present.hdr = saved_hdr;
    present.active_hdr_mode = saved_mode;
    SetPostEffects(saved_post);
    SetSceneLighting(0, 0);
}

void SelectLayerTestPage(int y)
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, y, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1U;
    PutDrawEnv(&draw);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, y, kSwapBufferWidth, kSwapBufferHeight);
    PutDispEnv(&disp);
    SetDispMask(1);
    DrawSync(0);
}

void CheckNativeLayerIsolation()
{
    using namespace platform::gfx;
    KeepWidescreenOverscan(false);
    auto& gpu = detail::ActiveGPU();
    const auto saved_tonemap = gpu.present.hdr.tonemap;
    gpu.present.hdr.tonemap = TonemapMode::Agx;
    // Model a cached allocation failure. Guest VRAM still holds the complete, unlit HUD.
    constexpr int kExtra16x9 = 53;
    for (const int extra : {kExtra16x9, 0})
    {
        CAPTURE(extra);
        SetWidescreenExtraCols(extra);
        SetSceneLighting(0, 0, {.diorama_details = true});
        gpu.targets.wide_requested_w = static_cast<unsigned>(detail::WideLogicalWidth());
        gpu.targets.wide_requested_h = 2U * kSwapBufferHeight;
        (void)RenderZLayerScene(LayerIsolationDebugMode::Composite,
                                extra == 0 ? "zlayer_native_fallback" : "zlayer_wide_fallback");
        CHECK(!detail::WidePresentActive());
        const auto fallback = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(std::abs(fallback.at(GridIdx(40, 224, kSwapBufferWidth) * 3U + 2U) - 132) <= 1);
        SetSceneLighting(0, 0);
        CHECK(gpu.targets.wide_requested_w == 0U);
    }
    for (const int y : {kSwapBufferHeight, 0})
    {
        CAPTURE(y);
        SelectLayerTestPage(y);
        SetSceneLighting(0, 0, {.diorama_details = true});
        (void)RenderZLayerScene(LayerIsolationDebugMode::Composite,
                                y == 0 ? "zlayer_native_0" : "zlayer_native_1");
        const auto page = detail::DisplayPageIndex(y);
        CHECK(psx::WidescreenHostExtraCols() == 0);
        CHECK(gpu.present.pages[page].HasGameUI());
        CHECK(gpu.present.pages[page].HasTopFade());
        const auto paused = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        PresentPausedFrame();
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == paused);
        CheckUiPaperWhite(page);
        CHECK(!gpu.present.pages[page].HasOverlayLayers());
        CHECK(!detail::WidePresentActive());
    }
    gpu.present.hdr.tonemap = saved_tonemap;
}

void CheckMultiRatioLayerIsolationAndRecovery()
{
    using namespace platform::gfx;
    auto& gpu = detail::ActiveGPU();
    const auto saved_tonemap = gpu.present.hdr.tonemap;
    const auto saved_aspect = gpu.present.present_aspect_mode;
    const auto saved_aa = gpu.present.post_aa_mode;

    // Failed wide-target allocation recovery across ratios when MSAA or IR changes.
    KeepWidescreenOverscan(false);
    const unsigned saved_ir = gpu.present.internal_res;
    for (const int extra : {0, 120})
    {
        CAPTURE(extra);
        SetWidescreenExtraCols(extra);
        SetSceneLighting(0, 0, {.diorama_details = true});
        const int logical_w = detail::WideLogicalWidth();
        gpu.present.internal_res = 2U;
        gpu.targets.wide_target.Reset();
        gpu.targets.wide_requested_w = static_cast<unsigned>(logical_w) * 2U;
        gpu.targets.wide_requested_h = 2U * kSwapBufferHeight * 2U;
        gpu.targets.wide_requested_samples = SDL_GPU_SAMPLECOUNT_4;
        // Identical failed request stays latched (no spin-retry).
        CHECK(detail::IsInternalResUpToDate(2U, 2U, SDL_GPU_SAMPLECOUNT_4, true));
        // Dropping MSAA or IR must invalidate the latch so allocation retries cleanly.
        CHECK(!detail::IsInternalResUpToDate(2U, 2U, SDL_GPU_SAMPLECOUNT_1, true));
        CHECK(!detail::IsInternalResUpToDate(1U, 1U, SDL_GPU_SAMPLECOUNT_4, true));
        gpu.present.internal_res = saved_ir;
        SetSceneLighting(0, 0);
        CHECK(gpu.targets.wide_requested_w == 0U);
    }
    gpu.present.internal_res = saved_ir;

    // All aspect ratios from 9:16 portrait through 48:9 super-ultrawide with Diorama Details,
    // AgX tone-mapping, and Post-AA must isolate UI cleanly and report exact logical crops.
    KeepWidescreenOverscan(true);
    SetSceneLighting(1, 0, {.diorama_details = true});
    SetPostAaMode(static_cast<int>(PostAaMode::Smaa));
    SelectLayerTestPage(0);

    struct RatioCase
    {
        int out_w;
        int out_h;
        int widescreen_mode;
        AspectMode aspect;
        bool expect_centered_ui;
    };

    constexpr std::array<RatioCase, 14> kRatios = {{
        {270, 480, kWidescreenModeAuto, AspectMode::Fit, true}, // 9:16 portrait Fit
        {270, 480, kWidescreenModeAuto, AspectMode::ZoomFill, false}, // 9:16 portrait ZoomFill
        {360, 360, kWidescreenModeAuto, AspectMode::Fit, true}, // 1:1 square
        {400, 320, kWidescreenModeAuto, AspectMode::Fit, true}, // 5:4
        {320, 240, kWidescreenModeOff, AspectMode::Fit, true}, // 4:3
        {650, 480, kWidescreenModeAuto, AspectMode::Fit, true}, // 1.35:1 near-4:3
        {384, 240, kWidescreenMode16x10, AspectMode::Fit, true}, // 16:10
        {384, 240, kWidescreenModeOff, AspectMode::ZoomFill, true}, // 16:10 4:3 ZoomFill
        {854, 480, kWidescreenMode16x9, AspectMode::Fit, true}, // 16:9
        {640, 270, kWidescreenMode21x9, AspectMode::Fit, true}, // 21:9 exact crop
        {768, 240, kWidescreenModeAuto, AspectMode::Fit, true}, // 32:10
        {854, 240, kWidescreenModeAuto, AspectMode::Fit, true}, // 32:9 super-ultrawide
        {960, 240, kWidescreenModeAuto, AspectMode::Fit, true}, // 4:1
        {1280, 240, kWidescreenModeAuto, AspectMode::Fit, true}, // 48:9 super-ultrawide
    }};
    for (const RatioCase& tc : kRatios)
    {
        CAPTURE(tc.out_w);
        CAPTURE(tc.out_h);
        CAPTURE(tc.widescreen_mode);
        CAPTURE(static_cast<int>(tc.aspect));
        SetAspectMode(static_cast<int>(tc.aspect));
        SetHeadlessPresentationSize(tc.out_w, tc.out_h);
        SetWidescreenPresetMode(tc.widescreen_mode);
        detail::ApplyPendingWidescreen();
        if (tc.widescreen_mode == kWidescreenModeAuto)
        {
            CHECK(GetWidescreenExtraCols() ==
                  ResolveWidescreenExtraCols(tc.out_w, tc.out_h, kWidescreenAspectFourThirds));
        }
        (void)RenderZLayerScene(LayerIsolationDebugMode::Composite, "zlayer_ratio");
        gpu.present.hdr.tonemap = TonemapMode::None;
        const auto neutral = CapturePresentVec(tc.out_w, tc.out_h);
        // Offscreen timing must exercise every pass and retain the same
        // SDR colour as an explicit final-frame capture at this aspect.
        gpu.targets.composite_tex.Reset();
        CHECK(StartOffscreenPresentation(tc.out_w, tc.out_h));
        detail::GPUNotifyWindowResized(320, 240);
        PresentDisplay(false);
        CHECK_FALSE(IsDriverVsyncActive());
        auto* surface = gpu.targets.composite_tex.Get();
        CHECK(surface != nullptr);
        if (!surface || gpu.targets.composite_tex_w != static_cast<unsigned>(tc.out_w) ||
            gpu.targets.composite_tex_h != static_cast<unsigned>(tc.out_h))
        {
            CHECK_MESSAGE(false, "Offscreen target size must follow the virtual drawable");
            continue;
        }
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(tc.out_w * tc.out_h) * 4U);
        CHECK(detail::DownloadTextureRegion(surface, 0, 0, tc.out_w, tc.out_h, pixels.data()));
        CHECK(neutral.size() == pixels.size() / 4U * 3U);
        std::size_t mismatches = 0;
        for (std::size_t i = 0; i < std::min(neutral.size(), pixels.size() / 4U * 3U); ++i)
        {
            mismatches += neutral[i] != pixels[i / 3U * 4U + i % 3U] ? 1U : 0U;
        }
        CHECK(mismatches == 0U);
        PresentDisplay(false);
        CHECK(gpu.targets.composite_tex.Get() == surface);
        SetHeadlessPresentationSize(tc.out_w, tc.out_h);
        const DisplayViewport vp = GetDisplayViewport();
        CHECK((!neutral.empty() && vp.w > 0 && vp.h > 0 && vp.src_w > 0.0F && vp.src_h > 0.0F));
        // Centered guest X=160 must map inside the presented game viewport on every ratio.
        const float ui_x_norm = (160.0F - vp.src_x0) / vp.src_w;
        CHECK((ui_x_norm > 0.1F && ui_x_norm < 0.9F));
        if (tc.aspect == AspectMode::ZoomFill && tc.out_w < tc.out_h)
        {
            CHECK((vp.src_x0 > 1.0F && vp.src_w < 319.0F));
        }
        if (tc.aspect == AspectMode::ZoomFill && tc.widescreen_mode == kWidescreenModeOff &&
            tc.out_w > tc.out_h)
        {
            CHECK((vp.src_y0 > 1.0F && vp.src_h < 239.0F));
        }
        if (tc.expect_centered_ui)
        {
            gpu.present.hdr.tonemap = TonemapMode::Agx;
            const auto agx = CapturePresentVec(tc.out_w, tc.out_h);
            CHECK(agx.size() == neutral.size());
            // Map guest UI white pill center (284, 202) through DisplayViewport into output px.
            const int px =
                std::clamp(vp.x + static_cast<int>(std::lround(((284.0F - vp.src_x0) / vp.src_w) *
                                                               static_cast<float>(vp.w))),
                           0, tc.out_w - 1);
            const int py =
                std::clamp(vp.y + static_cast<int>(std::lround(((202.0F - vp.src_y0) / vp.src_h) *
                                                               static_cast<float>(vp.h))),
                           0, tc.out_h - 1);
            const auto off = GridIdx(px, py, tc.out_w) * 3U;
            CHECK(neutral.at(off) >= 240U);
            CHECK(std::abs(static_cast<int>(agx.at(off)) - static_cast<int>(neutral.at(off))) <= 2);
            // Map guest world pillar center (160, 100) and verify AgX changes the world.
            const int wx =
                std::clamp(vp.x + static_cast<int>(std::lround(((160.0F - vp.src_x0) / vp.src_w) *
                                                               static_cast<float>(vp.w))),
                           0, tc.out_w - 1);
            const int wy =
                std::clamp(vp.y + static_cast<int>(std::lround(((100.0F - vp.src_y0) / vp.src_h) *
                                                               static_cast<float>(vp.h))),
                           0, tc.out_h - 1);
            const auto woff = GridIdx(wx, wy, tc.out_w) * 3U;
            CHECK(agx.at(woff) != neutral.at(woff));
        }
    }

    SetHeadlessPresentationSize(0, 0);
    detail::ApplyPendingWidescreen();
    CHECK(GetWidescreenExtraCols() == 0);
    gpu.present.hdr.tonemap = saved_tonemap;
    SetPostAaMode(static_cast<int>(saved_aa));
    SetAspectMode(static_cast<int>(saved_aspect));
    SetWidescreenPresetMode(kWidescreenModeOff);
    detail::ApplyPendingWidescreen();
    SetWidescreenExtraCols(0);
    SetSceneLighting(0, 0);
    KeepWidescreenOverscan(false);
}

void TestZLayerIsolationAndWeather()
{
    BeginCanvas(1U);
    SelectLayerTestPage(0);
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
    platform::gfx::SetLayerIsolationDebugMode(platform::gfx::LayerIsolationDebugMode::Composite);
    // Pausing to change filters must preserve the already drawn UI and top fade.
    const auto paused = CapturePresentVec(320, 240);
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    const auto after_toggle = CapturePresentVec(320, 240);
    platform::gfx::ClearRenderAtmosphereOverride();
    platform::gfx::SetSceneLighting(0, 0);
    const auto lighting_off = CapturePresentVec(320, 240);
    for (const auto& [x, y] : {std::pair{40, 224}, std::pair{288, 22}})
    {
        const auto i = GridIdx(x, y, 320) * 3U;
        CHECK(after_toggle.at(i) == paused.at(i));
        CHECK(after_toggle.at(i + 2U) == paused.at(i + 2U));
    }
    const auto hud = GridIdx(40, 224, 320) * 3U + 2U;
    CHECK(lighting_off.at(hud) == paused.at(hud));
    platform::gfx::ClearWeatherModOverrides();
    CheckUiPaperWhite(0U);
    CheckNativeLayerIsolation();
    CheckMultiRatioLayerIsolationAndRecovery();
    psx::SetOrderingTableWorldEnd(nullptr);
    psx::SetOrderingTableBuckets(nullptr);
    g_field_environment = prev_env;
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
    CHECK((raw != nullptr && cap_w == platform::gfx::detail::EffectiveDisplayWidth() &&
           cap_h == 240));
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

void DrawFocusPlanes(int page, bool raised_inset = false)
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(page);
    std::array<std::uint64_t, 2> ot{};
    ClearOTagR(ot.data(), 2);
    AddTestTile(&ot[0], 38, 90, 12, 12, 240, 240, 240);
    const auto* actor = AddTestTile(&ot[1], 70, 90, 8, 24, 240, 0, 0);
    // Both patches have a ten-pixel white inset. Only the distant inset should blur.
    s_rot_entries.clear();
    EmitDepthQuad(1U, 0, 0, raised_inset ? 1100 : 2200, raised_inset ? 44 : 88, 255, 255, 255,
                  &ot[1]);
    EmitDepthQuad(1U, 0, 0, 2200, 440, 16, 16, 16, &ot[1]);
    EmitDepthQuad(2U, -1440, 0, 3600, 144, 255, 255, 255, &ot[1]);
    EmitDepthQuad(2U, -1440, 0, 3600, 576, 16, 16, 16, &ot[1]);
    // The third patch is a little farther away than the central plane but still in party range.
    EmitDepthQuad(3U, 1000, 0, 2500, 250, 72, 72, 72, &ot[1]);
    DrawWorldOt(&ot[1], &actor->r0);
    s_rot_entries.clear();
}

void CheckBattleDepthAndAreaColors(const std::vector<std::uint8_t>& base)
{
    using namespace platform::gfx;
    g_field_environment = MakeFieldEnv(SceneBattle, 4U);
    SetSceneLighting(0, 0, {.battle_modern_fx = 2});
    DrawFocusPlanes(0);
    const auto battle = CapturePresentVec(640, 480);
    const auto near_floor = GridIdx(260, 240, 640) * 3U;
    const auto far_floor = GridIdx(160, 240, 640) * 3U;
    CHECK(battle.at(near_floor + 2U) == base.at(near_floor + 2U));
    CHECK(battle.at(far_floor + 2U) > base.at(far_floor + 2U));
    g_field_environment = MakeFieldEnv(SceneOutdoor, 5U);
    SetSceneLighting(0, 0);
    SetRenderAtmosphereOverride({.ambient_color = 0x2030FFU, .key_color = 0xFF8833U});
    DrawFocusPlanes(0);
    const auto graded = CapturePresentVec(640, 480);
    const auto white = GridIdx(320, 240, 640) * 3U;
    const auto shaded = GridIdx(520, 240, 640) * 3U;
    CHECK(graded.at(shaded) < graded.at(shaded + 2U));
    CHECK(graded.at(near_floor) == base.at(near_floor));
    CHECK(graded.at(white) > graded.at(white + 2U));
    const auto actor = GridIdx(144, 200, 640) * 3U;
    CHECK(graded.at(actor) == base.at(actor));
    ClearRenderAtmosphereOverride();
    // Both samples have identical dark albedo. Only the raised white inset blocks the lamp.
    SetSceneLighting(3, 0);
    const auto id = UpsertRenderDynamicLight(
        {.x = 142.0F, .y = 120.0F, .radius = 72.0F, .intensity = 1.0F, .color_rgb = 0xFF5500U});
    DrawFocusPlanes(0);
    const auto floor = CapturePresentVec(640, 480);
    DrawFocusPlanes(0, true);
    const auto behind = CapturePresentVec(640, 480);
    const auto receiver = GridIdx(354, 240, 640) * 3U;
    CHECK(floor.at(near_floor) > base.at(near_floor));
    CHECK(floor.at(receiver) > behind.at(receiver));
    CHECK(floor.at(receiver + 2U) == base.at(receiver + 2U));
    // Affine texture mapping must retain the depth difference that blocks the lamp.
    psx::SetPrecision(false, true);
    DrawFocusPlanes(0);
    const auto affine_floor = CapturePresentVec(640, 480);
    DrawFocusPlanes(0, true);
    CHECK(affine_floor.at(receiver) > CapturePresentVec(640, 480).at(receiver));
    psx::SetPrecision(true);
    CHECK(RemoveRenderDynamicLight(id));

    // The wick alone is too far from the floor for a small 2D cluster to
    // illuminate it. Its measured mount should receive warm reflected light,
    // unless the raised inset blocks the glass or the mount is on another floor.
    SetSceneLighting(3, 0, {.diorama_details = true});
    const auto sample =
        [&](bool raised, float mount_z, float mount_x = 178.0F, float radius = 32.0F)
    {
        DrawFocusPlanes(0, raised);
        auto& page = detail::ActiveGPU().present.pages[0];
        page.light_sources = true;
        page.fixtures.count = 1U;
        constexpr std::uint32_t kAmber = 0xFF801CU;
        page.fixtures.lights[0] = {.x = 142.0F,
                                   .y = 120.0F,
                                   .view_z = 2200.0F,
                                   .radius = radius,
                                   .strength = 0.84F,
                                   .color = kAmber,
                                   .foot = {mount_x, 120.0F, mount_z}};
        return CapturePresentVec(640, 480);
    };
    const auto missing = sample(false, 0.0F);
    const auto reflected = sample(false, 2200.0F);
    const auto sheltered = sample(true, 2200.0F);
    const auto separate = sample(false, 3600.0F);
    CHECK(reflected.at(receiver) > missing.at(receiver) + 2);
    CHECK(reflected.at(receiver) > sheltered.at(receiver));
    CHECK(reflected.at(receiver) > separate.at(receiver));
    CHECK(reflected.at(receiver) > reflected.at(receiver + 2U));

    // A hearth is wider than it is tall. Its glow should reach a point
    // beside the mount more strongly than a narrow wick at the same height.
    const auto hearth_side = GridIdx(300, 276, 640) * 3U;
    const auto hearth = sample(false, 2200.0F, 150.0F, 64.0F);
    CHECK(hearth.at(hearth_side) > sample(false, 2200.0F, 150.0F, 16.0F).at(hearth_side));
    CHECK(hearth.at(hearth_side) > sample(false, 3600.0F, 150.0F, 64.0F).at(hearth_side));

    // A cold page has no geometry to reconstruct the lamp mount, pose
    // depths or status until the guest redraws the field.
    (void)sample(false, 0.0F);
    auto& page = detail::ActiveGPU().present.pages[0];
    page.fixtures.lights[0].post_owner = 19U;
    page.posts[0] = {.id = 19U, .foot = {178.0F, 120.0F, 2200.0F}};
    page.post_count = 1U;
    auto& env = page.environment;
    env.light_atlas = SceneAtlasHearth;
    env.foot_view_z = 1900.0F;
    env.active_actor_view_z = 1950.0F;
    env.combatant_count = 1U;
    env.combatants[0] = {};
    env.combatants[0].screen_x = 190;
    env.combatants[0].screen_y = 140;
    env.combatants[0].view_z = 2035.0F;
    const auto warm = CapturePresentVec(640, 480);
    CHECK(warm.at(receiver) > missing.at(receiver) + 2);
    std::vector<std::uint8_t> saved;
    HostVideo().CaptureScene(saved);
    CHECK(!saved.empty());
    page.ClearAuxAttachments();
    env = {};
    HostVideo().RestoreScene(saved);
    CHECK(env.light_atlas == SceneAtlasHearth);
    CHECK(env.foot_view_z == 1900.0F);
    CHECK(env.active_actor_view_z == 1950.0F);
    CHECK(env.combatant_count == 1U);
    CHECK(env.combatants[0].view_z == 2035.0F);
    CHECK(page.fixtures.count == 1U);
    CHECK(page.post_count == 1U);
    const auto resumed = CapturePresentVec(640, 480);
    CHECK(std::abs(warm.at(receiver) - resumed.at(receiver)) <= 1);
    SetSceneLighting(0, 0);
}

void CheckCameraHaze(const std::vector<std::uint8_t>& base)
{
    using namespace platform::gfx;
    SetSceneLighting(0, 0, {.diorama_details = true});
    SetFieldEffects({.depth_fog = 2});
    const auto near_floor = GridIdx(260, 240, 640) * 3U;
    const auto far_floor = GridIdx(160, 240, 640) * 3U;
    const auto actor = GridIdx(146, 200, 640) * 3U;
    for (const int page : {0, kSwapBufferHeight})
    {
        CAPTURE(page);
        g_field_environment = MakeFieldEnv(SceneOutdoor, 4U, 130, 117);
        DrawFocusPlanes(page);
        const auto anchored = CapturePresentVec(640, 480);
        CHECK(anchored.at(near_floor) == base.at(near_floor));
        CHECK(anchored.at(far_floor) > base.at(far_floor));
        CHECK(anchored.at(actor) == base.at(actor));
        // A railing can move the anchor pixel onto another floor. Compare at the
        // same instant so drifting mist cannot hide a change of physical depth.
        g_field_environment = MakeFieldEnv(SceneOutdoor, 4U, 80, 117);
        g_field_environment.foot_view_z = 2200.0F;
        DrawFocusPlanes(page);
        CHECK((CapturePresentVec(640, 480) == anchored));
        g_field_environment.frame += 60U;
        DrawFocusPlanes(page);
        const auto drifted = CapturePresentVec(640, 480);
        CHECK((drifted != anchored));
        CHECK(drifted.at(actor) == base.at(actor));
        CHECK(drifted.at(near_floor) == base.at(near_floor));
        g_field_environment = MakeFieldEnv(SceneOutdoor, 5U, 80, 117);
        DrawFocusPlanes(page);
        CHECK(CapturePresentVec(640, 480).at(far_floor) == base.at(far_floor));
    }
    SetFieldEffects({});
    SetSceneLighting(0, 0);
}

void CheckTerrainAa(const std::vector<std::uint8_t>& base)
{
    using namespace platform::gfx;
    CHECK(detail::CappedPostDim(1280, 640, true) / 2 == 640);
    CHECK(detail::CappedPostDim(1280, 800, true) / 2 == 640);
    CHECK(detail::CappedPostDim(1280, 480, true) / 2 == 480);
    CHECK(detail::CappedPostDim(1280, 640) == 640);
    SetSceneLighting(0, 0, {.diorama_details = true});
    for (const auto aa : {PostAaMode::Fxaa, PostAaMode::Cmaa2, PostAaMode::Smaa})
    {
        SetPostAaMode(static_cast<int>(aa));
        for (const int page : {0, kSwapBufferHeight})
        {
            CAPTURE(page);
            CAPTURE(static_cast<int>(aa));
            DrawFocusPlanes(page);
            const auto frame = CapturePresentVec(640, 480);
            CHECK(frame.size() == base.size());
            if (frame.size() != 640U * 480U * 3U || base.size() != frame.size())
            {
                CHECK(frame.size() == 640U * 480U * 3U);
                continue;
            }
            const auto unchanged = [&](int x, int y, int w, int h)
            {
                for (int line = 2 * y; line < 2 * (y + h); ++line)
                {
                    const auto begin = GridIdx(2 * x, line, 640) * 3U;
                    if (std::memcmp(frame.data() + begin, base.data() + begin,
                                    static_cast<std::size_t>(w) * 6U) != 0)
                    {
                        return false;
                    }
                }
                return true;
            };
            CHECK(unchanged(69, 89, 10, 26));
            CHECK(unchanged(37, 89, 14, 14));
            CHECK_FALSE(unchanged(141, 102, 38, 36));
        }
    }
    SetPostAaMode(static_cast<int>(PostAaMode::None));
    SetAntiAliasMode(static_cast<int>(AntiAliasMode::Ssaa2x));
    for (const int page : {0, kSwapBufferHeight})
    {
        DrawFocusPlanes(page);
        const auto frame = CapturePresentVec(640, 480);
        const auto& mask = detail::PostPass(detail::PostSlot::LightMask);
        const auto& resolved = detail::PostPass(detail::PostSlot::Downsample);
        CHECK(resolved.target_w == 640U);
        CHECK(resolved.target_h == 480U);
        CHECK(mask.target.Get() != nullptr);
        CHECK(detail::ActiveGPU().present.pages[detail::DisplayPageIndex(page)].light);
        for (const int x : {69, 70, 77, 78, 38, 49})
        {
            const auto idx = GridIdx(2 * x, 190, 640) * 3U;
            CHECK(frame.at(idx) == base.at(idx));
        }
    }
    SetAntiAliasMode(static_cast<int>(AntiAliasMode::Off));
    SetSceneLighting(0, 0);
}

void CheckFocusPlanes()
{
    using namespace platform::gfx;
    BeginCanvas(2U);
    SetWidescreenExtraCols(0);
    SetAspectMode(static_cast<int>(AspectMode::Stretch));
    SetOutputFilter(static_cast<int>(OutputFilter::Nearest));
    psx::SetPrecision(true);
    psx::SetProjectionHooks({nullptr, &LookupRotationEntry});
    g_field_environment = MakeFieldEnv(SceneOutdoor, 1U);
    SetSceneLighting(0, 0);
    SetPostAaMode(static_cast<int>(PostAaMode::None));
    SetPostEffects({});
    DrawFocusPlanes(0);
    const auto base = CapturePresentVec(640, 480);
    const auto original = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
    SetPostEffects({.depth_of_field = 3});
    for (const int page : {0, kSwapBufferHeight})
    {
        DrawFocusPlanes(page);
        const auto focused = CapturePresentVec(640, 480);
        CHECK(focused.size() == base.size());
        if (focused.size() != base.size() || base.empty())
        {
            CHECK_FALSE(base.empty());
            break;
        }
        CHECK(ReadVRAM(0, page, kSwapBufferWidth, kSwapBufferHeight) == original);
        const auto unchanged = [&](int x, int y, int width)
        {
            const auto idx = GridIdx(2 * x, 2 * y, 640) * 3U;
            return std::memcmp(base.data() + idx, focused.data() + idx,
                               static_cast<std::size_t>(width) * 6U) == 0;
        };
        CHECK_FALSE(unchanged(45, 120, 30));
        CHECK(unchanged(145, 120, 30));
        CHECK(unchanged(38, 94, 12));
        CHECK(unchanged(69, 104, 10));
        g_field_environment = MakeFieldEnv(SceneOutdoor, 2U, 60, 120);
        DrawFocusPlanes(page);
        const auto anchored = CapturePresentVec(640, 480);
        const auto distant_edge = GridIdx(100, 240, 640) * 3U;
        const auto near_edge = GridIdx(300, 240, 640) * 3U;
        CHECK(anchored.at(distant_edge) == base.at(distant_edge));
        CHECK(anchored.at(near_edge) < base.at(near_edge));

        g_field_environment = MakeFieldEnv(SceneBattle, 3U, 260, 120);
        DrawFocusPlanes(page);
        const auto party = CapturePresentVec(640, 480);
        CHECK(party.at(near_edge) == base.at(near_edge));
        CHECK(party.at(distant_edge) < base.at(distant_edge));

        // An anchor over open sky has no valid focus samples, even if the screen center does.
        g_field_environment = MakeFieldEnv(SceneOutdoor, 4U, 14, 20);
        DrawFocusPlanes(page);
        CHECK((CapturePresentVec(640, 480) == base));
        g_field_environment = MakeFieldEnv(SceneOutdoor, 5U);
    }
    SetPostEffects({});
    SetPostAaMode(static_cast<int>(PostAaMode::Smaa));
    DrawFocusPlanes(0);
    CHECK(detail::ActiveGPU().present.pages[0].HasSceneDepth(false));
    CHECK(detail::PostPass(detail::PostSlot::SceneDepth).target.Get() != nullptr);
    SetPostAaMode(static_cast<int>(PostAaMode::None));
    CheckTerrainAa(base);
    CheckCameraHaze(base);
    CheckBattleDepthAndAreaColors(base);
    auto& present = detail::ActiveGPU().present;
    const auto saved_mode = std::exchange(present.active_hdr_mode, HdrSwapchainMode::ScRgbLinear);
    SetAntiAliasMode(static_cast<int>(AntiAliasMode::Ssaa2x));
    SetOutputFilter(static_cast<int>(OutputFilter::Fsr1));
    DrawFocusPlanes(0);
    CHECK(CapturePresentVec(640, 480).size() == base.size());
    if (present.feature_caps.supports_hdr_float)
    {
        CHECK(detail::PostPass(detail::PostSlot::Downsample).target_format ==
              SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        CHECK(detail::PostPass(detail::PostSlot::DisplayHdrOut).target_format ==
              SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    }
    present.active_hdr_mode = saved_mode;
    SetOutputFilter(static_cast<int>(OutputFilter::Nearest));
    SetAntiAliasMode(static_cast<int>(AntiAliasMode::Off));
    SetAspectMode(static_cast<int>(AspectMode::Fit));
    g_field_environment = {};
    psx::SetPrecision(false);
    psx::SetProjectionHooks({});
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

std::array<float, 4> ReadLinearPixel(SDL_GPUTexture* texture, int x, int y)
{
    std::array<std::uint8_t, 8> rgba{};
    std::array<float, 4> pixel{};
    CHECK(platform::gfx::detail::DownloadTextureRegion(texture, x, y, 1, 1, rgba.data(),
                                                       rgba.size()));
    CHECK(SDL_ConvertPixelsAndColorspace(1, 1, SDL_PIXELFORMAT_RGBA64_FLOAT,
                                         SDL_COLORSPACE_SRGB_LINEAR, 0U, rgba.data(), rgba.size(),
                                         SDL_PIXELFORMAT_RGBA128_FLOAT, SDL_COLORSPACE_SRGB_LINEAR,
                                         0U, pixel.data(), sizeof(pixel)));
    return pixel;
}

void CheckLinearScenePixel(platform::gfx::detail::PostSlot slot, std::uint8_t blue)
{
    using namespace platform::gfx::detail;
    const auto& pass = PostPass(slot);
    CHECK(pass.target_format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    if (!pass.target || pass.target_format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
    {
        return;
    }
    const auto pixel = ReadLinearPixel(pass.target.Get(), 24, 166);
    const float s = static_cast<float>(blue) / 255.0F;
    const float expected_linear =
        s <= 0.04045F ? (s / 12.92F) : std::pow((s + 0.055F) / 1.055F, 2.4F);
    CHECK(pixel[2] == doctest::Approx(expected_linear).epsilon(0.002));
}

// The last sample in a four-cell interval can be the only real blocker.
// Three rejected candidates must not hide a thin wall. A depth gap ends the ray.
void CheckReceiverVisibility(SDL_GPUTexture* scene, SDL_GPUTexture* clear)
{
    namespace gpu = platform::gfx::detail;
    constexpr int kWidth = 32;
    constexpr int kHeight = 16;
    constexpr int kWall = 11;
    constexpr int kReceiver = kWall + 12;
    constexpr int kRow = kHeight / 2;
    constexpr std::uint8_t kActor = 145;
    constexpr std::uint8_t kSpell = 253;
    constexpr std::uint8_t kFloor = 255;
    constexpr std::uint8_t kRaised = 250;

    gpu::PostPassResource masks{}, depths{};
    auto* mask = gpu::EnsurePostTarget(masks, kWidth, kHeight);
    auto* depth = gpu::EnsurePostTarget(depths, kWidth, kHeight);
    CHECK((mask && depth));
    if (!mask || !depth)
    {
        return;
    }
    gpu::LightView view{};
    view.rect = {0, 0, kWidth, kHeight};
    view.ubo = {.src_w = 1,
                .src_h = 1,
                .dst_w = kWidth,
                .dst_h = kHeight,
                .preset = 1,
                .disp_h = 1,
                .disp_w = 1};
    gpu::LightAoModUbo mod{};
    constexpr int kDetails = 1;
    constexpr int kModernShadowsOnly = 2;
    mod.shadow_params[3] = kDetails | kModernShadowsOnly;
    mod.shadow_map_params = {256, 1, 0, 0};
    mod.view = {kWidth / 2, kRow, 256, 1};
    mod.key = {};
    mod.trace = {1, 8, 0.55F, 56};
    mod.pos_zr[0] = {3.5F, kRow + 0.5F, 1, 80};
    mod.local_params[0] = {1, 0.12F, 0, 0};

    SDL_GPUTexture* cones = nullptr;
    float phase = 0.0F;
    std::uint8_t incident = 0;
    const auto upload = [&](const auto& paint)
    {
        constexpr Uint32 kBytes = kWidth * kHeight * gpu::kRgbaBytesPerPixel;
        Uint32 offset = 0;
        auto* data = gpu::MapUploadTransfer(2U * kBytes, offset);
        if (!data)
        {
            return false;
        }
        std::fill_n(data, 2U * kBytes, 0);
        paint(data, data + kBytes);
        auto& res = gpu::ActiveGPU().res;
        SDL_UnmapGPUTransferBuffer(res.device.get(), res.upload_transfer.Get());
        return gpu::UploadTransferToTexture(mask, offset, kWidth, view.rect) &&
               gpu::UploadTransferToTexture(depth, offset + kBytes, kWidth, view.rect);
    };
    const auto sample = [&](int px, int py, const auto& paint, bool ambient = false)
    {
        if (!upload(paint))
        {
            return -1;
        }
        SDL_GPUTexture* vis = nullptr;
        auto* gather =
            gpu::GatherAoShadow(gpu::AcquireCmd(), view, scene, mask, cones ? mask : clear, cones,
                                depth, {}, phase, 1.0F, mod, !ambient || mod.trace[0] > 0.0F, vis);
        auto* target = ambient ? gather : vis;
        std::array<std::uint8_t, 4> pixel{};
        return target && gpu::DownloadTextureRegion(target, px, py, 1, 1, pixel.data())
                   ? static_cast<int>(pixel[ambient ? 3 : 1])
                   : -1;
    };
    const auto visibility = [&](std::uint8_t tag, std::uint8_t strip_z, bool wall, int columns = 3)
    {
        // Depth is normalized to the flat receiver. Store it in red so the
        // small fixture can use the same upload format on all adapters.
        return sample(kReceiver, kRow,
                      [&](auto* data, auto* z)
                      {
                          for (int y = 0; y < kHeight; ++y)
                          {
                              for (int x = 0; x < kWidth; ++x)
                              {
                                  const bool strip = x > kWall && x <= kWall + columns;
                                  const auto i = GridIdx(x, y, kWidth) * gpu::kRgbaBytesPerPixel;
                                  data[i + 3] = strip ? tag : kFloor;
                                  z[i] = strip ? strip_z : kFloor;
                              }
                              if (wall)
                              {
                                  z[GridIdx(kWall, y, kWidth) * gpu::kRgbaBytesPerPixel] = kRaised;
                              }
                          }
                      });
    };
    const int blocked = visibility(kFloor, kFloor, true);
    CHECK(blocked == 0);
    mod.shadow_params[3] = kDetails;
    CHECK(visibility(kFloor, kFloor, true) == 255);
    mod.shadow_params[3] = kDetails | kModernShadowsOnly;
    for (const auto tag : {kSpell, kActor})
    {
        // The narrow strip shares a four-cell test with the wall. The wider
        // strip spans the whole eight-step refinement budget.
        for (const int columns : {3, 8})
        {
            CHECK(visibility(tag, kRaised, true, columns) == blocked);
            CHECK(visibility(tag, kRaised, false, columns) == 255);
        }
    }
    CHECK(visibility(0, 0, true) == 255);

    // The projected foot is on the floor, then hidden behind a tabletop.
    // The same sprite outline must cast only on the support at its own depth.
    depth = gpu::EnsurePostTarget(depths, kWidth, kHeight, SDL_GPU_TEXTUREFORMAT_R16_FLOAT);
    CHECK(depth != nullptr);
    if (!depth)
    {
        return;
    }
    mod.shadow_params[0] = 1.0F;
    constexpr int kCenter = kWidth / 2;
    constexpr int kFeet = kRow + 2;
    constexpr std::uint16_t kUnit = 15U << 10U; // Binary16 1.0
    constexpr std::uint16_t kOnFloor = (1U << 15U) | kUnit;
    constexpr std::uint16_t kBehind = kOnFloor + 64U; // Negative Z at 1.0625
    int partition = -1;
    std::uint8_t overlap = 0;
    std::array<int, kHeight - kFeet> descent{};
    const auto foot = [&](std::uint16_t actor_z, std::uint8_t surface, int rise = 0,
                          int toe_distance = 0, int offset_x = 0, int offset_y = 1,
                          bool toe_only = false, int below_anchor = 0, bool head_only = false)
    {
        return sample(
            kCenter + offset_x, kFeet + offset_y,
            [&](auto* data, auto* z)
            {
                for (int y = 0; y < kHeight; ++y)
                {
                    for (int x = 0; x < kWidth; ++x)
                    {
                        const bool pose =
                            toe_only ? (x == kCenter && y == kFeet - 1)
                                     : std::abs(std::abs(x - kCenter) - toe_distance) <= 2 &&
                                           y >= 2 && y < (head_only ? kFeet - 4 : kFeet);
                        const auto i = GridIdx(x, y, kWidth);
                        if (overlap && y == kFeet && std::abs(x - kCenter) <= 10)
                        {
                            const std::uint16_t foreground = overlap == kActor ? kOnFloor - 64 : 0;
                            std::memcpy(z + i * sizeof(foreground), &foreground,
                                        sizeof(foreground));
                            data[i * gpu::kRgbaBytesPerPixel + 3] = overlap;
                            continue;
                        }
                        const auto row = static_cast<std::size_t>(std::max(0, y - kFeet));
                        const int floor = kUnit + (kFeet - y) * rise - descent[row];
                        const auto plane =
                            pose ? actor_z
                                 : static_cast<std::uint16_t>(x == partition ? kUnit - 64 : floor);
                        std::memcpy(z + i * sizeof(plane), &plane, sizeof(plane));
                        data[i * gpu::kRgbaBytesPerPixel] = incident;
                        const int height = kFeet - y - (toe_only ? 1 : below_anchor);
                        data[i * gpu::kRgbaBytesPerPixel + 3] =
                            pose ? static_cast<std::uint8_t>(88 + height) : surface;
                    }
                }
            },
            toe_distance > 0 || toe_only);
    };
    const int on_floor = foot(kOnFloor, kFloor);
    CHECK(on_floor >= 0);
    CHECK(on_floor < 200);
    CHECK(foot(0, kFloor) == on_floor);
    CHECK(foot(kBehind, kFloor) == 255);

    // Deck and rail share a material. The deck recedes towards the top
    // of the view and supports only an actor at its own depth.
    constexpr std::uint8_t kDeck = 240;
    constexpr int kReceding = 8;
    const auto aboard = foot(kOnFloor, kDeck, kReceding);
    CHECK(aboard >= 0);
    CHECK(aboard < 200);
    CHECK(foot(kBehind, kDeck, kReceding) == 255);
    CHECK(foot(kOnFloor, kDeck, -kReceding) == 255);
    CHECK(foot(kOnFloor, kDeck) == 255);

    // A ray between painted limbs must not shadow the same billboard.
    // A nearer sprite can still cast even when their feet share one row.
    mod.pos_zr[0][2] = 63.0F / 64.0F;
    const auto limb = [&](std::uint16_t blocker, int gap, int height)
    {
        return sample(
            kReceiver, kRow,
            [&](auto* data, auto* z)
            {
                for (int y = 0; y < kHeight; ++y)
                {
                    for (int x = 0; x < kWidth; ++x)
                    {
                        const bool left = x >= kWall && x <= kCenter;
                        const bool right = x > kCenter + gap && x <= kReceiver + 1;
                        const auto i = GridIdx(x, y, kWidth);
                        const std::uint16_t plane = left ? blocker : (right ? kOnFloor : kUnit);
                        std::memcpy(z + i * sizeof(plane), &plane, sizeof(plane));
                        data[i * gpu::kRgbaBytesPerPixel + 3] =
                            left ? 91 : (right ? static_cast<std::uint8_t>(91 + height) : kFloor);
                    }
                }
            });
    };
    constexpr std::uint16_t kNearer = kOnFloor - 16U; // Negative Z at 127/128
    CHECK(limb(kOnFloor, 3, 0) == 255);
    CHECK(limb(kOnFloor, 0, 6) == 255);
    CHECK(limb(kNearer, 0, 0) == blocked);

    // In a room without directional or local light the two boots still
    // share soft shade across their stance, including on moving decks.
    constexpr int kBootOffset = 6;
    mod.shadow_params[3] = kModernShadowsOnly;
    mod.trace[0] = 0;
    view.ubo.preset = 0;
    CHECK(gpu::LightAoFormat() == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    const int middle = foot(kOnFloor, kFloor, 0, kBootOffset);
    CHECK(middle > 45);
    // A taller actor or spell can hide both boots without moving the floor.
    for (const auto tag : {kActor, kSpell})
    {
        overlap = tag;
        CHECK(foot(kOnFloor, kFloor, 0, kBootOffset) > 45);
        CHECK(foot(kBehind, kFloor, 0, kBootOffset) == 0);
    }
    overlap = 0;
    CHECK(foot(kOnFloor, kDeck, kReceding, kBootOffset) > 45);
    CHECK(foot(kBehind, kFloor, 0, kBootOffset) == 0);
    CHECK(foot(kOnFloor, kDeck, -kReceding, kBootOffset) == 0);
    // The base of a large combatant extends five rows past its first
    // zero-height row. Only a floor receding to the anchor supports it.
    mod.dom_light_params[2] = 1.0F;
    constexpr std::uint16_t kRaisedAnchor = kOnFloor + 40U;
    CHECK(foot(kRaisedAnchor, kFloor, 16, 1, 0, 0, false, 6) > 45);
    CHECK(foot(kRaisedAnchor, kFloor, 0, 1, 0, 0, false, 6) == 0);
    CHECK(foot(kBehind + 40U, kFloor, 16, 1, 0, 0, false, 6) == 0);
    mod.dom_light_params[2] = 0.0F;
    for (const int side : {-1, 1})
    {
        const int heel = side * kBootOffset;
        const int core = foot(kOnFloor, kFloor, 0, kBootOffset, heel);
        const int rim = foot(kOnFloor, kFloor, 0, kBootOffset, heel + side * 8);
        CHECK(core > middle);
        CHECK(rim > 0);
        CHECK(rim < middle);
    }
    // A one-pixel toe must ground every phase of the gather footprint.
    // These samples lie off the narrow cast, on one continuous receiver.
    for (int dy : {1, 2, 3})
    {
        for (int dx : {-5, -4, -3, 3, 4, 5})
        {
            CHECK(foot(kOnFloor, kFloor, 0, 0, dx, dy, true) > 10);
        }
    }
    // Both soles and the intervening floor stay grounded even when the sun
    // points across the stance. A hidden stance cannot mark the ledge above it.
    mod.key = {0.0F, -1.0F, 0.0F, 0.08F};
    for (int x = -kBootOffset; x <= kBootOffset; ++x)
    {
        CAPTURE(x);
        CHECK(foot(kOnFloor, kFloor, 0, kBootOffset, x, 0) > 35);
        CHECK(foot(kBehind, kFloor, 0, kBootOffset, x, 0) == 0);
    }
    mod.key = {};
    // No solar clock may stretch the silhouette in an enclosed room.
    phase = 0.25F;
    const int midday = foot(kOnFloor, kFloor, 0, 1, 3, 4);
    phase = 0.75F;
    CHECK(foot(kOnFloor, kFloor, 0, 1, 3, 4) == midday);
    phase = 0.0F;
    // The last opaque row is one row above the anchor. The next floor
    // starts one row below it, leaving a single planted tread.
    descent = {0, 96, 96, 96, 96, 96};
    CHECK(foot(kOnFloor, kFloor, 0, kBootOffset, 0, 0) > 35);
    CHECK(foot(kOnFloor, kFloor, 0, kBootOffset, 0, 2) == 0);
    descent = {};
    // Two small steps or a ramp onto a landing keep the silhouette connected.
    // The same total drop at a single edge separates the lower floor.
    const auto landing = [&] { return foot(kOnFloor, kFloor, 0, 1, 0, 4); };
    const int level = landing();
    CHECK(level > 0);
    descent = {0, 0, 48, 48, 96, 96};
    CHECK(landing() > level / 2);
    descent = {0, 32, 64, 96, 96, 96};
    CHECK(landing() > level / 2);
    descent = {0, 0, 0, 96, 96, 96};
    CHECK(landing() == 0);
    descent = {};
    // The same C0 irradiance can arrive from opposite directions. A level-one
    // cone behind a wall must have no influence when C0 receives nothing.
    constexpr int kSectors = 8;
    constexpr int kTileWidth = kWidth / 2;
    constexpr int kAtlasWidth = kSectors * kTileWidth;
    constexpr int kAtlasHeight = kHeight / 2;
    gpu::PostPassResource angular{};
    cones = gpu::EnsurePostTarget(angular, kAtlasWidth, kAtlasHeight);
    CHECK(cones != nullptr);
    if (!cones)
    {
        return;
    }
    const auto direct = [&](bool east)
    {
        constexpr Uint32 kBytes = kAtlasWidth * kAtlasHeight * gpu::kRgbaBytesPerPixel;
        Uint32 offset = 0;
        auto* data = gpu::MapUploadTransfer(kBytes, offset);
        if (!data)
        {
            return false;
        }
        std::fill_n(data, kBytes, 0);
        for (int y = 0; y < kAtlasHeight; ++y)
        {
            for (int x = 0; x < kAtlasWidth; ++x)
            {
                const int sector = x / kTileWidth;
                if (east ? sector == 6 || sector == 7 : sector == 4 || sector == 5)
                {
                    data[GridIdx(x, y, kAtlasWidth) * gpu::kRgbaBytesPerPixel] = 96;
                }
            }
        }
        auto& res = gpu::ActiveGPU().res;
        SDL_UnmapGPUTransferBuffer(res.device.get(), res.upload_transfer.Get());
        return gpu::UploadTransferToTexture(cones, offset, kAtlasWidth,
                                            {0, 0, kAtlasWidth, kAtlasHeight});
    };
    view.ubo.preset = 1;
    view.ubo.pad = 1;
    const auto sides = [&]
    { // Four rows below the boots isolate the silhouette from the stance pool.
        return std::array{foot(kOnFloor, kFloor, 0, 1, -5, 4), foot(kOnFloor, kFloor, 0, 1, 5, 4),
                          foot(kOnFloor, kFloor, 0, 1, 0, 4)}; };
    const auto castFrom = [&](bool east)
    {
        CHECK(direct(east));
        incident = 0;
        const auto occluded = sides();
        incident = 10;
        const auto lit = sides();
        mod.key = {0.0F, -1.0F, 0.0F, 0.08F};
        phase = 0.25F;
        const auto noon = sides();
        phase = 0.75F;
        const auto night = sides();
        mod.key = {};
        return std::array{occluded, lit, noon, night};
    };
    const auto east = castFrom(true);
    const auto west = castFrom(false);
    CHECK(east[0] == west[0]);
    CHECK(east[2] == west[2]);
    CHECK(east[2][2] > 0);
    CHECK(east[0][2] > 0);
    for (const auto pose : {1U, 3U})
    {
        CHECK(east[pose][0] > east[pose][1] + 30);
        CHECK(west[pose][1] > west[pose][0] + 30);
    }

    // A window beyond the direct pool still orients the pose. A thin
    // partition stops that cue, as does replacing the window with a spell.
    view.ubo.preset = 0;
    incident = 0;
    const auto edge = [&](int dx) { return foot(kOnFloor, kFloor, 0, 1, dx); };
    constexpr int kBesideBoot = 4;
    const int soft = edge(-kBesideBoot);
    mod.trace[0] = 1;
    for (const int side : {-1, 1})
    {
        mod.pos_zr[0] = {kCenter + 0.5F + static_cast<float>(14 * side), 0.5F, 1, 7.25F};
        mod.local_params[0] = {1, 0.12F, 0, 0};
        const int behind = -kBesideBoot * side;
        CHECK(edge(behind) > soft + 10);
        CHECK(edge(behind) > edge(-behind) + 10);
        partition = kCenter + 9 * side;
        CHECK(edge(behind) == soft);
        partition = -1;
        mod.local_params[0][2] = 1;
        CHECK(edge(behind) == soft);
        // A foreground light outside its pool cannot act as an elevated
        // window and pull just one limb away from the contact patch.
        mod.local_params[0][2] = 0;
        mod.pos_zr[0][1] = kHeight - 0.5F;
        CHECK(edge(behind) == soft);
    }

    // At a grazing angle the projected height points sideways. Both edges of
    // the head must survive on the floor, and neither can land on a nearer prop.
    mod.ground_axis_count = {0, 0.8660254F, 0.5F, 1};
    mod.casters[0] = {kCenter + 0.5F, kFeet + 0.5F, 1.0F,
                      4.0F * platform::gfx::FieldCaster::kExtentRadix + 8.0F};
    for (const int side : {-1, 1})
    {
        mod.pos_zr[0] = {kCenter + 0.5F + static_cast<float>(14 * side), kFeet + 0.5F, 1, 24};
        for (const int across : {-1, 1})
        {
            const auto outline = [&]
            { return foot(kOnFloor, kFloor, 0, 1, -3 * side, across, false, 0, true); };
            const int cast = outline();
            // The stance straddles the lip. The nearer floor at its center
            // must not erase the silhouette from either supported side.
            partition = kCenter;
            CHECK(outline() > 0);
            partition = -1;
            mod.casters[0][2] = 1.0625F;
            const int hidden = outline();
            CHECK(cast > hidden + 20);
            mod.casters[0][2] = 1.0F;
        }
        // Lift the same point source straight up the world vertical. A higher
        // source must pull the projected head back toward the feet.
        const auto reach = [&](float height)
        {
            const float z = 1.0F - height * mod.ground_axis_count[2] / mod.view[2];
            mod.pos_zr[0] = {kCenter + (0.5F + static_cast<float>(14 * side)) / z,
                             kRow + (kFeet + 0.5F - kRow - height * mod.ground_axis_count[1]) / z,
                             z, 90};
            return foot(kOnFloor, kFloor, 0, 1, -6 * side, 1, false, 0, true);
        };
        CHECK(reach(25.0F) > reach(55.0F) + 20);
    }
    mod.ground_axis_count = {};

    // A half-pixel widescreen crop must keep a lamp centered. An uncovered
    // column keeps its own paint without a bright halo on the night floor.
    constexpr int kSpan = 2 * (kWidth - 1);
    gpu::PostPassResource pass{};
    auto* out = gpu::EnsurePostTarget(pass, kSpan, 1);
    auto* shader = gpu::EnsurePostPipeline(
        pass, platform::gfx::kFieldEffectsSpv, platform::gfx::kFieldEffectsSpvLen,
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, gpu::kFieldEffectsSamplers, gpu::kFieldEffectsUbos);
    const bool ready = shader && out &&
                       upload(
                           [&](auto* data, auto*)
                           {
                               for (int i = 0; i < kWidth * kHeight; ++i)
                               {
                                   const int x = i % kWidth;
                                   data[4 * i] = x == kReceiver ? kFloor : 0;
                                   data[4 * i + 3] = x == kWall ? 0 : kFloor;
                               }
                           });
    CHECK(ready);
    if (!ready)
    {
        return;
    }
    auto* sampler = gpu::ActiveGPU().res.sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, gpu::kFieldEffectsSamplers> inputs = {
        {{scene, sampler}, {mask, sampler}, {depth, sampler}, {clear, sampler}}};
    constexpr unsigned kDaylight = 1U << 16U;
    gpu::FieldUbo field{.base = {.src_w = 1,
                                 .src_h = 1,
                                 .tex_w = 0.5F,
                                 .dst_w = kWidth - 1,
                                 .dst_h = kHeight,
                                 .preset = kDaylight},
                        .extra_w = 0.75F};
    const gpu::FieldModUbo sky{.tint_params = {1, 1, 1, 0}};
    auto frame_ctx = platform::gfx::DefaultFrameRenderContext();
    frame_ctx.skyGradeParams = {0.0F, 0.0F, 0.0F, 1.0F};
    const std::array<SDL_GPUTexture*, 1> f_targets = {out};
    const std::array<gpu::UniformBufferSlice, 3> f_ubos = {{
        {&field, static_cast<Uint32>(sizeof(field))},
        {&sky, static_cast<Uint32>(sizeof(sky))},
        {&frame_ctx, static_cast<Uint32>(sizeof(frame_ctx))},
    }};
    gpu::DrawFullscreenPassEx(gpu::AcquireCmd(), shader, f_targets, true, {0, 0, kSpan, 1}, inputs,
                              f_ubos);
    std::array<std::uint8_t, kSpan * gpu::kRgbaBytesPerPixel> row{};
    CHECK(gpu::DownloadTextureRegion(out, 0, 0, kSpan, 1, row.data()));
    const auto red = [&](int x)
    { return row.at(static_cast<std::size_t>(x) * gpu::kRgbaBytesPerPixel); };
    CHECK(red(2 * kWall) == 112);
    CHECK(red(2 * kWall - 2) == red(4));
    CHECK(red(2 * kWall + 1) == red(4));
    CHECK(red(2 * kReceiver) > red(4));
    CHECK(red(2 * kReceiver - 1) == red(2 * kReceiver));
}

void CheckDeckPenumbra(const auto& render)
{
    namespace gpu = platform::gfx::detail;
    using Pixel = std::array<std::uint8_t, 4>;
    // The clear column shares the edge of a penumbra on a receding deck.
    // The same material on a vertical wall cannot pick up that shadow.
    const auto upload = [](gpu::PostPassResource& slot,
                           std::array<Pixel, 4> pixels) -> SDL_GPUTexture*
    {
        auto* texture = gpu::EnsurePostTarget(slot, 2, 2);
        Uint32 offset = 0;
        auto* data = gpu::MapUploadTransfer(sizeof(pixels), offset);
        if (!data)
        {
            return nullptr;
        }
        std::memcpy(data, pixels.data(), sizeof(pixels));
        auto& res = gpu::ActiveGPU().res;
        SDL_UnmapGPUTransferBuffer(res.device.get(), res.upload_transfer.Get());
        return texture && gpu::UploadTransferToTexture(texture, offset, 2, {0, 0, 2, 2}) ? texture
                                                                                         : nullptr;
    };
    gpu::PostPassResource tags{}, depths{}, shade{};
    constexpr Pixel kDeck{0, 0, 0, 240};
    constexpr Pixel kShadow{0, 0, 0, 192};
    constexpr Pixel kFar{255}, kNear{253};
    auto* deck = upload(tags, {kDeck, kDeck, kDeck, kDeck});
    auto* shadows = upload(shade, {kShadow, Pixel{}, kShadow, Pixel{}});
    auto* depth = upload(depths, {kFar, kFar, kNear, kNear});
    CHECK((deck && shadows && depth));
    if (!deck || !shadows || !depth)
    {
        return;
    }
    const auto slope = render(deck, shadows, depth);
    const auto rail = render(deck, shadows, nullptr);
    CHECK(rail[1][0] == 112);
    CHECK(slope[0][0] < slope[1][0]);
    CHECK(slope[1][0] < rail[1][0]);
}

// An indoor matte surface sees two lamps through the same neutral cascade field.
// Only the hidden lamp's channel may dim, even with specular shading disabled.
void CheckLightReceivers()
{
    namespace gpu = platform::gfx::detail;
    using Pixel = std::array<std::uint8_t, 4>;
    gpu::PostPassResource pass{};
    gpu::PostPassResource bloom_pass{};
    auto* out = gpu::EnsurePostTarget(pass, 2U, 2U);
    auto* bloom_out = gpu::EnsurePostTarget(bloom_pass, 2U, 2U, gpu::BloomMipFormat());
    auto* pipeline = gpu::EnsurePostPipeline(
        pass, platform::gfx::kLightCompositeSpv, platform::gfx::kLightCompositeSpvLen,
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 9U, 4U, gpu::BloomMipFormat());
    auto cmd = gpu::AcquireCmd();
    gpu::GPUTextureHandle wall, mask, gather, partial, normals;
    auto* scene = gpu::EnsureFallbackTex(cmd, wall, {112, 112, 112, 255});
    auto* floor = gpu::EnsureFallbackTex(cmd, mask, {0, 0, 0, 255});
    auto* clear = gpu::EnsureFallbackTex(cmd, gather, {});
    auto* blocked = gpu::EnsureFallbackTex(cmd, partial, {255, 0, 255, 255});
    auto* normal = gpu::EnsureFallbackTex(cmd, normals, {128, 128, 255, 1});
    auto* white = gpu::EnsureWhiteFallbackTex(cmd);
    const bool ready =
        pipeline && out && bloom_out && scene && floor && clear && blocked && normal && white;
    CHECK(ready);
    if (!ready)
    {
        return;
    }

    gpu::PresentUbo ubo{
        .src_w = 1, .src_h = 1, .dst_w = 1, .dst_h = 1, .preset = 1, .disp_h = 1, .disp_w = 1};
    gpu::LightCompositeModUbo mod{};
    constexpr int kDetails = 1;
    constexpr int kModernShadows = 2;
    constexpr int kModernLighting = 4;
    constexpr int kDiorama = kDetails | kModernShadows | kModernLighting;
    mod.modern_params[1] = kDiorama;
    mod.depth_wet_params = {0, 1, 1, 1};
    mod.view = {0.5F, 0.5F, 1, 1};
    mod.key = {};
    mod.local_ctrl = {2, 1, 0, 0};
    mod.pos_zr[0] = {-4, 0, 1, 32};
    mod.pos_zr[1] = {5, 0, 1, 32};
    mod.linear_rgbi[0] = {1, 0, 0, 1};
    mod.linear_rgbi[1] = {0, 0, 1, 1};
    auto* shadows = clear;
    auto* depth = white;
    const auto receive =
        [&](SDL_GPUTexture* albedo, SDL_GPUTexture* material, SDL_GPUTexture* visibility, int side)
    {
        auto* sampler = gpu::ActiveGPU().res.sampler.Get();
        const std::array<SDL_GPUTextureSamplerBinding, 9> inputs = {{{albedo, sampler},
                                                                     {material, sampler},
                                                                     {albedo, sampler},
                                                                     {shadows, sampler},
                                                                     {normal, sampler},
                                                                     {depth, sampler},
                                                                     {visibility, sampler},
                                                                     {clear, sampler},
                                                                     {clear, sampler}}};
        auto fctx = platform::gfx::DefaultFrameRenderContext();
        const int mflags = static_cast<int>(mod.modern_params[1] + 0.5F);
        fctx.sceneFlags =
            platform::gfx::kSceneFlagIndoor |
            ((mflags & kDetails) != 0 ? platform::gfx::kSceneFlagDetails : 0U) |
            ((mflags & kModernShadows) != 0 ? platform::gfx::kSceneFlagModernShadows : 0U) |
            ((mflags & kModernLighting) != 0 ? platform::gfx::kSceneFlagModernLighting : 0U);
        fctx.lightingBudget.giCeiling = 0.38F;
        gpu::CompositeStyleBundleUbo bundle{};
        bundle.style = platform::gfx::DefaultStylizedShading();
        bundle.style.coolShadowTint.w = 0.28F;
        bundle.style.warmKeyTint.w = 0.0F;
        bundle.style.velvetCoolTint.w = 0.0F;
        bundle.style.velvetWarmTint.w = 0.0F;
        bundle.style.mineralStopA.w = 0.0F;
        bundle.aura = platform::gfx::DefaultAuraStyle();
        const std::array<SDL_GPUTexture*, 2> targets = {out, bloom_out};
        const std::array<gpu::UniformBufferSlice, 4> ubos = {{
            {&ubo, static_cast<Uint32>(sizeof(ubo))},
            {&mod, static_cast<Uint32>(sizeof(mod))},
            {&fctx, static_cast<Uint32>(sizeof(fctx))},
            {&bundle, static_cast<Uint32>(sizeof(bundle))},
        }};
        gpu::DrawFullscreenPassEx(gpu::AcquireCmd(), pipeline, targets, true, {0, 0, side, side},
                                  inputs, ubos);
        std::array<std::uint8_t, 4 * sizeof(Pixel)> result{};
        CHECK(gpu::DownloadTextureRegion(out, 0, 0, side, side, result.data()));
        return std::bit_cast<std::array<Pixel, 4>>(result);
    };
    const auto render = [&](SDL_GPUTexture* visibility, int side)
    { return receive(scene, floor, visibility, side); };
    const auto sample = [&](SDL_GPUTexture* visibility) { return render(visibility, 1)[0]; };
    const auto both = sample(white);
    // Neither lamp emits green. Only diffuse cascade return lifts the neutral paint.
    CAPTURE(static_cast<int>(both[1]));
    CHECK((both[1] >= 130 && both[1] <= 132));
    // A broad bed of coals returns less light than two isolated lamps.
    constexpr int kMoltenBed = 1 << 6;
    mod.modern_params[1] = kDiorama | kMoltenBed;
    const auto molten = sample(white);
    CHECK((molten[1] > 112 && molten[1] < both[1]));
    mod.modern_params[1] = kDiorama;
    const auto blue = sample(blocked);
    CHECK((blue[0] > 112 && blue[0] < both[0] && blue[2] == both[2]));
    std::swap(mod.linear_rgbi[0], mod.linear_rgbi[1]);
    const auto red = sample(blocked);
    CHECK((red[2] > 112 && red[2] < both[2] && red[0] == both[0]));
    mod.local_ctrl[1] = 0;
    CHECK(sample(blocked) == both);
    mod.local_ctrl[1] = 1;
    mod.pos_zr[0][3] = 2;
    CHECK(sample(blocked) == both);
    // Details keeps bounce, but the local lamp highlight follows Modern World Lighting.
    mod.modern_params[0] = 1;
    const auto lit = sample(white);
    mod.modern_params[1] = kDetails | kModernShadows;
    CHECK(lit[0] > sample(white)[0]);

    // The mask ends halfway through a 2x2 derivative quad. Its covered column
    // must keep the same highlight as the interior of a flat, glossy surface.
    mod = {};
    mod.mat_ground = {0.20F, 0.35F, 0, 0};
    mod.gain_rim_ao[3] = 1;
    mod.sun_dir_pad = {0, 0, 1, 0};
    mod.modern_params = {1, kDiorama, 0, 0};
    mod.key = {0, 0, -1, 0};
    ubo.preset = 0;
    ubo.disp_h = 0;
    ubo.disp_w = 0;
    const auto interior = render(white, 2);
    ubo.dst_w = 2;
    const auto edge = render(white, 2);
    CHECK(interior[0][0] > 112);
    CHECK(edge[0] == interior[0]);
    CHECK(edge[2] == interior[2]);
    CHECK(edge[1][0] == 112);
    CHECK(edge[3][0] == 112);
    mod.key = {};
    CHECK(render(white, 2)[0] == edge[1]);
    CheckReceiverVisibility(scene, clear);

    // A fully wet porous floor and a polished tile must remain distinct.
    gpu::GPUTextureHandle polished, stone;
    mod.key = {0, 0, -1, 0};
    mod.depth_wet_params = {1, 0, 1, 1};
    ubo.dst_w = 1;
    normal = gpu::EnsureFallbackTex(gpu::AcquireCmd(), polished, {128, 128, 45, 128});
    const auto glaze = sample(white);
    normal = gpu::EnsureFallbackTex(gpu::AcquireCmd(), stone, {128, 128, 240, 128});
    CHECK(glaze[0] > sample(white)[0]);
    normal = normals.Get();

    // A one-texel swatch receives uniform incident light. The actor owns the
    // combined reflected and decorative highlight budget even on an HDR target.
    ubo.dst_w = 1;
    ubo.preset = 1;
    ubo.disp_w = 3;
    ubo.pad = 4;
    mod.mat_actor = {0.35F, 0, 0, 1};
    mod.gain_rim_ao[0] = 1;
    mod.eye_candy_params[3] = 1;
    mod.modern_params[1] = kModernShadows | kModernLighting;
    mod.depth_wet_params = {0, 1, 1, 1};
    mod.view = {0.5F, 0.5F, 1, 1};
    mod.key = {0, 0, -1, 0};
    mod.local_ctrl[1] = 1;
    const auto swatch = [&](Pixel paint, std::uint8_t code, SDL_GPUTexture* visibility)
    {
        gpu::GPUTextureHandle cloth, tag;
        auto* albedo = gpu::EnsureFallbackTex(gpu::AcquireCmd(), cloth, paint);
        auto* material = gpu::EnsureFallbackTex(gpu::AcquireCmd(), tag, {0, 0, 0, code});
        CHECK((albedo && material));
        return albedo && material ? receive(albedo, material, visibility, 1)[0] : Pixel{};
    };
    constexpr std::uint8_t kHem = 68;
    constexpr std::uint8_t kInterior = 96;
    for (float headroom : {1.0F, 4.0F})
    {
        mod.hdr_shadow_params[0] = headroom;
        CAPTURE(headroom);
        for (const Pixel ink : {Pixel{24, 16, 32, 255}, Pixel{224, 152, 112, 255},
                                Pixel{72, 152, 240, 255}, Pixel{248, 248, 248, 255}})
        {
            const auto face = swatch(ink, kInterior, white);
            CHECK(std::equal(ink.begin(), ink.begin() + 3, face.begin()));
        }
        // 6 percent of painted linear light, with a ceiling of 2.5 percent
        // of paper white, rounded to the closest 8-bit display value.
        for (const auto value : {112U, 208U})
        {
            const auto c = static_cast<std::uint8_t>(value);
            const auto cloth = swatch({c, c, c, 255}, kHem, white);
            const float color = std::pow(static_cast<float>(c) / 255.0F, 2.2F);
            const float limit = color + std::min(0.025F, 0.06F * color);
            const auto top = std::lround(255.0F * std::pow(limit, 1.0F / 2.2F));
            CHECK(cloth[0] > c);
            CHECK(*std::max_element(cloth.begin(), cloth.begin() + 3) <= top);
            const auto shaded = swatch({c, c, c, 255}, kHem, clear);
            CHECK(*std::max_element(shaded.begin(), shaded.begin() + 3) < c);
        }
    }

    ubo = {.src_w = 1, .src_h = 1, .dst_w = 2, .dst_h = 2, .disp_h = 1};
    mod = {};
    mod.modern_params[1] = kModernShadows;
    mod.depth_wet_params = {0, 1, 256, 1};
    mod.view = {1, 1, 256, 1};
    CheckDeckPenumbra(
        [&](SDL_GPUTexture* deck, SDL_GPUTexture* casts, SDL_GPUTexture* plane)
        {
            shadows = casts;
            depth = plane ? plane : white;
            return receive(scene, deck, white, 2);
        });
}

// A white sprite and an identical patch of scenery share a dark floor. With
// no lighting or field effects, only scenery may seed either standalone halo.
void CheckStandaloneGlow()
{
    using namespace platform::gfx;
    SetAspectMode(static_cast<int>(AspectMode::Stretch));
    SetSceneLighting(0, 0);
    SetFieldEffects({});
    SetGlowColors({-1, -1, -1, -1});
    for (int scale : {1, 2, 3, 4})
    {
        CAPTURE(scale);
        BeginCanvas(static_cast<unsigned>(scale));
        auto* lamp = AllocPrim<TILE>();
        SetTile(lamp);
        setRGB0(lamp, 255, 255, 255);
        setXY0(lamp, 80, 90);
        setWH(lamp, 12, 24);
        const int width = kSwapBufferWidth * scale;
        const auto capture = [&](int bloom, DisplayEffect effect, bool outlines = false)
        {
            SetPostEffects({.bloom = bloom, .sprite_contours = outlines});
            SetDisplayEffect(static_cast<int>(effect));
            DrawLightScene(false, 80, 0, {255, 255, 255}, {lamp});
            const auto& page = detail::ActiveGPU().present.pages[0];
            CHECK_FALSE(page.light);
            CHECK_FALSE(page.scene_depth);
            return CapturePresentVec(width, kSwapBufferHeight * scale);
        };
        const auto plain = capture(0, DisplayEffect::None);
        const auto vram = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
        const auto halo = capture(0, DisplayEffect::SelectiveGlow);
        const auto bloom = capture(3, DisplayEffect::None);
        const int left = kLightActorRect.x * scale;
        const int top = kLightActorRect.y * scale;
        const int right = left + kLightActorRect.w * scale - 1;
        const int bottom = top + kLightActorRect.h * scale - 1;
        const auto actor_edge = GridIdx(left - 1, 103 * scale, width) * 3U;
        const auto lamp_edge = GridIdx(80 * scale - 1, 103 * scale, width) * 3U;
        for (const auto* lit : {&halo, &bloom})
        {
            CHECK(std::memcmp(&plain.at(actor_edge), &lit->at(actor_edge), 3U) == 0);
            CHECK(lit->at(lamp_edge) > plain.at(lamp_edge));
        }
        const auto outlines = capture(0, DisplayEffect::None, true);
        const auto corner = GridIdx(left, top, width) * 3U;
        if (scale == 1)
        {
            CHECK((outlines == plain));
        }
        else
        {
            CHECK(outlines.at(corner) < plain.at(corner));
            CHECK(outlines.at(corner) > plain.at(corner - 3U));
            // Only the perimeter of the actor can change. The equally bright lamp,
            // the actor's interior and every background sample remain exact.
            int stray = 0;
            for (std::size_t i = 0; i < plain.size(); i += 3U)
            {
                if (std::memcmp(&plain.at(i), &outlines.at(i), 3U) != 0)
                {
                    const int x = static_cast<int>(i / 3U) % width;
                    const int y = static_cast<int>(i / 3U) / width;
                    if (std::min({x - left, right - x, y - top, bottom - y}) != 0)
                    {
                        ++stray;
                    }
                }
            }
            CHECK(stray == 0);
            CHECK(std::memcmp(&plain.at(actor_edge), &outlines.at(actor_edge), 6U) == 0);
        }
        CHECK((capture(0, DisplayEffect::None) == plain));
        CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == vram);
        SetPostEffects({});
    }
    SetAspectMode(static_cast<int>(AspectMode::Fit));
}

void CheckDioramaLighting()
{
    using namespace platform::gfx;
    const auto draw = [](LightControls controls, int rc = 0)
    {
        SetSceneLighting(rc, 0, controls);
        DrawLightScene(false, 100, 0, {96, 112, 112});
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto red = [](int x, int y) { return GridIdx(x, y, kSwapBufferWidth) * 3U; };
    const auto plain = draw({});
    const auto contact = draw({.contact_shadows = 2, .diorama_details = true});
    CHECK(contact.at(red(186, 114)) < plain.at(red(186, 114)));
    CHECK(contact.at(red(186, 119)) == plain.at(red(186, 119)));
    CHECK(contact.at(red(179, 100)) == plain.at(red(179, 100)));
    // Changing ambient paint must not modulate the character ink, raised props or the unlit user
    // interface.
    CHECK(draw({.base_light = 75}) == plain);
    const auto full = draw({.diorama_details = true}, 3);
    const auto dim = draw({.base_light = 75, .diorama_details = true}, 3);
    const auto blue_floor = red(24, 166) + 2U;
    CHECK(dim.at(blue_floor) < full.at(blue_floor));
    CHECK(dim.at(blue_floor) ==
          doctest::Approx(full.at(blue_floor) * std::pow(0.75F, 1.0F / 2.2F)).epsilon(0.02));
    for (auto sample : {red(186, 110), red(250, 90), red(109, 110), red(130, 160)})
    {
        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            CHECK(dim.at(sample + channel) == full.at(sample + channel));
        }
    }
    const auto id = UpsertRenderDynamicLight(
        {.x = 193.0F, .y = 120.0F, .radius = 55.0F, .intensity = 0.8F, .color_rgb = 255U << 16U});
    const auto direct = draw({}, 3);
    const auto modern_bounce = draw({.modern_lighting = true}, 3);
    const auto bounce = draw({.diorama_details = true}, 3);
    CHECK(modern_bounce.at(red(186, 111)) > direct.at(red(186, 111)));
    CHECK(bounce.at(red(186, 111)) > direct.at(red(186, 111)));
    CHECK(bounce.at(red(186, 111) + 2U) == direct.at(red(186, 111) + 2U));
    CHECK(bounce.at(red(186, 91)) == direct.at(red(186, 91)));
    if (detail::ActiveGPU().present.feature_caps.supports_hdr_float)
    {
        const auto blue = plain.at(red(24, 166) + 2U);
        CheckLinearScenePixel(detail::PostSlot::LightComposite, blue);
        SetFieldEffects({.depth_fog = 1});
        SetPostEffects({.bloom = 1});
        const auto linear = draw({.diorama_details = true}, 3);
        CheckLinearScenePixel(detail::PostSlot::FieldEffects, blue);
        CheckLinearScenePixel(detail::PostSlot::BloomUp, blue);
        CHECK(linear.at(red(24, 166) + 2U) == blue);
        int width = 0;
        int height = 0;
        auto* raw = AllocCapturedCompositeFrame(width, height);
        CHECK((raw != nullptr && width == kSwapBufferWidth && height == kSwapBufferHeight));
        if (raw != nullptr && width == kSwapBufferWidth && height == kSwapBufferHeight)
        {
            CHECK(raw[red(24, 166) + 2U] == blue);
        }
        std::free(raw);
        SetFieldEffects({});
        SetPostEffects({});
    }
    LightControls beams{.experimental_shadow_mode = 2, .diorama_details = true};
    const auto shaft = draw(beams, 3);
    CHECK(shaft.at(red(194, 139)) > bounce.at(red(194, 139)));
    CHECK(shaft.at(red(24, 166)) == bounce.at(red(24, 166)));
    CHECK(shaft.at(red(186, 111)) == bounce.at(red(186, 111)));
    SetRenderAtmosphereOverride({.shaft_strength = 0.0F});
    CHECK((draw(beams, 3) == bounce));
    ClearRenderAtmosphereOverride();
    SetFieldEffects({.ambient_particles = 2});
    const auto dust = draw(beams, 3);
    CHECK(dust != shaft);
    CHECK(dust.at(red(186, 111)) == shaft.at(red(186, 111)));
    CHECK(std::equal(dust.begin(), dust.begin() + red(0, 40), shaft.begin()));
    CHECK((draw(beams, 3) == dust));
    g_field_environment.frame += 30U;
    CHECK((draw(beams, 3) != dust));
    beams.reduced_motion = true;
    const auto still = draw(beams, 3);
    CHECK(still == shaft);
    g_field_environment.frame += 30U;
    CHECK((draw(beams, 3) == still));
    CHECK(RemoveRenderDynamicLight(id));
    const auto flickering = UpsertRenderDynamicLight({.x = 193.0F,
                                                      .y = 120.0F,
                                                      .radius = 55.0F,
                                                      .intensity = 0.8F,
                                                      .color_rgb = 255U << 16U,
                                                      .flicker_amp = 0.75F,
                                                      .flicker_hz = 1.0F});
    g_field_environment.frame = 0U;
    const auto steady = draw(beams, 3);
    g_field_environment.frame = 8U;
    CHECK((draw(beams, 3) == steady));
    beams.reduced_motion = false;
    SetFlashReduction(true);
    const auto muted = draw(beams, 3);
    g_field_environment.frame = 16U;
    CHECK((draw(beams, 3) == muted));
    SetFlashReduction(false);
    CHECK((draw(beams, 3) != muted));
    CHECK(RemoveRenderDynamicLight(flickering));
    SetFieldEffects({});
    SetSceneLighting(0, 0);

    // Modern shadows decoupled from diorama_details must cast visible projected shadows while
    // keeping unshadowed pixels at original brightness (no forced global darkness).
    const auto saved_env = g_field_environment;
    g_field_environment = MakeFieldEnv(SceneRoad, 1U);
    g_field_environment.light_atlas = SceneAtlasSanctuary;
    const auto draw_shadows = [](int shadows, LightControls controls)
    {
        SetSceneLighting(0, shadows, controls);
        DrawLightScene(false, 100, 0, {96, 112, 112});
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto bright_plain = draw_shadows(0, {});
    const auto modern_shadow =
        draw_shadows(1, {.base_light = 100, .shadow_strength = 55, .modern_shadows = true});
    const auto zero_shadow =
        draw_shadows(1, {.base_light = 100, .shadow_strength = 0, .modern_shadows = true});
    const auto legacy_shadow =
        draw_shadows(1, {.base_light = 100, .shadow_strength = 55, .modern_shadows = false});
    const auto unlit_floor = red(24, 166);
    for (std::size_t ch = 0; ch < 3U; ++ch)
    {
        CHECK(modern_shadow.at(unlit_floor + ch) == bright_plain.at(unlit_floor + ch));
    }
    CHECK(zero_shadow == bright_plain);
    CHECK(modern_shadow != bright_plain);
    CHECK(modern_shadow != legacy_shadow);
    std::size_t darkened = 0U;
    for (std::size_t px = 0; px < bright_plain.size(); px += 3U)
    {
        if (modern_shadow.at(px) < bright_plain.at(px))
        {
            ++darkened;
        }
    }
    CHECK(darkened > 0U);
    // Indoor rooms without a nearby local lamp still cast a grounded modern actor shadow
    // while keeping unshadowed floor pixels at original brightness.
    g_field_environment = MakeFieldEnv(SceneDefault, 1U);
    const auto indoor_plain = draw_shadows(0, {});
    const auto indoor_modern =
        draw_shadows(1, {.base_light = 100, .shadow_strength = 55, .modern_shadows = true});
    for (std::size_t ch = 0; ch < 3U; ++ch)
    {
        CHECK(indoor_modern.at(unlit_floor + ch) == indoor_plain.at(unlit_floor + ch));
    }
    std::size_t indoor_darkened = 0U;
    for (std::size_t px = 0; px < indoor_plain.size(); px += 3U)
    {
        if (indoor_modern.at(px) < indoor_plain.at(px))
        {
            ++indoor_darkened;
        }
    }
    CHECK(indoor_darkened > 0U);
    // An open sky leaves the same boot grounded but lighter than in a room.
    const auto foot = red(186, 115) + 1U;
    for (const auto region : {SceneRoad, SceneOutdoorBattle})
    {
        g_field_environment = MakeFieldEnv(region, 1U);
        const auto sunlit =
            draw_shadows(1, {.base_light = 100, .shadow_strength = 55, .modern_shadows = true});
        CAPTURE(region);
        CHECK(sunlit.at(foot) > indoor_modern.at(foot));
        CHECK(sunlit.at(foot) < indoor_plain.at(foot));
    }
    g_field_environment = MakeFieldEnv(SceneDefault, 1U);
    // Compare the same indoor sprite against the same floor across the
    // full strength range. Saturation used to collapse the upper settings.
    std::uint64_t prior_drop = 0U;
    for (const int strength : {25, 75, 100, 125, 135, 200, 250})
    {
        CAPTURE(strength);
        const auto frame = draw_shadows(
            1, {.base_light = 100, .shadow_strength = strength, .modern_shadows = true});
        std::uint64_t drop = 0U;
        for (std::size_t px = 0; px < frame.size(); px += 3U)
        {
            if (frame.at(px) < indoor_plain.at(px))
            {
                drop += static_cast<unsigned>(indoor_plain.at(px) - frame.at(px));
            }
        }
        CHECK(frame.at(unlit_floor) == indoor_plain.at(unlit_floor));
        // Require a visible difference even between the two closest presets.
        CHECK(drop > 0U);
        CHECK(drop * 100U >= prior_drop * 103U);
        prior_drop = drop;
    }
    g_field_environment = saved_env;
    SetSceneLighting(0, 0);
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
    for (int weather_mode : {5, 6, 7, 8, 9, 10, 11})
    {
        platform::gfx::SetFieldEffects({.weather = weather_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    // A provisional indoor classification on a page without projected
    // terrain must not clear the rain between two outdoor areas.
    if (platform::gfx::detail::ActiveGPU().present.pages[0].scene_depth)
    {
        const auto weather = platform::gfx::GetEffectiveWeather();
        CHECK(weather.preset == platform::gfx::WeatherPreset::Rain);
        g_field_environment = MakeFieldEnv(SceneDefault, 2U);
        g_field_environment.flags = SceneEnvFlagPaused;
        DrawLightScene(false, 100, 0);
        const auto loading = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK_FALSE(loading.empty());
        CHECK(platform::gfx::GetEffectiveWeather() == weather);
        g_field_environment = MakeFieldEnv(SceneOutdoor, 3U);
    }
    for (int grade_mode : {5, 6, 7, 8})
    {
        platform::gfx::SetFieldEffects({.color_grade = grade_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    platform::gfx::SetFieldEffects({});
    CheckDioramaLighting();
    CheckLightReceivers();
    CheckStandaloneGlow();
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

// Ottosson's OKLab transform applied to linear scRGB, before display encoding.
double HighlightHue(const std::array<float, 4>& pixel)
{
    const auto [r, g, b, alpha] = pixel;
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    const double a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    const double blue = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
    return std::atan2(blue, a) * 180.0 / std::numbers::pi;
}

void CheckHighlightRamp(const auto& render, float headroom)
{
    using Pixel = std::array<float, 4>;
    // Saturated blue must brighten continuously across the 0.76 shoulder.
    const auto below = render({0, 0, 0.75F * headroom, 1});
    const auto above = render({0, 0, 0.77F * headroom, 1});
    CHECK(above[2] > below[2]);

    constexpr Pixel kActor{1, 0.25F, 0.125F, 1};
    constexpr Pixel kChrysm{0.125F, 0.0625F, 1, 1};
    for (const auto& ink : {kActor, kChrysm})
    {
        for (const float exposure : {1.0F, 2.0F, 4.0F, 8.0F})
        {
            CAPTURE(exposure);
            const float scale = headroom * exposure;
            const auto mapped = render({ink[0] * scale, ink[1] * scale, ink[2] * scale, 1});
            const auto peak = *std::max_element(mapped.begin(), mapped.begin() + 3);
            CHECK((peak > 1.0F && peak <= headroom));
            CHECK(std::abs(std::remainder(HighlightHue(mapped) - HighlightHue(ink), 360.0)) <= 2.0);
        }
    }
}

void CheckHdrHighlightHue()
{
    using namespace platform::gfx;
    namespace gpu = platform::gfx::detail;
    if (!gpu::ActiveGPU().present.feature_caps.supports_hdr_float)
    {
        return;
    }
    constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    gpu::PostPassResource source{}, output{};
    auto* scene = gpu::EnsurePostTarget(source, 1, 1, kFormat);
    auto* display = gpu::EnsurePostTarget(output, 1, 1, kFormat);
    auto* pipe = gpu::EnsurePresentPipeline(kFormat);
    CHECK((scene && display && pipe));
    if (!scene || !display || !pipe)
    {
        return;
    }

    constexpr float kHeadroom = 4.0F;
    constexpr SDL_Rect kPixel{0, 0, 1, 1};
    const auto view = gpu::BuildPresentPassUbo({scene, kPixel, 1, 1, gpu::SceneColor::Linear},
                                               kPixel, static_cast<int>(OutputFilter::Nearest));
    const PresentHdrUbo hdr{.swapchain_mode = static_cast<float>(HdrSwapchainMode::ScRgbLinear),
                            .tonemap_mode = static_cast<float>(TonemapMode::KhronosPbrNeutral),
                            .paper_white_nits = kScRgbRefNits,
                            .peak_nits = kScRgbRefNits * kHeadroom};
    const std::array<SDL_GPUTextureSamplerBinding, 1> inputs = {
        {{scene, gpu::ActiveGPU().res.sampler.Get()}}};
    const auto render = [&](SDL_FColor color)
    {
        auto cmd = gpu::AcquireCmd();
        {
            SDL_GPUColorTargetInfo target{};
            target.texture = scene;
            target.clear_color = color;
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;
            const gpu::ScopedRenderPass clear(cmd, &target, 1);
            CHECK(static_cast<bool>(clear));
        }
        gpu::DrawFullscreenPassUbos(cmd, pipe, display, true, kPixel, inputs, &view, sizeof(view),
                                    &hdr, sizeof(hdr));
        return ReadLinearPixel(display, 0, 0);
    };

    using Pixel = std::array<float, 4>;
    CHECK((render({0.5F, 0.25F, 0.125F, 1}) == Pixel{0.5F, 0.25F, 0.125F, 1}));
    const auto white = render({8, 8, 8, 1});
    CHECK((white[0] == white[1] && white[1] == white[2]));
    CheckHighlightRamp(render, kHeadroom);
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
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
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
    CheckFocusPlanes();
    CheckSceneDepthMrtReuse();
    CheckModernAtmosphereModes();
    CheckKhronosTonemapCmaa2AndCas();
    CheckHdrHighlightHue();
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
    std::filesystem::remove(bad_spv, ec);

    // Valid Slang override compiles to Vulkan 1.0 SPIR-V when slangc is available on PATH.
    const std::filesystem::path slang_override = dir / "clear.frag.slang";
    if (std::FILE* fp = std::fopen(slang_override.string().c_str(), "wb"))
    {
        constexpr std::string_view kClearSlang =
            "[shader(\"fragment\")]\n"
            "float4 main([[vk::location(0)]] float4 clearColor : COLOR0) : SV_Target0\n"
            "{ return clearColor; }\n";
        (void)std::fwrite(kClearSlang.data(), 1U, kClearSlang.size(), fp);
        std::fclose(fp);
    }
    const platform::gfx::ShaderReloadResult slang_res = platform::gfx::ReloadShaders();
    if (!slang_res.error.contains("slangc not found"))
    {
        CHECK(slang_res.ok);
        CHECK(platform::gfx::ShaderReloadGeneration() == gen_mid + 1U);
    }

    platform::gfx::SetShaderOverrideDirectory({});
    std::filesystem::remove_all(dir, ec);
}

struct SimdTier
{
    bool supported;
    core::os::CPUFeatureSet features;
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
#if defined(BOF3_HAS_MPEG1)
    std::uint32_t rng = 0x12345678U;
    auto next_byte = [&]() -> std::uint8_t
    {
        rng = (rng * 1664525U) + 1013904223U;
        return static_cast<std::uint8_t>(rng >> 24U);
    };
    constexpr std::array<std::uint8_t, 6> kExtremes{{0U, 16U, 128U, 235U, 240U, 255U}};
    for (auto [w, h] : {std::pair{2, 2}, std::pair{14, 6}, std::pair{18, 6}, std::pair{34, 6}})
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
        for (int w : {1, 7, 17, 33})
        {
            for (int u0 : {0, 1})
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
    core::os::SetCPUFeatures(tier.features);
    CHECK(std::strcmp(platform::gfx::detail::ActiveVRAMSimdName(), tier.vram_name) == 0);
#if defined(BOF3_HAS_MPEG1)
    CHECK(std::strcmp(platform::media::ActiveYuvSimdName(), tier.yuv_name) == 0);
#else
    (void)tier.yuv_name;
#endif
    CHECK(std::strcmp(platform::gfx::ActiveTexDecodeSimdName(), tier.tex_name) == 0);
    if (std::strcmp(tier.vram_name, "scalar") == 0)
    {
        return;
    }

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
    for (std::size_t n : {0U, 1U, 7U, 16U, 33U})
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
    const core::os::CPUFeatureSet saved = core::os::CPUFeatures();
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
    core::os::SetCPUFeatures(saved);
}

} // namespace psx::test
