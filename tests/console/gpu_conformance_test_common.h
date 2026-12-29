#pragma once

#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/scene.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/psyq/libgpu.h"
#include "compat/psx/psyq/libgte.h"
#include "compat/psx/psyq/precision.h"
#include "engine/core/math/math.h"
#include "engine/platform/os/cpu.h"
#if defined(BOF3_HAS_MPEG1)
  #include "engine/platform/video/mpeg1.h"
#endif
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/window/host.h"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <doctest.h>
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

inline constexpr int kCanvasSize = 256;
inline constexpr int kTexPageX = 512;
inline constexpr int kTexPageY = 0;
inline constexpr int kTexPageSize = 256;
inline constexpr std::uint16_t kStpBit = 0x8000U;
inline constexpr std::uint16_t kChanMask = 0x1FU;
inline constexpr int kRuleCanvas = 64;
inline constexpr int kSwapBufferWidth = 320;
inline constexpr int kSwapBufferHeight = 240;
inline constexpr SDL_Rect kLightActorRect{180, 90, 12, 24};
inline constexpr std::array<std::array<int, 4>, 4> kPs1Dither = {{
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
}};

extern std::array<std::uint8_t, 65536> g_prim_pool;
extern std::size_t g_prim_pool_used;
extern FieldEnvironment g_field_environment;
extern const void* g_light_actor;

constexpr std::uint16_t Rgb5551(unsigned r5, unsigned g5, unsigned b5, bool stp = false)
{
    return static_cast<std::uint16_t>((stp ? kStpBit : 0U) | ((b5 & kChanMask) << 10U) |
                                      ((g5 & kChanMask) << 5U) | (r5 & kChanMask));
}

constexpr std::size_t GridIdx(int x, int y, int stride)
{
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(stride)) +
           static_cast<std::size_t>(x);
}

template <typename T> T* AllocPrim()
{
    constexpr std::size_t kAlign = alignof(std::max_align_t);
    const std::size_t start = (g_prim_pool_used + (kAlign - 1U)) & ~(kAlign - 1U);
    if (start + sizeof(T) > g_prim_pool.size())
    {
        std::abort();
    }
    g_prim_pool_used = start + sizeof(T);
    return new (g_prim_pool.data() + start) T();
}

template <typename Poly> void SetQuadBox(Poly* p, std::int16_t x0)
{
    p->x0 = x0;
    p->y0 = 0;
    p->x1 = static_cast<std::int16_t>(x0 + 16);
    p->y1 = 0;
    p->x2 = x0;
    p->y2 = 16;
    p->x3 = static_cast<std::int16_t>(x0 + 16);
    p->y3 = 16;
}

template <typename Poly> void SetQuadUv(Poly* p, std::uint16_t tpage)
{
    p->u0 = 0U;
    p->v0 = 0U;
    p->u1 = 16U;
    p->v1 = 0U;
    p->u2 = 0U;
    p->v2 = 16U;
    p->u3 = 16U;
    p->v3 = 16U;
    p->tpage = tpage;
}

void SubmitPrim(void* prim);
void SubmitRawGp0(std::uint32_t word);
void BeginCanvas(std::uint32_t scale, bool dither = false);
std::vector<std::uint16_t> ReadVRAM(int x, int y, int w, int h);
void UploadTexPage16(const std::vector<std::uint16_t>& pixels);
bool IsRedRgb555(std::uint16_t px);
bool IsGreenRgb555(std::uint16_t px);
bool IsBlueRgb555(std::uint16_t px);
bool IsRedRgb8(unsigned r, unsigned g, unsigned b);
void EmitFt4(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1, std::int16_t x2,
             std::int16_t y2, std::int16_t x3, std::int16_t y3, std::uint8_t u0, std::uint8_t v0,
             std::uint8_t u1, std::uint8_t v1, std::uint16_t tpage, std::uint16_t clut = 0U,
             bool semi = false);
