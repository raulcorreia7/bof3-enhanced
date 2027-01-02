#include "../suite.h"

#include <doctest.h>

#if defined(TEST_CPU_VIDEO)

  #include "compat/psx/gpu/video.h"
  #include "engine/core/math/hash.h"

  #include <array>
  #include <bit>
  #include <cstdint>
  #include <cstdio>

namespace
{

bool RejectsOutOfBoundsTransfer(psx::IVideo& video)
{
    constexpr psx::VideoRect kCorner{1023, 511, 1, 1};
    constexpr std::array kCrossings{psx::VideoRect{kCorner.x, kCorner.y, 2, 1},
                                    psx::VideoRect{kCorner.x, kCorner.y, 1, 2}};
    constexpr std::uint32_t kSentinel = 0x3456U;
    constexpr std::uint32_t kPayload = 0x22221111U;
    video.LoadImage(kCorner, &kSentinel);
    for (const auto& rect : kCrossings)
    {
        std::uint32_t readback = 0xCCCCCCCCU;
        video.LoadImage(rect, &kPayload);
        video.StoreImage(rect, &readback);
        if (readback != 0xCCCCCCCCU)
        {
            return false;
        }
    }

    const auto pixel = [&video](std::int16_t x, std::int16_t y)
    {
        std::uint32_t value = 0;
        video.StoreImage({x, y, 1, 1}, &value);
        return value;
    };
    return pixel(kCorner.x, kCorner.y) == kSentinel && pixel(0, kCorner.y) == 0U &&
           pixel(kCorner.x, 0) == 0U;
}

} // namespace

TEST_CASE("gpu_cpu_conformance_test: cpu video readback and bounds")
{
    const auto video = psx::MakeHeadlessVideo();
    constexpr psx::VideoRect kRect{200, 100, 3, 2};
    using Pixels = std::array<std::uint16_t, 6>;
    using TransferWords = std::array<std::uint32_t, 3>;
    constexpr auto kUpload = std::bit_cast<TransferWords>(Pixels{1, 2, 3, 4, 5, 6});
    video->LoadImage(kRect, kUpload.data());

    video->SetAreaStart(201, 100);
    video->SetAreaEnd(202, 101);
    video->SetOffset(202, 100);
    constexpr std::array kOpaquePixel{0x686016F9U, 0x000007FFU}; // (-1, 0) + offset
    constexpr std::array kClippedPixel{0x68F80020U, 0x000107FEU}; // (-2, 1) + offset
    constexpr int kPrimitiveWords = 2;
    CHECK(video->PushPrim(kOpaquePixel.data(), kPrimitiveWords) == kPrimitiveWords);
    CHECK(video->PushPrim(kClippedPixel.data(), kPrimitiveWords) == kPrimitiveWords);

    TransferWords readback{};
    video->StoreImage(kRect, readback.data());
    const auto pixels = std::bit_cast<Pixels>(readback);
    const auto hash = core::hash::Fnv1a64Le16<std::uint16_t>(pixels);
    // Player ed18744 GPUREAD after GP0 A0, E3/E4/E5, two 68 packets and C0.
    constexpr Pixels kExpected{1, 0x305F, 3, 4, 5, 6};
    constexpr std::uint64_t kExpectedHash = 0x6B9A29680526A4C7ULL;
    CHECK(pixels == kExpected);
    CHECK(hash == kExpectedHash);
    CHECK(RejectsOutOfBoundsTransfer(*video));
}

#else

  #include "compat/psx/gpu/precision.h"
  #include "compat/psx/gpu/scene.h"
  #include "compat/psx/psyq/libgpu.h"
  #include "compat/psx/psyq/precision.h"
  #include "engine/platform/os/os.h"
  #include "engine/platform/video/sdl/internal.h"
  #include "engine/platform/video/video.h"
  #include "engine/platform/window/host.h"
  #include "gpu_conformance_test_common.h"

  #include <algorithm>
  #include <cstddef>
  #include <cstdlib>
  #include <vector>

namespace psx::test
{
alignas(8) std::array<std::uint8_t, 65536> g_prim_pool{};
std::size_t g_prim_pool_used = 0U;
FieldEnvironment g_field_environment{};
const void* g_light_actor = nullptr;

void SubmitPrim(void* prim)
{
    OT_TYPE ot = 0U;
    ClearOTagR(&ot, 1);
    AddPrim(&ot, prim);
    DrawOTag(&ot);
    DrawSync(0);
}

void SubmitRawGp0(std::uint32_t word)
{
    struct RawPkt
    {
        OT_TYPE tag;
        std::uint32_t word;
    };

    RawPkt pkt{};
    pkt.tag = (1ULL << 56U) | PSYQ_OT_TERM_ADDR;
    pkt.word = word;
    DrawOTag(&pkt.tag);
    DrawSync(0);
}

void BeginCanvas(std::uint32_t scale, bool dither)
{
    g_prim_pool_used = 0U;
    platform::gfx::SetInternalResolution(scale);
    platform::gfx::SetDitherMode(0);
    platform::gfx::PresentDisplay(true);
    platform::gfx::ResetGPUForSoftReset();

    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kCanvasSize, kCanvasSize);
    draw.dtd = dither ? 1U : 0U;
    draw.isbg = 1U;
    PutDrawEnv(&draw);

    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kCanvasSize, kCanvasSize);
    PutDispEnv(&disp);
    SetDispMask(1);
    DrawSync(0);
}

std::vector<std::uint16_t> ReadVRAM(int x, int y, int w, int h)
{
    std::vector<std::uint16_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0U);
    RECT r{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), static_cast<std::int16_t>(w),
           static_cast<std::int16_t>(h)};
    StoreImage(&r, reinterpret_cast<std::uint32_t*>(out.data()));
    DrawSync(0);
    return out;
}

void UploadTexPage16(const std::vector<std::uint16_t>& pixels)
{
    RECT r{static_cast<std::int16_t>(kTexPageX), static_cast<std::int16_t>(kTexPageY),
           static_cast<std::int16_t>(kTexPageSize), static_cast<std::int16_t>(kTexPageSize)};
    LoadImage(&r, reinterpret_cast<std::uint32_t*>(const_cast<std::uint16_t*>(pixels.data())));
    DrawSync(0);
}

bool IsChannelRgb555(std::uint16_t px, unsigned primary_shift)
{
    constexpr unsigned kShiftStep = 5U;
    constexpr unsigned kChannelCount = 3U;
    for (unsigned i = 0; i < kChannelCount; ++i)
    {
        const unsigned shift = i * kShiftStep;
        const unsigned val = (px >> shift) & kChanMask;
        if (shift == primary_shift ? val <= 20U : val >= 4U)
        {
            return false;
        }
    }
    return true;
}

bool IsRedRgb555(std::uint16_t px)
{
    return IsChannelRgb555(px, 0U);
}

bool IsGreenRgb555(std::uint16_t px)
{
    return IsChannelRgb555(px, 5U);
}

bool IsBlueRgb555(std::uint16_t px)
{
    return IsChannelRgb555(px, 10U);
}

bool IsRedRgb8(unsigned r, unsigned g, unsigned b)
{
    return r > 180U && g < 32U && b < 32U;
}

bool MatchesTargetRgb8(unsigned r, unsigned g, unsigned b, bool want_blue)
{
    return want_blue ? (b > 180U && r < 32U && g < 32U) : (g > 180U && r < 32U && b < 32U);
}

void EmitFt4(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1, std::int16_t x2,
             std::int16_t y2, std::int16_t x3, std::int16_t y3, std::uint8_t u0, std::uint8_t v0,
             std::uint8_t u1, std::uint8_t v1, std::uint16_t tpage, std::uint16_t clut, bool semi)
{
    auto* p = AllocPrim<POLY_FT4>();
    SetPolyFT4(p);
    SetShadeTex(p, 1);
    SetSemiTrans(p, semi ? 1 : 0);
    p->x0 = x0;
    p->y0 = y0;
    p->x1 = x1;
    p->y1 = y1;
    p->x2 = x2;
    p->y2 = y2;
    p->x3 = x3;
    p->y3 = y3;
    p->u0 = u0;
    p->v0 = v0;
    p->u1 = u1;
    p->v1 = v0;
    p->u2 = u0;
    p->v2 = v1;
    p->u3 = u1;
    p->v3 = v1;
    p->tpage = tpage;
    p->clut = clut;
    SubmitPrim(p);
}

void CheckCapturedNoRedAndHasColor(int x0, int y0, int w, int h, int scale, bool want_blue)
{
    int cw = 0;
    int ch = 0;
    unsigned char* rgb = platform::gfx::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        return;
    }
    int hits = 0;
    int red_leaks = 0;
    const int sy1 = std::min((y0 + h) * scale, ch);
    const int sx1 = std::min((x0 + w) * scale, cw);
    for (int y = y0 * scale; y < sy1; ++y)
    {
        for (int x = x0 * scale; x < sx1; ++x)
        {
            const std::size_t off = GridIdx(x, y, cw) * 3U;
            red_leaks += IsRedRgb8(rgb[off], rgb[off + 1U], rgb[off + 2U]) ? 1 : 0;
            hits += MatchesTargetRgb8(rgb[off], rgb[off + 1U], rgb[off + 2U], want_blue) ? 1 : 0;
        }
    }
    std::free(rgb);
    CHECK(red_leaks == 0);
    CHECK(hits > 0);
}

void TestPolygonCornerSampling()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    for (int y = 32; y < 64; ++y)
    {
        for (int x = 32; x < 64; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
        }
    }
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<int, 7> shears = {-24, -12, -1, 0, 1, 12, 24};
    for (const std::uint32_t scale : {1U, 4U})
    {
        for (const int shear : shears)
        {
            BeginCanvas(scale);
            UploadTexPage16(tex);
            const auto bx = static_cast<std::int16_t>(64);
            const auto by = static_cast<std::int16_t>(64);
            const auto s = static_cast<std::int16_t>(shear);
            EmitFt4(bx, by, static_cast<std::int16_t>(bx + 32), by,
                    static_cast<std::int16_t>(bx + s), static_cast<std::int16_t>(by + 32),
                    static_cast<std::int16_t>(bx + 32 + s), static_cast<std::int16_t>(by + 32), 32U,
                    32U, 63U, 63U, tpage);
            EmitFt4(static_cast<std::int16_t>(bx + 80), by, static_cast<std::int16_t>(bx + 112),
                    static_cast<std::int16_t>(by + s), static_cast<std::int16_t>(bx + 80),
                    static_cast<std::int16_t>(by + 32), static_cast<std::int16_t>(bx + 112),
                    static_cast<std::int16_t>(by + 32 + s), 32U, 32U, 63U, 63U, tpage);
            CheckCapturedNoRedAndHasColor(0, 0, kCanvasSize, kCanvasSize, static_cast<int>(scale),
                                          false);
        }
    }
}

void CheckVRAMRectColor(int x0, int y0, int w, int h, bool want_blue)
{
    const auto fb = ReadVRAM(x0, y0, w, h);
    int hits = 0;
    int red_leaks = 0;
    for (const std::uint16_t px : fb)
    {
        red_leaks += IsRedRgb555(px) ? 1 : 0;
        hits += ((want_blue && IsBlueRgb555(px)) || (!want_blue && IsGreenRgb555(px))) ? 1 : 0;
    }
    CHECK(red_leaks == 0);
    CHECK(hits == w * h);
}

std::vector<std::uint16_t> BuildWrapTestTexture()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
        }
        for (int x = 224; x < 256; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 0U, 31U);
        }
    }
    return tex;
}

void TestWideEffectUvs()
{
    // Broad magic strips sample the centre of the page even when projected
    // onto small quads. Taking the short path across the seam would show red.
    constexpr std::size_t kSide = kTexPageSize;
    std::vector<std::uint16_t> tex(kSide * kSide, Rgb5551(31U, 0U, 0U));
    for (int y = 64; y < 176; ++y)
    {
        for (int x = 64; x < 176; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
        }
    }
    const auto page = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (const auto scale : {1U, 4U})
    {
        BeginCanvas(scale);
        UploadTexPage16(tex);
        // The battle overlays use V 64..255 (Inferno), U 0..152 (Blizzard),
        // U 0..248 (Tsunami) and U 8..248 (Doom Breath). The last two would
        // collapse to 8 and 16 texels under a shortest-span heuristic.
        EmitFt4(0, 0, 64, 0, 0, 64, 64, 64, 64U, 64U, 192U, 255U, page);
        EmitFt4(64, 0, 128, 0, 64, 64, 128, 64, 0U, 96U, 152U, 159U, page);
        EmitFt4(128, 0, 192, 0, 128, 64, 192, 64, 0U, 96U, 248U, 112U, page);
        EmitFt4(192, 0, 256, 0, 192, 64, 256, 64, 8U, 96U, 248U, 112U, page);
        for (int x = 32; x < kCanvasSize; x += 64)
        {
            CheckVRAMRectColor(x - 2, 30, 4, 4, false);
        }
    }
}

void TestSpriteAndWindowWrap()
{
    const auto tex = BuildWrapTestTexture();
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (const std::uint32_t scale : {1U, 4U})
    {
        BeginCanvas(scale);
        UploadTexPage16(tex);
        EmitFt4(16, 16, 32, 16, 16, 32, 32, 32, 0U, 0U, 16U, 16U, tpage);
        EmitFt4(48, 16, 64, 16, 48, 32, 64, 32, 15U, 0U, 255U, 16U, tpage);
        EmitFt4(80, 16, 96, 16, 80, 32, 96, 32, 0U, 15U, 16U, 255U, tpage);
        EmitFt4(112, 16, 128, 16, 112, 32, 128, 32, 15U, 15U, 255U, 255U, tpage);
        EmitFt4(16, 48, 160, 48, 16, 64, 160, 64, 15U, 0U, 255U, 16U, tpage);
        EmitFt4(16, 80, 48, 80, 16, 96, 48, 96, 224U, 0U, 0U, 16U, tpage);

        CheckVRAMRectColor(16, 16, 16, 16, false);
        CheckVRAMRectColor(48, 16, 16, 16, false);
        CheckVRAMRectColor(80, 16, 16, 16, false);
        CheckVRAMRectColor(112, 16, 16, 16, false);
        CheckVRAMRectColor(16, 48, 132, 16, false);
        CheckVRAMRectColor(16, 80, 32, 16, true);

        const int s = static_cast<int>(scale);
        CheckCapturedNoRedAndHasColor(16, 16, 112, 16, s, false);
        CheckCapturedNoRedAndHasColor(16, 48, 144, 16, s, false);
        CheckCapturedNoRedAndHasColor(16, 80, 32, 16, s, true);

        EmitFt4(16, 120, 80, 120, 16, 136, 80, 136, 0U, 0U, 255U, 16U, tpage);
        const auto full_page = ReadVRAM(16, 120, 64, 16);
        const auto red_count = std::ranges::count_if(full_page, IsRedRgb555);
        CHECK(red_count > 500);
    }
}

std::vector<std::uint16_t> BuildColumnTexture()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                   static_cast<std::size_t>(kTexPageSize));
    for (int y = 0; y < kTexPageSize; ++y)
    {
        for (int x = 0; x < kTexPageSize; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] =
                Rgb5551(static_cast<unsigned>(x) & kChanMask, static_cast<unsigned>(x) >> 5U, 1U);
        }
    }
    return tex;
}

std::vector<int> CapturedColumnRow(int y, int scale, int pixels)
{
    std::vector<int> columns;
    int cw = 0;
    int ch = 0;
    unsigned char* rgb = platform::gfx::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        return columns;
    }
    for (int x = 0; x < pixels * scale; ++x)
    {
        const std::size_t off = GridIdx(x, (y * scale) + (scale / 2), cw) * 3U;
        columns.push_back((rgb[off] >> 3U) | ((rgb[off + 1U] >> 3U) << 5U));
    }
    std::free(rgb);
    return columns;
}

void TestPolygonRoundsUvToNearest()
{
    const auto tex = BuildColumnTexture();
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (const std::uint32_t scale : {1U, 4U})
    {
        const int s = static_cast<int>(scale);
        BeginCanvas(scale);
        UploadTexPage16(tex);
        EmitFt4(0, 0, 34, 0, 0, 32, 34, 32, 135U, 0U, 103U, 31U, tpage);
        auto row = CapturedColumnRow(10, s, 34);
        CHECK(!row.empty());
        if (!row.empty())
        {
            CHECK(std::ranges::count(row, 103) == 0);
            CHECK(row.front() == 135);
            CHECK(row.back() == 104);
        }

        BeginCanvas(scale);
        UploadTexPage16(tex);
        EmitFt4(0, 0, 40, 0, 0, 32, 40, 32, 0U, 0U, 16U, 31U, tpage);
        row = CapturedColumnRow(10, s, 40);
        CHECK(!row.empty());
        if (!row.empty())
        {
            CHECK(row.front() == 0);
            CHECK(row.back() == 16);
        }
    }
}

void EmitTile(std::int16_t x, std::int16_t y, std::int16_t w, std::int16_t h, std::uint8_t r,
              std::uint8_t g, std::uint8_t b)
{
    auto* t = AllocPrim<TILE>();
    SetTile(t);
    t->r0 = r;
    t->g0 = g;
    t->b0 = b;
    t->x0 = x;
    t->y0 = y;
    t->w = w;
    t->h = h;
    SubmitPrim(t);
}

bool BlockHasDitherVariance(int x0, int y0, int w, int h)
{
    const auto fb = ReadVRAM(x0, y0, w, h);
    const std::uint16_t first = fb.at(0);
    return std::ranges::any_of(fb, [first](std::uint16_t px) { return px != first; });
}

void TestPolygonDithering(std::uint8_t mid, std::uint16_t tpage)
{
    auto* pf4 = AllocPrim<POLY_F4>();
    SetPolyF4(pf4);
    pf4->r0 = pf4->g0 = pf4->b0 = mid;
    SetQuadBox(pf4, 24);
    SubmitPrim(pf4);
    CHECK(!BlockHasDitherVariance(26, 2, 8, 8));

    auto* ft4_raw = AllocPrim<POLY_FT4>();
    SetPolyFT4(ft4_raw);
    SetShadeTex(ft4_raw, 1);
    ft4_raw->r0 = ft4_raw->g0 = ft4_raw->b0 = mid;
    SetQuadBox(ft4_raw, 72);
    SetQuadUv(ft4_raw, tpage);
    SubmitPrim(ft4_raw);
    CHECK(!BlockHasDitherVariance(74, 2, 8, 8));

    auto* gt4_raw = AllocPrim<POLY_GT4>();
    SetPolyGT4(gt4_raw);
    SetShadeTex(gt4_raw, 1);
    gt4_raw->r0 = gt4_raw->r1 = gt4_raw->r2 = gt4_raw->r3 = mid;
    gt4_raw->g0 = gt4_raw->g1 = gt4_raw->g2 = gt4_raw->g3 = mid;
    gt4_raw->b0 = gt4_raw->b1 = gt4_raw->b2 = gt4_raw->b3 = mid;
    SetQuadBox(gt4_raw, 96);
    SetQuadUv(gt4_raw, tpage);
    SubmitPrim(gt4_raw);
    CHECK(!BlockHasDitherVariance(98, 2, 8, 8));
}

void TestLineAndSpriteDithering(std::uint8_t mid, std::uint16_t tpage)
{
    auto* lf2 = AllocPrim<LINE_F2>();
    SetLineF2(lf2);
    lf2->r0 = lf2->g0 = lf2->b0 = mid;
    lf2->x0 = 0;
    lf2->y0 = 24;
    lf2->x1 = 15;
    lf2->y1 = 24;
    SubmitPrim(lf2);
    CHECK(BlockHasDitherVariance(0, 24, 16, 1));

    auto* lg2 = AllocPrim<LINE_G2>();
    SetLineG2(lg2);
    lg2->r0 = lg2->r1 = lg2->g0 = lg2->g1 = lg2->b0 = lg2->b1 = mid;
    lg2->x0 = 24;
    lg2->y0 = 24;
    lg2->x1 = 39;
    lg2->y1 = 24;
    SubmitPrim(lg2);
    CHECK(BlockHasDitherVariance(24, 24, 16, 1));

    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 1, tpage, nullptr);
    SubmitPrim(dm);

    auto* sprt = AllocPrim<SPRT>();
    SetSprt(sprt);
    SetShadeTex(sprt, 0);
    sprt->r0 = sprt->g0 = sprt->b0 = mid;
    sprt->x0 = 24;
    sprt->y0 = 32;
    sprt->w = 16;
    sprt->h = 16;
    sprt->u0 = 0U;
    sprt->v0 = 0U;
    SubmitPrim(sprt);
    CHECK(!BlockHasDitherVariance(26, 34, 8, 8));
}

void TestDitheringRules()
{
    BeginCanvas(1U, true);
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 31U, 31U));
    UploadTexPage16(tex);
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    constexpr std::uint8_t kMid = 15U;
    TestPolygonDithering(kMid, tpage);
    TestLineAndSpriteDithering(kMid, tpage);
}