void CheckCapturedNoRedAndHasColor(int x0, int y0, int w, int h, int scale, bool want_blue);
void EmitTile(std::int16_t x, std::int16_t y, std::int16_t w, std::int16_t h, std::uint8_t r,
              std::uint8_t g, std::uint8_t b);
std::uint16_t PackRgb555(unsigned r8, unsigned g8, unsigned b8);

struct RefVertex
{
    int x = 0;
    int y = 0;
    int u = 0;
    int v = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
};

struct ShadeSpec
{
    int px = 0;
    int py = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    bool textured = false;
    bool shade = true;
    bool semi = false;
    bool dither_prim = false;
    int u = 0;
    int v = 0;
};

struct RefGPU
{
    int scale = 1;
    std::vector<std::uint16_t> fb;
    std::vector<std::uint16_t> tex;
    std::array<std::uint16_t, 256> clut{};
    int clip_x0 = 0;
    int clip_y0 = 0;
    int clip_x1 = kRuleCanvas - 1;
    int clip_y1 = kRuleCanvas - 1;
    int off_x = 0;
    int off_y = 0;
    int tw_mask_x = 0xFF;
    int tw_mask_y = 0xFF;
    int tw_off_x = 0;
    int tw_off_y = 0;
    bool set_mask = false;
    bool check_mask = false;
    bool dither = false;
    bool flip_x = false;
    bool flip_y = false;
    int abr = 0;
    int tp = 2;

    explicit RefGPU(int s)
        : scale(s),
          fb(static_cast<std::size_t>(kRuleCanvas * s) * static_cast<std::size_t>(kRuleCanvas * s),
             0U),
          tex(static_cast<std::size_t>(kTexPageSize) * static_cast<std::size_t>(kTexPageSize), 0U)
    {
    }

    [[nodiscard]] std::uint16_t FetchTexel(int u, int v) const
    {
        const int tu = ((u & 0xFF) & tw_mask_x) | tw_off_x;
        const int tv = ((v & 0xFF) & tw_mask_y) | tw_off_y;
        if (tp >= 2)
        {
            return tex[GridIdx(tu, tv, kTexPageSize)];
        }
        if (tp == 1)
        {
            const std::uint16_t word = tex[GridIdx(tu >> 1, tv, kTexPageSize)];
            return clut[(word >> ((tu & 1) * 8)) & 0xFFU];
        }
        const std::uint16_t word = tex[GridIdx(tu >> 2, tv, kTexPageSize)];
        return clut[(word >> ((tu & 3) * 4)) & 0xFU];
    }

    static int BlendChan(int bg, int fg, int mode)
    {
        if (mode == 0)
        {
            return (bg + fg) >> 1;
        }
        if (mode == 1)
        {
            return std::min(31, bg + fg);
        }
        if (mode == 2)
        {
            return std::max(0, bg - fg);
        }
        return std::min(31, bg + (fg >> 2));
    }

    [[nodiscard]] bool InClip(int px, int py) const
    {
        const int limit = kRuleCanvas * scale;
        return clip_x1 >= clip_x0 && clip_y1 >= clip_y0 && px >= clip_x0 * scale &&
               px < (clip_x1 + 1) * scale && py >= clip_y0 * scale && py < (clip_y1 + 1) * scale &&
               px >= 0 && px < limit && py >= 0 && py < limit;
    }

    bool ShadeTexel(const ShadeSpec& s, std::array<int, 3>& rgb8, bool& tex_stp) const
    {
        if (!s.textured)
        {
            return true;
        }
        const std::uint16_t tx = FetchTexel(s.u, s.v);
        if (tx == 0U)
        {
            return false;
        }
        tex_stp = (tx & kStpBit) != 0U;
        const std::array<int, 3> t5 = {static_cast<int>(tx & kChanMask),
                                       static_cast<int>((tx >> 5U) & kChanMask),
                                       static_cast<int>((tx >> 10U) & kChanMask)};
        for (std::size_t c = 0; c < 3U; ++c)
        {
            rgb8[c] = s.shade ? std::min((t5[c] * rgb8[c]) >> 4, 255) : (t5[c] << 3);
        }
        return true;
    }