void TestMoveImageOverlapAndSetDrawEnv()
{
    BeginCanvas(1U);
    std::array<std::uint16_t, 16> seed_row{};
    seed_row.fill(Rgb5551(0U, 31U, 31U));
    RECT seed_rect{16, 16, 16, 1};
    LoadImage(&seed_rect, reinterpret_cast<std::uint32_t*>(seed_row.data()));
    DrawSync(0);

    RECT move_rect{16, 16, 16, 7};
    MoveImage(&move_rect, 16, 17);
    DrawSync(0);

    const auto moved = ReadVRAM(16, 16, 16, 8);
    const std::uint16_t cyan = Rgb5551(0U, 31U, 31U);
    for (const std::uint16_t px : moved)
    {
        CHECK((px & ~kStpBit) == cyan);
    }

    // A diagonal move propagates only pixels already written by earlier rows.
    std::array<std::uint16_t, 64> pattern{};
    for (std::size_t i = 0; i < pattern.size(); ++i)
    {
        pattern[i] = static_cast<std::uint16_t>(i + 1U);
    }
    RECT region{32, 32, 8, 8};
    LoadImage(&region, reinterpret_cast<std::uint32_t*>(pattern.data()));
    RECT diagonal{32, 32, 7, 7};
    MoveImage(&diagonal, 33, 33);
    RECT upward{32, 33, 8, 7};
    MoveImage(&upward, 32, 32);
    DrawSync(0);
    const auto shifted = ReadVRAM(32, 32, 8, 7);
    for (std::size_t y = 0; y < 7U; ++y)
    {
        for (std::size_t x = 0; x < 8U; ++x)
        {
            const auto steps = std::min(x, y + 1U);
            CHECK((shifted[y * 8U + x] & ~kStpBit) == pattern[(y + 1U - steps) * 8U + x - steps]);
        }
    }

    DRAWENV sub_env{};
    SetDefDrawEnv(&sub_env, 64, 64, 16, 16);
    sub_env.isbg = 1U;
    sub_env.r0 = 0U;
    sub_env.g0 = 248U;
    sub_env.b0 = 0U;
    auto* dr_env = AllocPrim<DR_ENV>();
    SetDrawEnv(dr_env, &sub_env);
    SubmitPrim(dr_env);

    CheckVRAMRectColor(64, 64, 16, 16, false);
    const auto outside = ReadVRAM(63, 64, 1, 1);
    CHECK(!IsGreenRgb555(outside[0]));
}

constexpr int kClut4Y = 256;
constexpr int kClut8Y = 257;

std::uint16_t Color8To5(unsigned c8)
{
    return static_cast<std::uint16_t>((c8 * 31U + 127U) / 255U);
}

std::uint16_t PackRgb555(unsigned r8, unsigned g8, unsigned b8)
{
    return Rgb5551(Color8To5(r8), Color8To5(g8), Color8To5(b8), false);
}

std::vector<std::uint16_t> BuildUniqueTex15()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                   static_cast<std::size_t>(kTexPageSize));
    for (int y = 0; y < kTexPageSize; ++y)
    {
        for (int x = 0; x < kTexPageSize; ++x)
        {
            const unsigned r5 = static_cast<unsigned>(x) & kChanMask;
            const unsigned g5 = static_cast<unsigned>(y) & kChanMask;
            const unsigned b5 = 1U + ((static_cast<unsigned>(x) >> 5U) & 7U);
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(r5, g5, b5, false);
        }
    }
    return tex;
}

void SyncDrawMode(RefGPU& ref, int tp, int abr, bool dither, bool flip_x, bool flip_y)
{
    ref.tp = tp;
    ref.abr = abr;
    ref.dither = dither;
    ref.flip_x = flip_x;
    ref.flip_y = flip_y;
    const std::uint32_t tpage = GetTPage(tp, abr, kTexPageX, kTexPageY);
    const std::uint32_t word = 0xE1000000U | (tpage & 0x1FFU) | (dither ? 0x0200U : 0U) |
                               (flip_x ? 0x1000U : 0U) | (flip_y ? 0x2000U : 0U);
    SubmitRawGp0(word);
}

void SyncMaskBits(RefGPU& ref, bool set_mask, bool check_mask)
{
    ref.set_mask = set_mask;
    ref.check_mask = check_mask;
    SubmitRawGp0(0xE6000000U | (set_mask ? 1U : 0U) | (check_mask ? 2U : 0U));
}

void SyncClip(RefGPU& ref, int x0, int y0, int x1, int y1)
{
    ref.clip_x0 = x0;
    ref.clip_y0 = y0;
    ref.clip_x1 = x1;
    ref.clip_y1 = y1;
    SubmitRawGp0(0xE3000000U | (static_cast<std::uint32_t>(y0 & 0x3FF) << 10U) |
                 static_cast<std::uint32_t>(x0 & 0x3FF));
    SubmitRawGp0(0xE4000000U | (static_cast<std::uint32_t>(y1 & 0x3FF) << 10U) |
                 static_cast<std::uint32_t>(x1 & 0x3FF));
}

void SyncOffset(RefGPU& ref, int ox, int oy)
{
    ref.off_x = ox;
    ref.off_y = oy;
    SubmitRawGp0(0xE5000000U | (static_cast<std::uint32_t>(oy & 0x7FF) << 11U) |
                 static_cast<std::uint32_t>(ox & 0x7FF));
}

void EmitAndRefTile(RefGPU& ref, int x, int y, int w, int h, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b, bool semi)
{
    auto* t = AllocPrim<TILE>();
    SetTile(t);
    SetSemiTrans(t, semi ? 1 : 0);
    t->r0 = r;
    t->g0 = g;
    t->b0 = b;
    t->x0 = static_cast<std::int16_t>(x);
    t->y0 = static_cast<std::int16_t>(y);
    t->w = static_cast<std::int16_t>(w);
    t->h = static_cast<std::int16_t>(h);
    SubmitPrim(t);
    ref.DrawRect(x, y, w, h, 0, 0, r, g, b, false, true, semi);
}

void EmitAndRefSprt(RefGPU& ref, int x, int y, int w, int h, int u, int v, std::uint16_t clut,
                    bool shade, bool semi, std::uint8_t r = 128U, std::uint8_t g = 128U,
                    std::uint8_t b = 128U)
{
    auto* s = AllocPrim<SPRT>();
    SetSprt(s);
    SetShadeTex(s, shade ? 0 : 1);
    SetSemiTrans(s, semi ? 1 : 0);
    s->r0 = r;
    s->g0 = g;
    s->b0 = b;
    s->x0 = static_cast<std::int16_t>(x);
    s->y0 = static_cast<std::int16_t>(y);
    s->w = static_cast<std::int16_t>(w);
    s->h = static_cast<std::int16_t>(h);
    s->u0 = static_cast<std::uint8_t>(u);
    s->v0 = static_cast<std::uint8_t>(v);
    s->clut = clut;
    SubmitPrim(s);
    ref.DrawRect(x, y, w, h, u, v, r, g, b, true, shade, semi);
}

void EmitAndRefLine(RefGPU& ref, int x0, int y0, int x1, int y1, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b, bool semi = false)
{
    auto* l = AllocPrim<LINE_F2>();
    SetLineF2(l);
    SetSemiTrans(l, semi ? 1 : 0);
    l->r0 = r;
    l->g0 = g;
    l->b0 = b;
    l->x0 = static_cast<std::int16_t>(x0);
    l->y0 = static_cast<std::int16_t>(y0);
    l->x1 = static_cast<std::int16_t>(x1);
    l->y1 = static_cast<std::int16_t>(y1);
    SubmitPrim(l);
    ref.DrawLine(x0, y0, x1, y1, r, g, b, semi);
}

void EmitAndRefPolyF3(RefGPU& ref, RefVertex v0, RefVertex v1, RefVertex v2)
{
    auto* p = AllocPrim<POLY_F3>();
    SetPolyF3(p);
    p->r0 = v0.r;
    p->g0 = v0.g;
    p->b0 = v0.b;
    p->x0 = static_cast<std::int16_t>(v0.x);
    p->y0 = static_cast<std::int16_t>(v0.y);
    p->x1 = static_cast<std::int16_t>(v1.x);
    p->y1 = static_cast<std::int16_t>(v1.y);
    p->x2 = static_cast<std::int16_t>(v2.x);
    p->y2 = static_cast<std::int16_t>(v2.y);
    SubmitPrim(p);
    ref.DrawTri(v0, v1, v2, false, true, false, false);
}

void EmitAndRefPolyFt4(RefGPU& ref, std::array<RefVertex, 4> v, std::uint16_t tpage,
                       std::uint16_t clut, bool shade, bool semi)
{
    auto* p = AllocPrim<POLY_FT4>();
    SetPolyFT4(p);
    SetShadeTex(p, shade ? 0 : 1);
    SetSemiTrans(p, semi ? 1 : 0);
    p->r0 = v[0].r;
    p->g0 = v[0].g;
    p->b0 = v[0].b;
    p->x0 = static_cast<std::int16_t>(v[0].x);
    p->y0 = static_cast<std::int16_t>(v[0].y);
    p->u0 = static_cast<std::uint8_t>(v[0].u);
    p->v0 = static_cast<std::uint8_t>(v[0].v);
    p->x1 = static_cast<std::int16_t>(v[1].x);
    p->y1 = static_cast<std::int16_t>(v[1].y);
    p->u1 = static_cast<std::uint8_t>(v[1].u);
    p->v1 = static_cast<std::uint8_t>(v[1].v);
    p->x2 = static_cast<std::int16_t>(v[2].x);
    p->y2 = static_cast<std::int16_t>(v[2].y);
    p->u2 = static_cast<std::uint8_t>(v[2].u);
    p->v2 = static_cast<std::uint8_t>(v[2].v);
    p->x3 = static_cast<std::int16_t>(v[3].x);
    p->y3 = static_cast<std::int16_t>(v[3].y);
    p->u3 = static_cast<std::uint8_t>(v[3].u);
    p->v3 = static_cast<std::uint8_t>(v[3].v);
    p->tpage = tpage;
    p->clut = clut;
    SubmitPrim(p);
    ref.DrawTri(v[0], v[1], v[2], true, shade, semi, shade);
    ref.DrawTri(v[1], v[3], v[2], true, shade, semi, shade);
}

void RowPolyFlatAndTex(RefGPU& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    EmitAndRefPolyF3(ref, {.x = 4, .y = 4, .r = 240U, .g = 32U, .b = 16U},
                     {.x = 20, .y = 4, .r = 240U, .g = 32U, .b = 16U},
                     {.x = 4, .y = 20, .r = 240U, .g = 32U, .b = 16U});
    EmitAndRefPolyF3(ref, {.x = 20, .y = 4, .r = 16U, .g = 224U, .b = 48U},
                     {.x = 20, .y = 20, .r = 16U, .g = 224U, .b = 48U},
                     {.x = 4, .y = 20, .r = 16U, .g = 224U, .b = 48U});

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<RefVertex, 4> q = {{
        {.x = 28, .y = 4, .u = 18, .v = 2, .r = 128U, .g = 128U, .b = 128U},
        {.x = 54, .y = 4, .u = 4, .v = 2, .r = 128U, .g = 128U, .b = 128U},
        {.x = 28, .y = 24, .u = 18, .v = 18, .r = 128U, .g = 128U, .b = 128U},
        {.x = 54, .y = 24, .u = 4, .v = 18, .r = 128U, .g = 128U, .b = 128U},
    }};
    EmitAndRefPolyFt4(ref, q, tpage, 0U, false, false);
}

void RowSpritesAndRects(RefGPU& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    EmitAndRefTile(ref, 2, 2, 10, 8, 200U, 80U, 40U);

    auto* t1 = AllocPrim<TILE_1>();
    SetTile1(t1);
    t1->r0 = 40U;
    t1->g0 = 200U;
    t1->b0 = 240U;
    t1->x0 = 15;
    t1->y0 = 4;
    SubmitPrim(t1);
    ref.DrawRect(15, 4, 1, 1, 0, 0, 40U, 200U, 240U, false, true, false);

    EmitAndRefSprt(ref, 2, 16, 12, 10, 4, 6, 0U, false, false);
    EmitAndRefSprt(ref, 16, 16, 1, 1, 9, 11, 0U, false, false);

    SyncDrawMode(ref, 2, 0, false, true, true);
    EmitAndRefSprt(ref, 24, 16, 12, 10, 15, 15, 0U, false, false);
}

void RowLines(RefGPU& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefLine(ref, 4, 4, 19, 4, 240U, 32U, 32U);
    EmitAndRefLine(ref, 19, 8, 4, 8, 32U, 240U, 32U);
    EmitAndRefLine(ref, 24, 4, 24, 19, 32U, 32U, 240U);
    EmitAndRefLine(ref, 28, 19, 28, 4, 240U, 240U, 32U);
    EmitAndRefLine(ref, 34, 10, 34, 10, 240U, 32U, 240U);
}

void RowLinesDiagonal(RefGPU& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefLine(ref, 4, 4, 14, 5, 240U, 120U, 32U);
    EmitAndRefLine(ref, 4, 12, 11, 19, 32U, 200U, 240U);
    EmitAndRefLine(ref, 14, 28, 4, 25, 240U, 64U, 200U);
    EmitAndRefLine(ref, 30, 4, 26, 18, 64U, 240U, 96U);
    EmitAndRefLine(ref, 40, 20, 45, 5, 240U, 224U, 64U);
}

void UploadSemiBandTexture(RefGPU& ref)
{
    for (int y = 0; y < 12; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            std::uint16_t px = 0U;
            if (x >= 4 && x < 8)
            {
                px = Rgb5551(28U, 4U, 4U, false);
            }
            else if (x >= 8 && x < 12)
            {
                px = Rgb5551(24U, 12U, 8U, true);
            }
            else if (x >= 12)
            {
                px = kStpBit;
            }
            ref.tex[GridIdx(x, y, kTexPageSize)] = px;
        }
    }
    UploadTexPage16(ref.tex);
}

void RowSemiTransparency(RefGPU& ref)
{
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, 40, 128U, 128U, 128U);
    for (int abr = 0; abr < 4; ++abr)
    {
        SyncDrawMode(ref, 2, abr, false, false, false);
        const int x0 = 2 + (abr * 16);
        auto* q = AllocPrim<POLY_F4>();
        SetPolyF4(q);
        SetSemiTrans(q, 1);
        q->r0 = 128U;
        q->g0 = 64U;
        q->b0 = 32U;
        q->x0 = static_cast<std::int16_t>(x0);
        q->y0 = 4;
        q->x1 = static_cast<std::int16_t>(x0 + 10);
        q->y1 = 4;
        q->x2 = static_cast<std::int16_t>(x0);
        q->y2 = 16;
        q->x3 = static_cast<std::int16_t>(x0 + 10);
        q->y3 = 16;
        SubmitPrim(q);
        const RefVertex v0{.x = x0, .y = 4, .r = 128U, .g = 64U, .b = 32U};
        const RefVertex v1{.x = x0 + 10, .y = 4, .r = 128U, .g = 64U, .b = 32U};
        const RefVertex v2{.x = x0, .y = 16, .r = 128U, .g = 64U, .b = 32U};
        const RefVertex v3{.x = x0 + 10, .y = 16, .r = 128U, .g = 64U, .b = 32U};
        ref.DrawTri(v0, v1, v2, false, true, true, false);
        ref.DrawTri(v1, v3, v2, false, true, true, false);
    }

    UploadSemiBandTexture(ref);
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefSprt(ref, 4, 22, 16, 10, 0, 0, 0U, false, true);
}

void RowFadeSemi5Bit(RefGPU& ref)
{
    // Verify PS1 fade-pass blend maths: 8-bit -> 5-bit truncation (>> 3) before blending, clamping
    // at [0, 31], undithered TILE fade passes, and dithered semi-transparent POLY_G4 across abr
    // 0..3.
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, 48, 173U, 99U, 29U);
    for (int abr = 0; abr < 4; ++abr)
    {
        SyncDrawMode(ref, 2, abr, true, false, false);
        const int x0 = 2 + (abr * 15);
        // Semi-transparent TILE with non-multiple-of-8 fade colour must NOT dither and must
        // truncate each 8-bit channel via >> 3 before 5-bit semi-transparency blending.
        EmitAndRefTile(ref, x0, 4, 12, 16, 117U, 103U, 45U, true);

        // Semi-transparent Gouraud quad with dither=true applies dither before >> 3 and blending.
        auto* q = AllocPrim<POLY_G4>();
        SetPolyG4(q);
        SetSemiTrans(q, 1);
        q->r0 = q->r1 = q->r2 = q->r3 = 117U;
        q->g0 = q->g1 = q->g2 = q->g3 = 103U;
        q->b0 = q->b1 = q->b2 = q->b3 = 45U;
        q->x0 = static_cast<std::int16_t>(x0);
        q->y0 = 24;
        q->x1 = static_cast<std::int16_t>(x0 + 12);
        q->y1 = 24;
        q->x2 = static_cast<std::int16_t>(x0);
        q->y2 = 40;
        q->x3 = static_cast<std::int16_t>(x0 + 12);
        q->y3 = 40;
        SubmitPrim(q);
        const RefVertex v0{.x = x0, .y = 24, .r = 117U, .g = 103U, .b = 45U};
        const RefVertex v1{.x = x0 + 12, .y = 24, .r = 117U, .g = 103U, .b = 45U};
        const RefVertex v2{.x = x0, .y = 40, .r = 117U, .g = 103U, .b = 45U};
        const RefVertex v3{.x = x0 + 12, .y = 40, .r = 117U, .g = 103U, .b = 45U};
        ref.DrawTri(v0, v1, v2, false, true, true, true);
        ref.DrawTri(v1, v3, v2, false, true, true, true);
    }
}

void RowTextureWindow(RefGPU& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    RECT tw{16, 24, 8, 16};
    auto* twin = AllocPrim<DR_TWIN>();
    SetTexWindow(twin, &tw);
    SubmitPrim(twin);
    ref.tw_mask_x = 7;
    ref.tw_mask_y = 15;
    ref.tw_off_x = 16 & ~7;
    ref.tw_off_y = 24 & ~15;

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<RefVertex, 4> q = {{
        {.x = 4, .y = 4, .u = 0, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = 36, .y = 4, .u = 32, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = 4, .y = 36, .u = 0, .v = 32, .r = 128U, .g = 128U, .b = 128U},
        {.x = 36, .y = 36, .u = 32, .v = 32, .r = 128U, .g = 128U, .b = 128U},
    }};
    EmitAndRefPolyFt4(ref, q, tpage, 0U, false, false);
    EmitAndRefSprt(ref, 40, 4, 20, 20, 0, 0, 0U, false, false);
}

void RowMaskBit(RefGPU& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    SyncMaskBits(ref, true, false);
    EmitAndRefTile(ref, 4, 4, 16, 16, 248U, 0U, 0U);
    SyncMaskBits(ref, false, true);
    EmitAndRefTile(ref, 12, 4, 16, 16, 0U, 248U, 0U);
    SyncMaskBits(ref, false, false);
    EmitAndRefTile(ref, 8, 12, 16, 12, 0U, 0U, 248U);
}

void EmitFlatGouraudQuad(RefGPU& ref, int x0, int y0, std::uint8_t r, std::uint8_t g,
                         std::uint8_t b)
{
    auto* p = AllocPrim<POLY_G4>();
    SetPolyG4(p);
    p->r0 = p->r1 = p->r2 = p->r3 = r;
    p->g0 = p->g1 = p->g2 = p->g3 = g;
    p->b0 = p->b1 = p->b2 = p->b3 = b;
    p->x0 = static_cast<std::int16_t>(x0);
    p->y0 = static_cast<std::int16_t>(y0);
    p->x1 = static_cast<std::int16_t>(x0 + 12);
    p->y1 = static_cast<std::int16_t>(y0);
    p->x2 = static_cast<std::int16_t>(x0);
    p->y2 = static_cast<std::int16_t>(y0 + 12);
    p->x3 = static_cast<std::int16_t>(x0 + 12);
    p->y3 = static_cast<std::int16_t>(y0 + 12);
    SubmitPrim(p);
    const RefVertex v0{.x = x0, .y = y0, .r = r, .g = g, .b = b};
    const RefVertex v1{.x = x0 + 12, .y = y0, .r = r, .g = g, .b = b};
    const RefVertex v2{.x = x0, .y = y0 + 12, .r = r, .g = g, .b = b};
    const RefVertex v3{.x = x0 + 12, .y = y0 + 12, .r = r, .g = g, .b = b};
    ref.DrawTri(v0, v1, v2, false, true, false, true);
    ref.DrawTri(v1, v3, v2, false, true, false, true);
}

void RowDithering(RefGPU& ref)
{
    std::ranges::fill(ref.tex, Rgb5551(31U, 31U, 31U, false));
    UploadTexPage16(ref.tex);
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    constexpr std::uint8_t kR = 15U;
    constexpr std::uint8_t kG = 19U;
    constexpr std::uint8_t kB = 23U;

    SyncDrawMode(ref, 2, 0, true, false, false);
    EmitFlatGouraudQuad(ref, 4, 4, kR, kG, kB);

    const std::array<RefVertex, 4> mod_q = {{
        {.x = 20, .y = 4, .u = 0, .v = 0, .r = kR, .g = kG, .b = kB},
        {.x = 32, .y = 4, .u = 12, .v = 0, .r = kR, .g = kG, .b = kB},
        {.x = 20, .y = 16, .u = 0, .v = 12, .r = kR, .g = kG, .b = kB},
        {.x = 32, .y = 16, .u = 12, .v = 12, .r = kR, .g = kG, .b = kB},
    }};
    EmitAndRefPolyFt4(ref, mod_q, tpage, 0U, true, false);
    EmitAndRefTile(ref, 36, 4, 12, 12, kR, kG, kB);

    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitFlatGouraudQuad(ref, 4, 24, kR, kG, kB);
}

void RowOffsetAndClip(RefGPU& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    SyncClip(ref, 12, 12, 35, 31);
    SyncOffset(ref, 10, -600);
    EmitAndRefTile(ref, -4, 608, 24, 20, 48U, 200U, 96U);

    ref.clip_x0 = 20;
    ref.clip_y0 = 16;
    SubmitRawGp0(0xE3000000U | (16U << 10U) | 20U);
    EmitAndRefTile(ref, 4, 610, 32, 24, 224U, 160U, 32U);

    SyncClip(ref, 30, 30, 20, 20);
    SyncOffset(ref, 0, 0);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, kRuleCanvas, 248U, 0U, 0U);
}