    void ApplyDither(const ShadeSpec& s, std::array<int, 3>& rgb8) const
    {
        if (!dither || !s.dither_prim)
        {
            return;
        }
        const int d = kPs1Dither[(s.py / scale) & 3][(s.px / scale) & 3];
        for (int& c : rgb8)
        {
            c = core::math::Clamp(c + d, 0, 255);
        }
    }

    void PlotPixel(const ShadeSpec& s)
    {
        if (!InClip(s.px, s.py))
        {
            return;
        }
        std::array<int, 3> rgb8 = {s.r, s.g, s.b};
        bool tex_stp = false;
        if (!ShadeTexel(s, rgb8, tex_stp))
        {
            return;
        }
        ApplyDither(s, rgb8);
        std::array<int, 3> c5 = {rgb8[0] >> 3, rgb8[1] >> 3, rgb8[2] >> 3};
        const std::size_t idx = GridIdx(s.px, s.py, kRuleCanvas * scale);
        const std::uint16_t dst = fb[idx];
        if (check_mask && (dst & kStpBit) != 0U)
        {
            return;
        }
        if (s.semi && (!s.textured || tex_stp))
        {
            const std::array<int, 3> b5 = {static_cast<int>(dst & kChanMask),
                                           static_cast<int>((dst >> 5U) & kChanMask),
                                           static_cast<int>((dst >> 10U) & kChanMask)};
            for (std::size_t c = 0; c < 3U; ++c)
            {
                c5[c] = BlendChan(b5[c], c5[c], abr);
            }
        }
        fb[idx] = Rgb5551(static_cast<unsigned>(c5[0]), static_cast<unsigned>(c5[1]),
                          static_cast<unsigned>(c5[2]), set_mask || tex_stp);
    }

    static bool InsideEdge(int edge, bool top_left) { return edge > 0 || (edge == 0 && top_left); }

    static bool IsTopLeftEdge(int ax, int ay, int bx, int by)
    {
        return by < ay || (by == ay && bx > ax);
    }

    static int FloorDiv(std::int64_t num, std::int64_t den)
    {
        const std::int64_t q = num / den;
        const std::int64_t r = num % den;
        return static_cast<int>((r < 0) ? (q - 1) : q);
    }

    static std::pair<int, int> InterpUvExact(const RefVertex& v0, const RefVertex& v1,
                                             const RefVertex& v2, int px, int py, int off_x,
                                             int off_y, int scale, std::int64_t area1)
    {
        const std::int64_t s2 = static_cast<std::int64_t>(scale) * 2;
        const std::int64_t sx2 = (static_cast<std::int64_t>(px) * 2) + 1 - scale - (s2 * off_x);
        const std::int64_t sy2 = (static_cast<std::int64_t>(py) * 2) + 1 - scale - (s2 * off_y);
        const std::int64_t den = area1 * s2;
        const std::int64_t w0 =
            ((v2.x - v1.x) * (sy2 - (v1.y * s2))) - ((v2.y - v1.y) * (sx2 - (v1.x * s2)));
        const std::int64_t w1 =
            ((v0.x - v2.x) * (sy2 - (v2.y * s2))) - ((v0.y - v2.y) * (sx2 - (v2.x * s2)));
        const std::int64_t w2 = den - w0 - w1;
        const std::int64_t u_num = (w0 * v0.u) + (w1 * v1.u) + (w2 * v2.u);
        const std::int64_t v_num = (w0 * v0.v) + (w1 * v1.v) + (w2 * v2.v);
        return {FloorDiv((u_num * 2) + den, den * 2), FloorDiv((v_num * 2) + den, den * 2)};
    }