void DrawClut4Sample(RefGPU& ref)
{
    std::array<std::uint16_t, 16> clut4{};
    for (int i = 1; i < 16; ++i)
    {
        clut4[static_cast<std::size_t>(i)] =
            Rgb5551(static_cast<unsigned>(i * 2), static_cast<unsigned>(31 - i), 8U, (i & 1) != 0);
    }
    RECT c4_rect{0, kClut4Y, 16, 1};
    LoadImage(&c4_rect, reinterpret_cast<std::uint32_t*>(clut4.data()));
    DrawSync(0);

    std::ranges::fill(ref.tex, 0U);
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; x += 4)
        {
            std::uint16_t packed = 0U;
            for (int k = 0; k < 4; ++k)
            {
                const auto idx = static_cast<std::uint16_t>(((x + k) + y) & 0xF);
                packed = static_cast<std::uint16_t>(packed | (idx << (k * 4)));
            }
            ref.tex[GridIdx(x >> 2, y, kTexPageSize)] = packed;
        }
    }
    std::ranges::copy(clut4, ref.clut.begin());
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 0, 0, false, false, false);
    EmitAndRefSprt(ref, 4, 4, 16, 16, 0, 0, GetClut(0, kClut4Y), false, false);
}

void DrawClut8Sample(RefGPU& ref)
{
    std::array<std::uint16_t, 256> clut8{};
    for (int i = 1; i < 256; ++i)
    {
        clut8[static_cast<std::size_t>(i)] =
            Rgb5551(static_cast<unsigned>(i) & 31U, static_cast<unsigned>(i >> 3) & 31U,
                    static_cast<unsigned>(31 - (i & 31)), false);
    }
    RECT c8_rect{0, kClut8Y, 256, 1};
    LoadImage(&c8_rect, reinterpret_cast<std::uint32_t*>(clut8.data()));
    DrawSync(0);
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; x += 2)
        {
            const auto lo = static_cast<std::uint16_t>(((x * 13) + (y * 7)) & 0xFF);
            const auto hi = static_cast<std::uint16_t>((((x + 1) * 13) + (y * 7)) & 0xFF);
            ref.tex[GridIdx(x >> 1, y, kTexPageSize)] = static_cast<std::uint16_t>(lo | (hi << 8U));
        }
    }
    ref.clut = clut8;
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 1, 0, false, false, false);
    EmitAndRefSprt(ref, 24, 4, 16, 16, 0, 0, GetClut(0, kClut8Y), false, false);
}

void RowClutFormats(RefGPU& ref)
{
    DrawClut4Sample(ref);
    DrawClut8Sample(ref);
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefSprt(ref, 44, 4, 16, 16, 0, 0, 0U, false, false);
}

void RowSpriteBoundsClip(RefGPU& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    SyncClip(ref, 16, 16, 35, 35);
    SyncOffset(ref, 16, 16);
    EmitAndRefSprt(ref, -6, -6, 14, 14, 0, 0, 0U, false, false);
    EmitAndRefSprt(ref, 14, 14, 14, 14, 16, 16, 0U, false, false);

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<RefVertex, 4> char_q = {{
        {.x = -4, .y = 6, .u = 28, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = 24, .y = 6, .u = 0, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = -4, .y = 14, .u = 28, .v = 8, .r = 128U, .g = 128U, .b = 128U},
        {.x = 24, .y = 14, .u = 0, .v = 8, .r = 128U, .g = 128U, .b = 128U},
    }};
    EmitAndRefPolyFt4(ref, char_q, tpage, 0U, false, false);

    SyncClip(ref, 0, 0, 11, 11);
    SyncOffset(ref, 0, 0);
    EmitAndRefSprt(ref, -4, -4, 12, 12, 2, 2, 0U, false, false);
}

DiffSummary CompareVRAM1x(const RefGPU& ref)
{
    const auto actual = ReadVRAM(0, 0, kRuleCanvas, kRuleCanvas);
    DiffSummary diff{};
    for (int y = 0; y < kRuleCanvas; ++y)
    {
        for (int x = 0; x < kRuleCanvas; ++x)
        {
            const std::size_t idx = GridIdx(x, y, kRuleCanvas);
            if (actual[idx] != ref.fb[idx])
            {
                if (diff.count == 0)
                {
                    diff.first_x = x;
                    diff.first_y = y;
                    diff.expected = ref.fb[idx];
                    diff.actual = actual[idx];
                }
                ++diff.count;
            }
        }
    }
    return diff;
}

DiffSummary CompareCapturedNx(const RefGPU& ref)
{
    DiffSummary diff{};
    int cw = 0;
    int ch = 0;
    unsigned char* rgb = platform::gfx::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        diff.count = -1;
        return diff;
    }
    const int dim = kRuleCanvas * ref.scale;
    for (int y = 0; y < dim; ++y)
    {
        for (int x = 0; x < dim; ++x)
        {
            const std::size_t off = GridIdx(x, y, cw) * 3U;
            const std::uint16_t got = PackRgb555(rgb[off], rgb[off + 1U], rgb[off + 2U]);
            const auto want = static_cast<std::uint16_t>(ref.fb[GridIdx(x, y, dim)] & ~kStpBit);
            if (got != want)
            {
                if (diff.count == 0)
                {
                    diff.first_x = x;
                    diff.first_y = y;
                    diff.expected = want;
                    diff.actual = got;
                }
                ++diff.count;
            }
        }
    }
    std::free(rgb);
    return diff;
}

struct ConformanceRow
{
    const char* name = nullptr;
    void (*run)(RefGPU&) = nullptr;
};

void RunConformanceRow(const ConformanceRow& row)
{
    BeginCanvas(1U);
    RefGPU ref1(1);
    row.run(ref1);
    const DiffSummary d1_vram = CompareVRAM1x(ref1);
    const DiffSummary d1_cap = CompareCapturedNx(ref1);

    BeginCanvas(4U);
    RefGPU ref4(4);
    row.run(ref4);
    const DiffSummary d4 = CompareCapturedNx(ref4);

    if (d1_vram.count != 0 || d1_cap.count != 0 || d4.count != 0)
    {
        std::fprintf(
            stderr,
            "conformance [%s]: FAIL 1x_vram=%d (%d,%d want=0x%04x got=0x%04x) "
            "1x_cap=%d (%d,%d want=0x%04x got=0x%04x) 4x=%d (%d,%d want=0x%04x got=0x%04x)\n",
            row.name, d1_vram.count, d1_vram.first_x, d1_vram.first_y, d1_vram.expected,
            d1_vram.actual, d1_cap.count, d1_cap.first_x, d1_cap.first_y, d1_cap.expected,
            d1_cap.actual, d4.count, d4.first_x, d4.first_y, d4.expected, d4.actual);
        FAIL_CHECK("conformance rule mismatch");
    }
}

void TestPs1RuleConformanceTable()
{
    static constexpr std::array<ConformanceRow, 12> kRows = {{
        {"poly_flat_and_tex", &RowPolyFlatAndTex},
        {"sprites_and_rects", &RowSpritesAndRects},
        {"lines", &RowLines},
        {"lines_diagonal", &RowLinesDiagonal},
        {"semi_transparency", &RowSemiTransparency},
        {"fade_semi_5bit", &RowFadeSemi5Bit},
        {"texture_window", &RowTextureWindow},
        {"mask_bit", &RowMaskBit},
        {"dithering", &RowDithering},
        {"offset_and_clip", &RowOffsetAndClip},
        {"clut_formats", &RowClutFormats},
        {"sprite_bounds_clip", &RowSpriteBoundsClip},
    }};
    for (const ConformanceRow& row : kRows)
    {
        RunConformanceRow(row);
    }
}

void TestLazyDstNxAllocation()
{
    constexpr std::uint64_t kOneMiB = 1024ULL * 1024ULL;
    BeginCanvas(1U);
    const std::uint64_t bytes_1x = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(bytes_1x < 16ULL * kOneMiB);

    BeginCanvas(8U);
    auto* opaque = AllocPrim<POLY_F4>();
    setPolyF4(opaque);
    setRGB0(opaque, 0x80, 0x40, 0x20);
    setXY4(opaque, 0, 0, 32, 0, 0, 32, 32, 32);
    SubmitPrim(opaque);
    const std::uint64_t bytes_8x_opaque = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(bytes_8x_opaque < 160ULL * kOneMiB);

    auto* semi = AllocPrim<POLY_F4>();
    setPolyF4(semi);
    setSemiTrans(semi, 1);
    setRGB0(semi, 0x40, 0x40, 0x40);
    setXY4(semi, 8, 8, 24, 8, 8, 24, 24, 24);
    SubmitPrim(semi);
    const std::uint64_t bytes_8x_semi = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(bytes_8x_semi >= bytes_8x_opaque + (120ULL * kOneMiB));

    BeginCanvas(1U);
    const std::uint64_t bytes_back_1x = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(bytes_back_1x == bytes_1x);
}