    void ShadeTriPixel(const RefVertex& v0, const RefVertex& v1, const RefVertex& v2, int px,
                       int py, std::int64_t area1, bool textured, bool shade, bool semi,
                       bool dither_prim)
    {
        ShadeSpec sp{};
        sp.px = px;
        sp.py = py;
        sp.r = v0.r;
        sp.g = v0.g;
        sp.b = v0.b;
        sp.textured = textured;
        sp.shade = shade;
        sp.semi = semi;
        sp.dither_prim = dither_prim;
        if (textured)
        {
            const auto [u, v] = InterpUvExact(v0, v1, v2, px, py, off_x, off_y, scale, area1);
            sp.u = u;
            sp.v = v;
        }
        PlotPixel(sp);
    }

    void DrawTri(RefVertex v0, RefVertex v1, RefVertex v2, bool textured, bool shade, bool semi,
                 bool dither_prim)
    {
        int ax = (v0.x + off_x) * scale;
        int ay = (v0.y + off_y) * scale;
        int bx = (v1.x + off_x) * scale;
        int by = (v1.y + off_y) * scale;
        int cx = (v2.x + off_x) * scale;
        int cy = (v2.y + off_y) * scale;
        const int area = ((bx - ax) * (cy - ay)) - ((by - ay) * (cx - ax));
        if (area == 0)
        {
            return;
        }
        if (area < 0)
        {
            std::swap(v1, v2);
            std::swap(bx, cx);
            std::swap(by, cy);
        }
        const bool tl_ab = IsTopLeftEdge(ax, ay, bx, by);
        const bool tl_bc = IsTopLeftEdge(bx, by, cx, cy);
        const bool tl_ca = IsTopLeftEdge(cx, cy, ax, ay);
        const std::int64_t area1 = (static_cast<std::int64_t>(v1.x - v0.x) * (v2.y - v0.y)) -
                                   (static_cast<std::int64_t>(v1.y - v0.y) * (v2.x - v0.x));
        const int limit = kRuleCanvas * scale;
        const int y_lo = std::max(0, std::min({ay, by, cy}));
        const int y_hi = std::min(limit - 1, std::max({ay, by, cy}));
        const int x_lo = std::max(0, std::min({ax, bx, cx}));
        const int x_hi = std::min(limit - 1, std::max({ax, bx, cx}));
        for (int py = y_lo; py <= y_hi; ++py)
        {
            for (int px = x_lo; px <= x_hi; ++px)
            {
                const int e_ab = ((bx - ax) * (py - ay)) - ((by - ay) * (px - ax));
                const int e_bc = ((cx - bx) * (py - by)) - ((cy - by) * (px - bx));
                const int e_ca = ((ax - cx) * (py - cy)) - ((ay - cy) * (px - cx));
                if (InsideEdge(e_ab, tl_ab) && InsideEdge(e_bc, tl_bc) && InsideEdge(e_ca, tl_ca))
                {
                    ShadeTriPixel(v0, v1, v2, px, py, area1, textured, shade, semi, dither_prim);
                }
            }
        }
    }

    void DrawRect(int rx, int ry, int rw, int rh, int tu, int tv, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b, bool textured, bool shade, bool semi)
    {
        const int limit = kRuleCanvas * scale;
        const int x0 = std::max(0, (rx + off_x) * scale);
        const int y0 = std::max(0, (ry + off_y) * scale);
        const int x1 = std::min(limit, (rx + off_x + rw) * scale);
        const int y1 = std::min(limit, (ry + off_y + rh) * scale);
        for (int py = y0; py < y1; ++py)
        {
            const int dy = (py / scale) - (ry + off_y);
            for (int px = x0; px < x1; ++px)
            {
                const int dx = (px / scale) - (rx + off_x);
                ShadeSpec sp{};
                sp.px = px;
                sp.py = py;
                sp.r = r;
                sp.g = g;
                sp.b = b;
                sp.textured = textured;
                sp.shade = shade;
                sp.semi = semi;
                sp.u = flip_x ? (tu - dx) : (tu + dx);
                sp.v = flip_y ? (tv - dy) : (tv + dy);
                PlotPixel(sp);
            }
        }
    }