void TestLoadImageContentHashDedup()
{
    BeginCanvas(1U);
    constexpr int kUploadX = 512;
    constexpr int kUploadY = 64;
    constexpr int kUploadW = 16;
    constexpr int kUploadH = 16;
    constexpr std::uint16_t kPatA = Rgb5551(31U, 8U, 4U, false);
    constexpr std::uint16_t kPatB = Rgb5551(4U, 31U, 12U, true);

    std::vector<std::uint16_t> pixels(static_cast<std::size_t>(kUploadW) * kUploadH, kPatA);
    pixels[0] = kPatB;
    RECT upload_rect{static_cast<std::int16_t>(kUploadX), static_cast<std::int16_t>(kUploadY),
                     static_cast<std::int16_t>(kUploadW), static_cast<std::int16_t>(kUploadH)};

    const platform::gfx::VideoStats s0 = platform::gfx::GetVideoStats();
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::gfx::VideoStats s1 = platform::gfx::GetVideoStats();
    CHECK(s1.vram_upload_total == s0.vram_upload_total + 1U);
    CHECK(s1.vram_upload_skips == s0.vram_upload_skips);

    // Repeat identical LoadImage at same rect -> skipped by content hash.
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::gfx::VideoStats s2 = platform::gfx::GetVideoStats();
    CHECK(s2.vram_upload_total == s1.vram_upload_total + 1U);
    CHECK(s2.vram_upload_skips == s1.vram_upload_skips + 1U);
    CHECK(ReadVRAM(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);

    // Overwrite overlapping VRAM via ClearImage -> subsequent identical LoadImage MUST NOT skip.
    RECT clobber{static_cast<std::int16_t>(kUploadX), static_cast<std::int16_t>(kUploadY), 4, 4};
    ClearImage(&clobber, 0, 0, 0);
    DrawSync(0);
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::gfx::VideoStats s3 = platform::gfx::GetVideoStats();
    CHECK(s3.vram_upload_total == s2.vram_upload_total + 1U);
    CHECK(s3.vram_upload_skips == s2.vram_upload_skips);
    CHECK(ReadVRAM(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);

    // Flip 1 pixel -> content hash changes -> NOT skipped and updates VRAM.
    pixels[17] = kPatB;
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::gfx::VideoStats s4 = platform::gfx::GetVideoStats();
    CHECK(s4.vram_upload_total == s3.vram_upload_total + 1U);
    CHECK(s4.vram_upload_skips == s3.vram_upload_skips);
    CHECK(ReadVRAM(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);
}

struct PresentBorderCase
{
    int win_w;
    int win_h;
    platform::gfx::AspectMode mode;
    int dst_x;
    int dst_y;
    int dst_w;
    int dst_h;
    bool cropped;
};

bool PixelMatches(const unsigned char* rgb, int stride_w, int x, int y, unsigned char r,
                  unsigned char g, unsigned char b)
{
    const std::size_t off = GridIdx(x, y, stride_w) * 3U;
    constexpr int kTol = 20;
    return std::abs(static_cast<int>(rgb[off]) - static_cast<int>(r)) <= kTol &&
           std::abs(static_cast<int>(rgb[off + 1U]) - static_cast<int>(g)) <= kTol &&
           std::abs(static_cast<int>(rgb[off + 2U]) - static_cast<int>(b)) <= kTol;
}

void UploadBorderTestFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 240;
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH),
                                     Rgb5551(8U, 8U, 8U));
    for (int x = 0; x < kW; ++x)
    {
        frame[GridIdx(x, 0, kW)] = Rgb5551(31U, 0U, 0U);
        frame[GridIdx(x, kH - 1, kW)] = Rgb5551(0U, 31U, 0U);
        frame[GridIdx(x, 30, kW)] = Rgb5551(0U, 31U, 31U);
        frame[GridIdx(x, 209, kW)] = Rgb5551(31U, 0U, 31U);
    }
    for (int y = 1; y < kH - 1; ++y)
    {
        frame[GridIdx(0, y, kW)] = Rgb5551(0U, 0U, 31U);
        frame[GridIdx(kW - 1, y, kW)] = Rgb5551(31U, 31U, 0U);
    }
    RECT rect{0, 0, kW, kH};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(frame.data()));
    DrawSync(0);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kW, kH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void CheckPresentBorderCase(const PresentBorderCase& c)
{
    platform::gfx::SetAspectMode(static_cast<int>(c.mode));
    unsigned char* rgb = platform::gfx::AllocCapturedPresentFrame(c.win_w, c.win_h);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        return;
    }
    const int mid_x = c.win_w / 2;
    const int mid_y = c.win_h / 2;
    CHECK(PixelMatches(rgb, c.win_w, c.dst_x, mid_y, 0U, 0U, 248U));
    CHECK(PixelMatches(rgb, c.win_w, c.dst_x + c.dst_w - 1, mid_y, 248U, 248U, 0U));
    const unsigned char top_r = c.cropped ? 0U : 248U;
    const unsigned char top_g = c.cropped ? 248U : 0U;
    const unsigned char top_b = c.cropped ? 248U : 0U;
    const unsigned char bot_r = c.cropped ? 248U : 0U;
    const unsigned char bot_g = c.cropped ? 0U : 248U;
    const unsigned char bot_b = c.cropped ? 248U : 0U;
    CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y, top_r, top_g, top_b));
    CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y + c.dst_h - 1, bot_r, bot_g, bot_b));
    if (c.dst_x > 0)
    {
        CHECK(PixelMatches(rgb, c.win_w, c.dst_x - 1, mid_y, 0U, 0U, 0U));
        CHECK(PixelMatches(rgb, c.win_w, c.dst_x + c.dst_w, mid_y, 0U, 0U, 0U));
    }
    if (c.dst_y > 0)
    {
        CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y - 1, 0U, 0U, 0U));
        CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y + c.dst_h, 0U, 0U, 0U));
    }
    std::free(rgb);
}

void TestPresentAspectModes()
{
    platform::gfx::SetInternalResolution(1U);
    platform::gfx::SetPresentShader(1);
    UploadBorderTestFrame();
    constexpr std::array<PresentBorderCase, 8> kCases = {{
        {640, 360, platform::gfx::AspectMode::Fit, 80, 0, 480, 360, false},
        {640, 360, platform::gfx::AspectMode::Integer, 160, 60, 320, 240, false},
        {640, 360, platform::gfx::AspectMode::Stretch, 0, 0, 640, 360, false},
        {640, 360, platform::gfx::AspectMode::ZoomFill, 0, 0, 640, 360, true},
        {1280, 720, platform::gfx::AspectMode::Fit, 160, 0, 960, 720, false},
        {1280, 720, platform::gfx::AspectMode::Integer, 160, 0, 960, 720, false},
        {1280, 720, platform::gfx::AspectMode::Stretch, 0, 0, 1280, 720, false},
        {1280, 720, platform::gfx::AspectMode::ZoomFill, 0, 0, 1280, 720, true},
    }};
    for (const PresentBorderCase& c : kCases)
    {
        CheckPresentBorderCase(c);
    }
    // Verify Auto Widescreen never overrides explicit Integer or ZoomFill into Stretch.
    auto& gpu = platform::gfx::detail::ActiveGPU();
    const auto prev_ws = gpu.present.widescreen;
    const int prev_cols = gpu.present.present_widescreen_extra_cols;
    gpu.present.widescreen.kind = platform::gfx::GPUPresentConfig::WidescreenModeKind::Auto;
    CheckPresentBorderCase(
        {640, 360, platform::gfx::AspectMode::Integer, 160, 60, 320, 240, false});
    CheckPresentBorderCase({1280, 720, platform::gfx::AspectMode::ZoomFill, 0, 0, 1280, 720, true});
    // 16:10 ZoomFill (1280x800): fills entire window width & height with cropped top/bottom edges.
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::ZoomFill));
    unsigned char* deck_rgb = platform::gfx::AllocCapturedPresentFrame(1280, 800);
    CHECK(deck_rgb != nullptr);
    if (deck_rgb != nullptr)
    {
        CHECK(PixelMatches(deck_rgb, 1280, 0, 400, 0U, 0U, 248U));
        CHECK(PixelMatches(deck_rgb, 1280, 1279, 400, 248U, 248U, 0U));
        CHECK(!PixelMatches(deck_rgb, 1280, 640, 0, 248U, 0U, 0U));
        CHECK(!PixelMatches(deck_rgb, 1280, 640, 799, 0U, 248U, 0U));
        std::free(deck_rgb);
    }
    gpu.present.widescreen = prev_ws;
    gpu.present.present_widescreen_extra_cols = prev_cols;
    platform::gfx::SetAspectMode(0);
    platform::gfx::SetPresentShader(0);
}

std::vector<unsigned char> CaptureFrameVec(int& w, int& h)
{
    unsigned char* raw = platform::gfx::AllocCapturedFrame(w, h);
    CHECK(raw != nullptr);
    if (raw == nullptr)
    {
        return {};
    }
    const std::size_t bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3U;
    std::vector<unsigned char> out(raw, raw + bytes);
    std::free(raw);
    return out;
}

std::vector<unsigned char> CapturePresentVec(int w, int h)
{
    unsigned char* raw = platform::gfx::AllocCapturedPresentFrame(w, h);
    CHECK(raw != nullptr);
    if (raw == nullptr)
    {
        return {};
    }
    const std::size_t bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3U;
    std::vector<unsigned char> out(raw, raw + bytes);
    std::free(raw);
    return out;
}

struct GreenBandStats
{
    int mid_greens = 0;
    int red_leaks = 0;
};

GreenBandStats AnalyzeGreenBand(const std::vector<unsigned char>& rgb, int stride, int x0, int y0,
                                int w, int h)
{
    GreenBandStats stats{};
    for (int y = y0; y < y0 + h; ++y)
    {
        for (int x = x0; x < x0 + w; ++x)
        {
            const std::size_t off = GridIdx(x, y, stride) * 3U;
            const unsigned r = rgb[off];
            const unsigned g = rgb[off + 1U];
            const unsigned b = rgb[off + 2U];
            if (IsRedRgb8(r, g, b))
            {
                ++stats.red_leaks;
            }
            if (g > 48U && g < 210U && r < 24U && b < 24U)
            {
                ++stats.mid_greens;
            }
        }
    }
    return stats;
}

std::vector<std::uint16_t> BuildFilterTestTexture()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    const auto fill_stripes = [&](int x0, int y0, int w, int h)
    {
        for (int y = y0; y < y0 + h; ++y)
        {
            for (int x = x0; x < x0 + w; ++x)
            {
                tex[GridIdx(x, y, kTexPageSize)] =
                    ((x & 1) == 0) ? Rgb5551(0U, 31U, 0U) : Rgb5551(0U, 4U, 0U);
            }
        }
    };
    fill_stripes(32, 32, 8, 8);
    fill_stripes(248, 0, 8, 8);
    return tex;
}

std::vector<unsigned char> RenderTexFilterScene(const std::vector<std::uint16_t>& tex,
                                                platform::gfx::TextureFilter mode, int& cw, int& ch)
{
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    BeginCanvas(4U);
    UploadTexPage16(tex);
    platform::gfx::SetTextureFilter(static_cast<int>(mode));

    EmitFt4(8, 8, 24, 8, 8, 24, 24, 24, 32U, 32U, 39U, 39U, tpage);

    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 0, tpage, nullptr);
    SubmitPrim(dm);

    const auto draw_sprt = [](std::int16_t x0, std::uint8_t u0, std::uint8_t v0)
    {
        auto* sp = AllocPrim<SPRT>();
        SetSprt(sp);
        SetShadeTex(sp, 1);
        sp->x0 = x0;
        sp->y0 = 8;
        sp->w = 8;
        sp->h = 8;
        sp->u0 = u0;
        sp->v0 = v0;
        SubmitPrim(sp);
    };
    draw_sprt(40, 32U, 32U);
    draw_sprt(64, 248U, 0U);
    return CaptureFrameVec(cw, ch);
}

void CheckTexFilterBand(const std::vector<unsigned char>& rgb, int cw, bool expect_blended)
{
    const auto poly = AnalyzeGreenBand(rgb, cw, 8 * 4, 8 * 4, 16 * 4, 16 * 4);
    const auto sprt = AnalyzeGreenBand(rgb, cw, 40 * 4, 8 * 4, 8 * 4, 8 * 4);
    const auto edge = AnalyzeGreenBand(rgb, cw, 64 * 4, 8 * 4, 8 * 4, 8 * 4);
    CHECK((poly.red_leaks == 0 && sprt.red_leaks == 0 && edge.red_leaks == 0));
    if (expect_blended)
    {
        CHECK((poly.mid_greens > 0 && sprt.mid_greens > 0 && edge.mid_greens > 0));
    }
    else
    {
        CHECK((poly.mid_greens == 0 && sprt.mid_greens == 0 && edge.mid_greens == 0));
    }
}