    void FillPs1Pixel(int x1, int y1, std::uint8_t r, std::uint8_t g, std::uint8_t b, bool semi)
    {
        for (int sy = 0; sy < scale; ++sy)
        {
            for (int sx = 0; sx < scale; ++sx)
            {
                ShadeSpec sp{};
                sp.px = (x1 * scale) + sx;
                sp.py = (y1 * scale) + sy;
                sp.r = r;
                sp.g = g;
                sp.b = b;
                sp.semi = semi;
                sp.dither_prim = true;
                PlotPixel(sp);
            }
        }
    }

    void DrawLine(int lx0, int ly0, int lx1, int ly1, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b, bool semi)
    {
        const int x0 = lx0 + off_x;
        const int y0 = ly0 + off_y;
        const int x1 = lx1 + off_x;
        const int y1 = ly1 + off_y;
        const int dx = x1 - x0;
        const int dy = y1 - y0;
        const int steps = std::max(std::abs(dx), std::abs(dy));
        if (steps == 0)
        {
            FillPs1Pixel(x0, y0, r, g, b, semi);
            return;
        }
        const std::int64_t step_x = (static_cast<std::int64_t>(dx) << 32) / steps;
        const std::int64_t step_y = (static_cast<std::int64_t>(dy) << 32) / steps;
        std::int64_t cx = (static_cast<std::int64_t>(x0) << 32) + 0x80000000LL - (dx < 0 ? 1 : 0);
        std::int64_t cy = (static_cast<std::int64_t>(y0) << 32) + 0x80000000LL - (dy < 0 ? 1 : 0);
        for (int i = 0; i <= steps; ++i)
        {
            FillPs1Pixel(static_cast<int>(cx >> 32), static_cast<int>(cy >> 32), r, g, b, semi);
            cx += step_x;
            cy += step_y;
        }
    }
};

struct DiffSummary
{
    int count = 0;
    int first_x = -1;
    int first_y = -1;
    std::uint16_t expected = 0;
    std::uint16_t actual = 0;
};

void SyncDrawMode(RefGPU& ref, int tp, int abr, bool dither, bool flip_x, bool flip_y);
void SyncMaskBits(RefGPU& ref, bool set_mask, bool check_mask);
void EmitAndRefTile(RefGPU& ref, int x, int y, int w, int h, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b, bool semi = false);
void EmitAndRefPolyFt4(RefGPU& ref, std::array<RefVertex, 4> v, std::uint16_t tpage,
                       std::uint16_t clut, bool shade, bool semi);
void UploadSemiBandTexture(RefGPU& ref);
DiffSummary CompareVRAM1x(const RefGPU& ref);
DiffSummary CompareCapturedNx(const RefGPU& ref);
std::vector<unsigned char> CaptureFrameVec(int& w, int& h);
std::vector<unsigned char> CapturePresentVec(int w, int h);
void UploadDiagonalEdgeFrame();
void EmitWidescreenTestScene();
void CheckWidescreenFramePixels(const std::vector<unsigned char>& wide_rgb, int cw, int extra,
                                int scale = 1);
std::array<unsigned char, 3> SampleRgbPixel(const std::vector<unsigned char>& buf, int cw, int x,
                                            int y);

// Entrypoints from gpu_conformance_test.cpp
void TestPresentAspectModes();
void TestTextureFilterSelectors();
void TestSubpixelSlope();
void TestLayeredSlope();
void TestWallTileSeamSampling();
void TestOutputFilterSelectors();
void TestPostFilterChainAndLazyMemory();

struct LightPrimitive
{
    void* packet = nullptr;
    std::uint16_t tpage = GetTPage(0, 1, 0, 0);
};

std::uint64_t LightActor(const void* packet, const std::int16_t** anchor);
void DrawLightScene(bool emitter, int source_x = 100, int page = 0,
                    std::array<unsigned char, 3> actor_color = {240, 240, 240},
                    LightPrimitive effect = {});