void TestTextureFilterSelectors()
{
    const auto tex = BuildFilterTestTexture();
    int cw = 0;
    int ch = 0;
    const auto nearest = RenderTexFilterScene(tex, platform::gfx::TextureFilter::Nearest, cw, ch);
    const auto bilinear = RenderTexFilterScene(tex, platform::gfx::TextureFilter::Bilinear, cw, ch);
    const auto sharp =
        RenderTexFilterScene(tex, platform::gfx::TextureFilter::SharpBilinear, cw, ch);
    const auto pixel_aa =
        RenderTexFilterScene(tex, platform::gfx::TextureFilter::PixelArtAA, cw, ch);
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::Nearest));

    CheckTexFilterBand(nearest, cw, false);
    CheckTexFilterBand(bilinear, cw, true);
    CheckTexFilterBand(sharp, cw, true);
    CHECK((sharp != nearest && sharp != bilinear));
    const auto aa_poly = AnalyzeGreenBand(pixel_aa, cw, 8 * 4, 8 * 4, 16 * 4, 16 * 4);
    const auto aa_sprt = AnalyzeGreenBand(pixel_aa, cw, 40 * 4, 8 * 4, 8 * 4, 8 * 4);
    const auto aa_edge = AnalyzeGreenBand(pixel_aa, cw, 64 * 4, 8 * 4, 8 * 4, 8 * 4);
    CHECK((aa_poly.red_leaks == 0 && aa_sprt.red_leaks == 0 && aa_edge.red_leaks == 0));
    CHECK((aa_poly.mid_greens > 0 && aa_sprt.mid_greens == 0 && aa_edge.mid_greens == 0));
}

std::array<PreciseVertex, 4> s_slope{};

const PreciseVertex* SlopeProjection([[maybe_unused]] const void* packet)
{
    return s_slope.data();
}

enum class SlopeLayer : std::uint8_t
{
    Opaque,
    Backed,
    Additive
};

template <typename Packet>
void DrawBacking(void (*init)(Packet*), std::int16_t x, std::int16_t y, std::int16_t right,
                 std::int16_t bottom)
{
    auto* p = AllocPrim<Packet>();
    init(p);
    p->g0 = 255U;
    setXY3(p, x, y, right, static_cast<std::int16_t>(y + 2), x, bottom);
    if constexpr (requires { p->x3; })
    {
        p->x3 = right;
        p->y3 = static_cast<std::int16_t>(bottom + 2);
    }
    if constexpr (requires { p->g1; })
    {
        p->g1 = p->g2 = 255U;
        if constexpr (requires { p->g3; })
        {
            p->g3 = 255U;
        }
    }
    SubmitPrim(p);
}

void DrawSlopeTile(std::int16_t x, SlopeLayer layer = SlopeLayer::Opaque, float shift = 0.75F)
{
    const auto right = static_cast<std::int16_t>(x + 16);
    const auto y = static_cast<std::int16_t>(x == 10 ? 10 : 12);
    const auto bottom = static_cast<std::int16_t>(y + 16);
    const auto corner = [shift](int vx, int vy, float depth)
    {
        const auto packed =
            static_cast<std::uint32_t>(vx) | (static_cast<std::uint32_t>(vy) << 16U);
        return PreciseVertex{static_cast<float>(vx) + shift,
                             static_cast<float>(vy),
                             depth,
                             packed,
                             packed,
                             0.0F,
                             0.0F,
                             0.0F,
                             0.0F,
                             0.0F};
    };
    s_slope = {corner(x, y, 1000), corner(right, y + 2, 1000), corner(x, bottom, 1250),
               corner(right, bottom + 2, 1250)};
    if (layer == SlopeLayer::Backed)
    {
        DrawBacking(&SetPolyF3, x, y, right, bottom);
        DrawBacking(&SetPolyG3, x, y, right, bottom);
        DrawBacking(&SetPolyF4, x, y, right, bottom);
        DrawBacking(&SetPolyG4, x, y, right, bottom);
    }
    const bool semi = layer == SlopeLayer::Additive;
    EmitFt4(x, y, right, static_cast<std::int16_t>(y + 2), x, bottom, right,
            static_cast<std::int16_t>(bottom + 2), 0, 0, 16, 16,
            GetTPage(2, semi ? 1 : 0, kTexPageX, kTexPageY), 0U, semi);
}

std::vector<unsigned char> CaptureLitSlope(unsigned scale, bool semi)
{
    BeginCanvas(scale);
    SetPrecision(true);
    UploadTexPage16(
        std::vector<std::uint16_t>(static_cast<std::size_t>(kTexPageSize) * kTexPageSize,
                                   Rgb5551(31, 0, semi ? 0 : 31, true)));
    EmitTile(0, 0, 60, 60, 0, 0, 255);
    DrawSlopeTile(10, semi ? SlopeLayer::Additive : SlopeLayer::Opaque, -0.75F);
    int w = 0;
    int h = 0;
    return CaptureFrameVec(w, h);
}

void TestLayeredSlope()
{
    SetProjectionHooks({nullptr, &SlopeProjection});
    for (unsigned scale : {1U, 2U, 3U, 4U})
    {
        const auto render = [scale](SlopeLayer layer)
        {
            BeginCanvas(scale);
            SetPrecision(true);
            UploadTexPage16(std::vector<std::uint16_t>(
                static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0, true)));
            DrawSlopeTile(10, layer);
            DrawSlopeTile(26);
            int w = 0;
            int h = 0;
            return CaptureFrameVec(w, h);
        };
        const auto opaque = render(SlopeLayer::Opaque);
        CHECK(!opaque.empty());
        const auto backed = render(SlopeLayer::Backed);
        const auto additive = render(SlopeLayer::Additive);
        CHECK(backed == opaque);
        CHECK(additive == opaque);
        const auto lit = CaptureLitSlope(scale, true);
        const auto expected = CaptureLitSlope(scale, false);
        CHECK((!lit.empty() && lit == expected));
    }
    SetPrecision(false);
    SetProjectionHooks({});
}

void TestSubpixelSlope()
{
    SetProjectionHooks({nullptr, &SlopeProjection});
    const auto render = [](unsigned scale, bool enabled)
    {
        BeginCanvas(scale);
        SetPrecision(enabled);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        DrawSlopeTile(10);
        DrawSlopeTile(26);
        return ReadVRAM(0, 0, kCanvasSize, kCanvasSize);
    };
    const auto reference = render(1, false);
    for (int scale : {1, 2, 3, 4})
    {
        CHECK(render(static_cast<unsigned>(scale), true) == reference);
        int width = 0;
        int height = 0;
        const auto image = CaptureFrameVec(width, height);
        CHECK((width >= 44 * scale && height >= 24 * scale && !image.empty()));
        if (width < 44 * scale || height < 24 * scale || image.empty())
        {
            continue;
        }
        for (int x = 11 * scale; x < 42 * scale; ++x)
        {
            CHECK(image[GridIdx(x, 20 * scale, width) * 3U] == 255U);
        }
        CHECK(image[GridIdx(10 * scale, 20 * scale, width) * 3U] == (scale == 1 ? 255U : 0U));
    }
    SetPrecision(false);
    SetProjectionHooks({});
}

void TestWallTileSeamSampling()
{
    constexpr int kLeftU = 32;
    constexpr int kRightU = 47;
    constexpr int kScale = 4;
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) * kTexPageSize,
                                   Rgb5551(31U, 0U, 0U));
    for (int y = 0; y < kTexPageSize; ++y)
    {
        tex[GridIdx(kLeftU, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
        tex[GridIdx(kRightU, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
    }
    const auto render = [&](unsigned scale)
    {
        BeginCanvas(scale);
        UploadTexPage16(tex);
        const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
        // Two wedges with the short edge on opposite sides, followed by a wider triangle.
        EmitFt4(30, 8, 30, 8, 29, 60, 30, 48, kLeftU, 0, kRightU, 36, tpage);
        EmitFt4(36, 8, 36, 8, 36, 48, 37, 60, kLeftU, 0, kRightU, 36, tpage);
        EmitFt4(46, 8, 46, 8, 41, 60, 46, 48, kLeftU, 0, kRightU, 36, tpage);
        return ReadVRAM(0, 0, kCanvasSize, kCanvasSize);
    };
    const auto native = render(1U);
    CHECK(render(kScale) == native);
    CheckCapturedNoRedAndHasColor(28, 8, 4, 52, kScale, false);
    CheckCapturedNoRedAndHasColor(34, 8, 5, 52, kScale, false);
    int width = 0;
    int height = 0;
    const auto scaled = CaptureFrameVec(width, height);
    CHECK(!scaled.empty());
    if (!scaled.empty())
    {
        CHECK(AnalyzeGreenBand(scaled, width, 41 * kScale, 8 * kScale, 6 * kScale, 52 * kScale)
                  .red_leaks > 0);
    }
    platform::gfx::SetInternalResolution(1U);
}

void UploadStripePatternFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 240;
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH),
                                     Rgb5551(2U, 2U, 2U));
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if ((x & 1) == 0)
            {
                frame[GridIdx(x, y, kW)] = Rgb5551(30U, 30U, 30U);
            }
        }
    }
    RECT rect{0, 0, kW, kH};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(frame.data()));
    DrawSync(0);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kW, kH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void TestOutputFilterSelectors()
{
    BeginCanvas(1U);
    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    UploadStripePatternFrame();

    int gw = 0;
    int gh = 0;
    const auto base_game = CaptureFrameVec(gw, gh);
    constexpr int kOutW = 800;
    constexpr int kOutH = 600;

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    const auto out_nearest = CapturePresentVec(kOutW, kOutH);
    const auto game_nearest = CaptureFrameVec(gw, gh);

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Bilinear));
    const auto out_bilinear = CapturePresentVec(kOutW, kOutH);
    const auto game_bilinear = CaptureFrameVec(gw, gh);

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    const auto out_sharp = CapturePresentVec(kOutW, kOutH);
    const auto game_sharp = CaptureFrameVec(gw, gh);

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Bicubic));
    const auto out_bicubic = CapturePresentVec(kOutW, kOutH);
    const auto game_bicubic = CaptureFrameVec(gw, gh);

    using namespace platform::gfx;
    SetSceneLighting(0, 0, {.diorama_details = true});
    SetOutputFilter(static_cast<int>(OutputFilter::SharpBilinear));
    const auto sharp = CapturePresentVec(kOutW, kOutH);
    SetOutputFilter(static_cast<int>(OutputFilter::PixelArtAA));
    const auto coverage = CapturePresentVec(kOutW, kOutH);
    CHECK((sharp != coverage && sharp != out_bilinear && coverage != out_bilinear));
    const auto native = CapturePresentVec(320, 240);
    SetDisplayEffect(static_cast<int>(DisplayEffect::Lcd));
    CHECK(CapturePresentVec(320, 240) == native);
    CHECK(CapturePresentVec(kOutW, kOutH) != coverage);
    // At one output sample per console dot a gray signal must not resolve a colored stripe.
    for (const auto effect :
         {DisplayEffect::Crt, DisplayEffect::CrtHeavy, DisplayEffect::Lcd, DisplayEffect::Ntsc,
          DisplayEffect::NtscCrt, DisplayEffect::NtscCrtHeavy})
    {
        CAPTURE(static_cast<int>(effect));
        SetDisplayEffect(static_cast<int>(effect));
        const auto gray = CapturePresentVec(320, 240);
        CHECK(gray.size() == native.size());
        int tint = 0;
        for (std::size_t i = 0; i + 2U < gray.size(); i += 3U)
        {
            const auto [low, high] = std::minmax({gray[i], gray[i + 1U], gray[i + 2U]});
            tint = std::max(tint, high - low);
        }
        CHECK(tint <= 1);
    }
    SetDisplayEffect(static_cast<int>(DisplayEffect::None));
    SetOutputFilter(static_cast<int>(OutputFilter::Cas));
    SetPostEffects({.cas_sharpness = 5});
    const auto light = CapturePresentVec(kOutW, kOutH);
    SetPostEffects({.cas_sharpness = 100});
    const auto strong = CapturePresentVec(kOutW, kOutH);
    SetPostEffects({});
    CHECK((light != strong && strong != out_bilinear));
    SetOutputFilter(static_cast<int>(OutputFilter::Fsr1));
    const auto fsr_native = CapturePresentVec(320, 240);
    CHECK(fsr_native.size() == native.size());
    CHECK(detail::PostPass(detail::PostSlot::FsrEasu).target.Get() == nullptr);
    const auto reduced = CapturePresentVec(160, 120);
    // Two gray columns share one output sample. A reconstruction kernel must not alias to either
    // pole.
    const auto half = reduced.at(GridIdx(80, 60, 160) * 3U);
    CHECK(half > 100U);
    CHECK(half < 160U);
    const auto upscaled = CapturePresentVec(kOutW, kOutH);
    CHECK(detail::PostPass(detail::PostSlot::FsrEasu).target.Get() != nullptr);
    CHECK((upscaled != out_bilinear && upscaled != coverage && upscaled != strong));
    CHECK((CapturePresentVec(kOutW, kOutH) == upscaled));
    CHECK((CaptureFrameVec(gw, gh) == base_game));
    SetSceneLighting(0, 0);

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));

    // Each output filter pass produces a distinct result.
    CHECK(out_nearest != out_bilinear);
    CHECK((out_sharp != out_nearest && out_sharp != out_bilinear));
    CHECK((out_bicubic != out_nearest && out_bicubic != out_bilinear && out_bicubic != out_sharp));

    // Game-frame capture stays completely unfiltered across every output scaling filter.
    CHECK(game_nearest == base_game);
    CHECK(game_bilinear == base_game);
    CHECK(game_sharp == base_game);
    CHECK(game_bicubic == base_game);
}

void UploadDiagonalEdgeFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 240;
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH),
                                     Rgb5551(2U, 2U, 2U));
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if (x > y + 40)
            {
                frame[GridIdx(x, y, kW)] = Rgb5551(30U, 30U, 30U);
            }
        }
    }
    RECT rect{0, 0, kW, kH};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(frame.data()));
    DrawSync(0);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kW, kH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void TestPostFilterChainAndLazyMemory()
{
    BeginCanvas(1U);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    UploadDiagonalEdgeFrame();

    constexpr int kOutW = 640;
    constexpr int kOutH = 480;
    int gw = 0;
    int gh = 0;
    const auto base_game = CaptureFrameVec(gw, gh);
    const auto out_none = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_off = platform::gfx::GetVideoStats().vram_used_bytes;

    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::Fxaa));
    const auto out_fxaa = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_fxaa = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(out_fxaa != out_none);
    CHECK(bytes_fxaa > bytes_off);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::Crt));
    const auto out_crt = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_crt = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK((out_crt != out_none && out_crt != out_fxaa));
    CHECK(bytes_crt > bytes_off);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::FxaaCrt));
    const auto out_both = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_both = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK((out_both != out_none && out_both != out_fxaa && out_both != out_crt));
    CHECK(bytes_both > bytes_crt);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    // Deselecting releases every post-filter target and returns GPU memory to exact baseline.
    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);
    CHECK(CapturePresentVec(kOutW, kOutH) == out_none);

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void EmitWidescreenTestScene()
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1;
    draw.r0 = 0;
    draw.g0 = 0;
    draw.b0 = 0;
    PutDrawEnv(&draw);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, 240);
    PutDispEnv(&disp);
    SetDispMask(1);

    auto emit_tile =
        [](int x, int y, int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b, bool semi)
    {
        auto* t = AllocPrim<TILE>();
        SetTile(t);
        SetSemiTrans(t, semi ? 1 : 0);
        t->x0 = static_cast<std::int16_t>(x);
        t->y0 = static_cast<std::int16_t>(y);
        t->w = static_cast<std::int16_t>(w);
        t->h = static_cast<std::int16_t>(h);
        t->r0 = r;
        t->g0 = g;
        t->b0 = b;
        SubmitPrim(t);
    };
    // Left extra-column marker, right extra-column marker, centred UI marker, fullscreen dim fade.
    emit_tile(-40, 20, 20, 20, 240U, 0U, 0U, false);
    emit_tile(330, 20, 20, 20, 0U, 0U, 240U, false);
    emit_tile(10, 100, 20, 20, 0U, 240U, 0U, false);
    emit_tile(0, 0, 320, 240, 64U, 64U, 64U, true);
    DrawSync(0);
}

void CheckWidescreenFramePixels(const std::vector<unsigned char>& wide_rgb, int cw, int extra,
                                int scale)
{
    const auto px_at = [&](int x, int y)
    {
        const std::size_t off = GridIdx(x * scale, y * scale, cw) * 3U;
        return std::array<unsigned char, 3>{wide_rgb[off], wide_rgb[off + 1U], wide_rgb[off + 2U]};
    };
    const auto left_red = px_at(extra - 30, 30);
    const auto right_blue = px_at(extra + 340, 30);
    const auto center_green = px_at(extra + 20, 110);
    const auto left_fade = px_at(4, 200);
    const auto right_fade = px_at((cw / scale) - 5, 200);
    CHECK((left_red[0] > 120U && left_red[2] < 60U));
    CHECK((right_blue[2] > 120U && right_blue[0] < 60U));
    CHECK((center_green[1] > 120U && center_green[0] < 60U));
    CHECK((left_fade[0] > 16U && left_fade[1] > 16U && left_fade[2] > 16U));
    CHECK((right_fade[0] == left_fade[0] && right_fade[1] == left_fade[1] &&
           right_fade[2] == left_fade[2]));
}

void RunGPUConformanceCoreBody()
{
    ResetGraph(0);

    TestPolygonCornerSampling();
    TestSpriteAndWindowWrap();
    TestWideEffectUvs();
    TestPolygonRoundsUvToNearest();
    TestDitheringRules();
    TestMoveImageOverlapAndSetDrawEnv();
    TestLazyDstNxAllocation();
    TestLoadImageContentHashDedup();
    TestPs1RuleConformanceTable();
    TestHwBlendChainedExactnessForMode(1U, platform::gfx::AntiAliasMode::Off);
    TestHwBlendChainedExactnessForMode(4U, platform::gfx::AntiAliasMode::Off);
    TestHwBlendChainedExactnessForMode(4U, platform::gfx::AntiAliasMode::Msaa4x);
    TestFoldedTexturedQuad();
    TestHwBlendTexturedMixedStp();
    TestSemiTransStpParityFiltering();
    TestIsolatedOverlayTexturedSubtractive();
    TestGouraudLineAndDeferredMsaa();
    TestGPUComputeUpscalersMatchCPU();
    TestGPUBusyCounters();
    TestRuntimeSimdParity();
    TestShaderHotReloadAtomicSwap();
}

void RunGPUConformanceLightingBody()
{
    ResetGraph(0);

    TestRenderOverridesAndCompanionPbr();
    TestBattleOcclusionRevealAndOverdraw();
    TestZLayerIsolationAndWeather();
    TestModernShadersAndSceneDepth();
    TestComposabilityAndMicroFxMatrix();
    TestShadowHashInvalidation();
    TestSceneLighting();
    TestSelectiveGlow();
    TestGlowPalette();
    TestTextureBrightmap();
}

void RunGPUConformancePostBody()
{
    ResetGraph(0);

    TestRotatingCameraFieldMotion();
    TestPresentationPipeline();
}

int RunGPUConformanceSlice(const char* filter, const char* label)
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    platform::gfx::RegisterPostFilters();
    platform::gfx::RegisterTextureUpscaler();
    platform::SetHeadlessMode(true);
    const std::optional<platform::RendererMode> prev_renderer = platform::PreferredRenderer();
    const char* env_renderer = core::os::GetEnv("BOF3_RENDERER");
    const bool override_renderer =
        !prev_renderer.has_value() && (env_renderer == nullptr || env_renderer[0] == '\0');
    if (override_renderer)
    {
        platform::SetPreferredRenderer(platform::RendererMode::Vulkan);
    }
    if (!InitPlatform() || platform::gfx::SoftwareRendering())
    {
        if (platform::gfx::SoftwareRendering())
        {
            platform::ShutdownPlatform();
        }
        if (override_renderer)
        {
            platform::SetPreferredRenderer(prev_renderer);
        }
        std::fprintf(stderr, "%s: skipping (no GPU backend available)\n", label);
        constexpr int kSkipReturnCode = 77;
        return kSkipReturnCode;
    }

    doctest::Context ctx;
    ctx.addFilter("test-case", filter);
    const int rc = ctx.run();
    platform::ShutdownPlatform();
    if (override_renderer)
    {
        platform::SetPreferredRenderer(prev_renderer);
    }
    return rc;
}

} // namespace psx::test

TEST_CASE("gpu_conformance_core_test: ps1 rules, hw blend, upscalers, and simd")
{
    psx::test::RunGPUConformanceCoreBody();
}

TEST_CASE("gpu_conformance_lighting_test: lighting, battle occlusion, and shaders")
{
    psx::test::RunGPUConformanceLightingBody();
}

TEST_CASE("gpu_conformance_post_test: motion, widescreen, and post filters")
{
    psx::test::RunGPUConformancePostBody();
}

TEST_CASE("gpu_conformance_test: full gpu conformance suite")
{
    psx::test::RunGPUConformanceCoreBody();
    psx::test::RunGPUConformanceLightingBody();
    psx::test::RunGPUConformancePostBody();
}

namespace
{
int RunCoreTest(int /*argc*/, char** /*argv*/)
{
    return psx::test::RunGPUConformanceSlice("gpu_conformance_core_test*",
                                             "gpu_conformance_core_test");
}

int RunLightingTest(int /*argc*/, char** /*argv*/)
{
    return psx::test::RunGPUConformanceSlice("gpu_conformance_lighting_test*",
                                             "gpu_conformance_lighting_test");
}

int RunPostTest(int /*argc*/, char** /*argv*/)
{
    return psx::test::RunGPUConformanceSlice("gpu_conformance_post_test*",
                                             "gpu_conformance_post_test");
}

int RunTest(int /*argc*/, char** /*argv*/)
{
    return psx::test::RunGPUConformanceSlice("gpu_conformance_test:*", "gpu_conformance_test");
}

const test_suite::Entry kCoreEntry{"gpu_conformance_core_test", RunCoreTest};
const test_suite::Entry kLightingEntry{"gpu_conformance_lighting_test", RunLightingTest};
const test_suite::Entry kPostEntry{"gpu_conformance_post_test", RunPostTest};
const test_suite::Entry kEntry{"gpu_conformance_test", RunTest};

} // namespace

#endif