FieldEnvironment MakeFieldEnv(SceneEnvironment region, std::uint32_t frame, std::int16_t foot_x = 0,
                              std::int16_t foot_y = 0, int walking = 0, float cam_x = 0.0F,
                              float cam_y = 0.0F, float cam_yaw = 0.0F);
void ShowBuffer(int shown_y);
void UploadDiag4bppPageAndCluts(std::uint16_t& clut_a, std::uint16_t& clut_b);
void DrawScrollingPage(int page, int start, bool scrolling, int spacing = 24, int slope = 0,
                       bool backing = false);
std::vector<std::uint8_t> RenderDaylightScene(int mode, std::uint32_t frame,
                                              SceneEnvironment region,
                                              std::uint32_t clock_tick = 0U,
                                              std::uint8_t flags = 0U);

// Entrypoints from gpu_conformance_test_lighting.cpp
void TestWidescreenViewportGeometry();
void TestAndroidRenderCompat();
void TestLeavingWideSceneAllocatesScaledTarget();
void TestWidescreenWideTargetAndSnapshot();
void TestWidescreenClippedLayerFullViewportPrimitives();
void TestWidescreenOutputFilters();
void TestSmaaTargetReuse();
void TestWidescreenReleases43Targets();
void TestPausedWidescreenAndScale();
void TestPausedWidescreenRetainsGeometry();
void TestWidescreenHoldsWhileGuestIdle();
void TestPausedResolutionRedrawsLastFrames();
void TestTexUpscaleAlgorithm();
void TestHiddenPaletteSlots();
void TestPausedItemIcon();
void TestTextureScalingCacheAndInvariance();
void TestShadowHashInvalidation();
void TestGlowPalette();
void TestTextureBrightmap();
void TestRadianceCascades();
void TestEffectLighting();
void TestSpellLighting();
void TestSpriteLightResponse();
void TestSoftShadows();
void TestRestoredLighting();
void TestPausedShadows();
void TestLightControls();
void TestSceneLightLimits();
void TestLightDirection();
void TestWorldAnchoredWeather();
void TestFieldEffects();
void TestSelectiveGlow();
void TestExtendedOutputAndPostMethods();
void TestAaAndCanonicalVRAMInvariance();
void TestSpriteMsaaNoEdgeBoxArtifact();
void TestMsaaAdjacentAdditiveQuadsNoDoubleBlendSeam();
void TestSpriteAtlasIsolation();
void TestTexUpscaleTransparentAndEdgeRules();
void TestForcedDitherSkipsRects();
void TestWidescreenDitherPhaseMatches4x3();
void TestDebandReducesDitherVariance();
void TestScaledDeband(platform::gfx::AntiAliasMode aa);
void TestTexturedGouraudPrecision();
void TestMmpxScratchMatchesOwned();
void TestFieldMotion();
void TestDiagonalFieldMotion();
void TestRepeatedTerrainMotion();
void TestNamedTerrainMotion();
void TestTurningSurfaceMotion();
void TestAnchoredSpriteMotion();
void TestFieldMotionFallbacks();
void TestRotatingCameraFieldMotion();
void TestGPUComputeUpscalersMatchCPU();
void TestGPUBusyCounters();

// Entrypoints from gpu_conformance_test_post.cpp
void TestSceneLighting();
void TestPresentationPipeline();
void TestHwBlendChainedExactnessForMode(std::uint32_t scale, platform::gfx::AntiAliasMode aa);
void TestFoldedTexturedQuad();
void TestHwBlendTexturedMixedStp();
void TestSemiTransStpParityFiltering();
void TestIsolatedOverlayTexturedSubtractive();
void TestGouraudLineAndDeferredMsaa();
void TestRenderOverridesAndCompanionPbr();
void TestBattleOcclusionRevealAndOverdraw();
void TestZLayerIsolationAndWeather();
void TestModernShadersAndSceneDepth();
void TestComposabilityAndMicroFxMatrix();
void TestShaderHotReloadAtomicSwap();
void TestRuntimeSimdParity();

} // namespace psx::test
