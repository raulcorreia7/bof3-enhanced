#if defined(TEST_CPU_VIDEO)

  #include "console/gpu/video.h"

  #include "base/hash.h"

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

int main()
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
    if (video->PushPrim(kOpaquePixel.data(), kPrimitiveWords) != kPrimitiveWords ||
        video->PushPrim(kClippedPixel.data(), kPrimitiveWords) != kPrimitiveWords)
    {
        std::fputs("cpu video did not consume both words of each primitive\n", stderr);
        return 1;
    }

    TransferWords readback{};
    video->StoreImage(kRect, readback.data());
    const auto pixels = std::bit_cast<Pixels>(readback);
    const auto hash = core::Fnv1a64Le16<std::uint16_t>(pixels);
    // Player ed18744 GPUREAD after GP0 A0, E3/E4/E5, two 68 packets and C0.
    constexpr Pixels kExpected{1, 0x305F, 3, 4, 5, 6};
    constexpr std::uint64_t kExpectedHash = 0x6B9A29680526A4C7ULL;
    if (pixels != kExpected || hash != kExpectedHash)
    {
        std::fprintf(stderr, "cpu video readback mismatch: %016llx, expected %016llx\n",
                     static_cast<unsigned long long>(hash),
                     static_cast<unsigned long long>(kExpectedHash));
        return 1;
    }
    if (!RejectsOutOfBoundsTransfer(*video))
    {
        std::fputs("cpu video accepted a malformed transfer rectangle\n", stderr);
        return 1;
    }
    std::printf("cpu video readback: %016llx\n", static_cast<unsigned long long>(hash));
    return 0;
}

#else

  #include "console/gpu/precision.h"
  #include "console/gpu/scene.h"
  #include "console/kernel/vsync.h"
  #include "console/psyq/libgpu.h"
  #include "console/psyq/libgte.h"
  #include "console/psyq/precision.h"

  #include "base/cpu.h"
  #include "base/math.h"
  #if defined(ENGINE_MOD_STORE_HTTP)
    #include "platform/video/mpeg1.h"
  #endif
  #include "platform/video/hdr_color.h"
  #include "platform/video/render_overrides.h"
  #include "platform/video/sdl/internal.h"
  #include "platform/video/tex_upscale.h"
  #include "platform/video/video.h"
  #include "platform/video/weather_particles.h"
  #include "platform/window/host.h"
  #include <SDL3/SDL_hints.h>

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

  #define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{
int s_failures = 0;

constexpr int kCanvasSize = 256;
constexpr int kTexPageX = 512;
constexpr int kTexPageY = 0;
constexpr int kTexPageSize = 256;
constexpr std::uint16_t kStpBit = 0x8000U;
constexpr std::uint16_t kChanMask = 0x1FU;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++s_failures;
    }
}

constexpr std::uint16_t Rgb5551(unsigned r5, unsigned g5, unsigned b5, bool stp = false)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    return static_cast<std::uint16_t>((r5 & kChanMask) | ((g5 & kChanMask) << kShiftG) |
                                      ((b5 & kChanMask) << kShiftB) | (stp ? kStpBit : 0U));
}

constexpr std::size_t GridIdx(int x, int y, int stride)
{
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(stride)) +
           static_cast<std::size_t>(x);
}

alignas(8) std::array<std::uint8_t, 65536> s_prim_pool{};
std::size_t s_prim_pool_used = 0U;

template <typename T> T* AllocPrim()
{
    constexpr std::size_t kAlign = alignof(std::uint64_t);
    s_prim_pool_used = (s_prim_pool_used + (kAlign - 1U)) & ~(kAlign - 1U);
    void* ptr = s_prim_pool.data() + s_prim_pool_used;
    s_prim_pool_used += sizeof(T);
    std::memset(ptr, 0, sizeof(T));
    return static_cast<T*>(ptr);
}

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

void BeginCanvas(std::uint32_t scale, bool dither = false)
{
    s_prim_pool_used = 0U;
    platform::SetInternalResolution(scale);
    platform::SetDitherMode(0);
    platform::PresentDisplay(true);
    platform::ResetGPUForSoftReset();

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
             std::uint8_t u1, std::uint8_t v1, std::uint16_t tpage, std::uint16_t clut = 0U,
             bool semi = false)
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
    unsigned char* rgb = platform::AllocCapturedFrame(cw, ch);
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
    unsigned char* rgb = platform::AllocCapturedFrame(cw, ch);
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
    const std::uint16_t first = fb[0];
    return std::ranges::any_of(fb, [first](std::uint16_t px) { return px != first; });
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

void TestPolygonDithering(std::uint8_t mid, std::uint16_t tpage)
{
    auto* pg4 = AllocPrim<POLY_G4>();
    SetPolyG4(pg4);
    pg4->r0 = pg4->r1 = pg4->r2 = pg4->r3 = mid;
    pg4->g0 = pg4->g1 = pg4->g2 = pg4->g3 = mid;
    pg4->b0 = pg4->b1 = pg4->b2 = pg4->b3 = mid;
    SetQuadBox(pg4, 0);
    SubmitPrim(pg4);
    CHECK(BlockHasDitherVariance(2, 2, 8, 8));

    auto* pf4 = AllocPrim<POLY_F4>();
    SetPolyF4(pf4);
    pf4->r0 = pf4->g0 = pf4->b0 = mid;
    SetQuadBox(pf4, 24);
    SubmitPrim(pf4);
    CHECK(!BlockHasDitherVariance(26, 2, 8, 8));

    auto* ft4_mod = AllocPrim<POLY_FT4>();
    SetPolyFT4(ft4_mod);
    SetShadeTex(ft4_mod, 0);
    ft4_mod->r0 = ft4_mod->g0 = ft4_mod->b0 = mid;
    SetQuadBox(ft4_mod, 48);
    SetQuadUv(ft4_mod, tpage);
    SubmitPrim(ft4_mod);
    CHECK(BlockHasDitherVariance(50, 2, 8, 8));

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

    EmitTile(0, 32, 16, 16, mid, mid, mid);
    CHECK(!BlockHasDitherVariance(2, 34, 8, 8));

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

constexpr int kRuleCanvas = 64;
constexpr int kClut4Y = 256;
constexpr int kClut8Y = 257;
constexpr std::array<std::array<int, 4>, 4> kPs1Dither = {{
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
}};

std::uint16_t Color8To5(unsigned c8)
{
    return static_cast<std::uint16_t>((c8 * 31U + 127U) / 255U);
}

std::uint16_t PackRgb555(unsigned r8, unsigned g8, unsigned b8)
{
    return Rgb5551(Color8To5(r8), Color8To5(g8), Color8To5(b8), false);
}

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
            c = core::Clamp(c + d, 0, 255);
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
                    std::uint8_t b, bool semi = false)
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

struct DiffSummary
{
    int count = 0;
    int first_x = -1;
    int first_y = -1;
    std::uint16_t expected = 0;
    std::uint16_t actual = 0;
};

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
    unsigned char* rgb = platform::AllocCapturedFrame(cw, ch);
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
        ++s_failures;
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

void TestScaledTargetRetry()
{
    namespace detail = platform::gfx::detail;
    BeginCanvas(2U);
    auto& gpu = detail::ActiveGPU();
    const unsigned scale = gpu.targets.requested_nx_scale;
    const SDL_GPUSampleCount samples = gpu.targets.requested_samples;
    gpu.targets.requested_samples = SDL_GPU_SAMPLECOUNT_2;
    CHECK(gpu.targets.msaa_samples == SDL_GPU_SAMPLECOUNT_1);
    CHECK(detail::IsInternalResUpToDate(2U, scale, SDL_GPU_SAMPLECOUNT_2, false));
    CHECK(!detail::IsInternalResUpToDate(2U, scale, SDL_GPU_SAMPLECOUNT_4, false));
    gpu.targets.requested_samples = samples;
    static_assert(detail::AutoInternalResCap(2048) == 2U);
    static_assert(detail::AutoInternalResCap(detail::kLowMemoryMiB) == 2U);
    static_assert(detail::AutoInternalResCap(8192) == detail::kAutoInternalResMax);
}

void TestLazyDstNxAllocation()
{
    constexpr std::uint64_t kOneMiB = 1024ULL * 1024ULL;
    BeginCanvas(1U);
    const std::uint64_t bytes_1x = platform::GetVideoStats().vram_used_bytes;
    CHECK(bytes_1x < 16ULL * kOneMiB);

    BeginCanvas(8U);
    auto* opaque = AllocPrim<POLY_F4>();
    setPolyF4(opaque);
    setRGB0(opaque, 0x80, 0x40, 0x20);
    setXY4(opaque, 0, 0, 32, 0, 0, 32, 32, 32);
    SubmitPrim(opaque);
    const std::uint64_t bytes_8x_opaque = platform::GetVideoStats().vram_used_bytes;
    CHECK(bytes_8x_opaque < 160ULL * kOneMiB);

    auto* semi = AllocPrim<POLY_F4>();
    setPolyF4(semi);
    setSemiTrans(semi, 1);
    setRGB0(semi, 0x40, 0x40, 0x40);
    setXY4(semi, 8, 8, 24, 8, 8, 24, 24, 24);
    SubmitPrim(semi);
    const std::uint64_t bytes_8x_semi = platform::GetVideoStats().vram_used_bytes;
    CHECK(bytes_8x_semi >= bytes_8x_opaque + (120ULL * kOneMiB));

    BeginCanvas(1U);
    const std::uint64_t bytes_back_1x = platform::GetVideoStats().vram_used_bytes;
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

    const platform::VideoStats s0 = platform::GetVideoStats();
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::VideoStats s1 = platform::GetVideoStats();
    CHECK(s1.vram_upload_total == s0.vram_upload_total + 1U);
    CHECK(s1.vram_upload_skips == s0.vram_upload_skips);

    // Repeat identical LoadImage at same rect -> skipped by content hash.
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::VideoStats s2 = platform::GetVideoStats();
    CHECK(s2.vram_upload_total == s1.vram_upload_total + 1U);
    CHECK(s2.vram_upload_skips == s1.vram_upload_skips + 1U);
    CHECK(ReadVRAM(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);

    // Overwrite overlapping VRAM via ClearImage -> subsequent identical LoadImage MUST NOT skip.
    RECT clobber{static_cast<std::int16_t>(kUploadX), static_cast<std::int16_t>(kUploadY), 4, 4};
    ClearImage(&clobber, 0, 0, 0);
    DrawSync(0);
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::VideoStats s3 = platform::GetVideoStats();
    CHECK(s3.vram_upload_total == s2.vram_upload_total + 1U);
    CHECK(s3.vram_upload_skips == s2.vram_upload_skips);
    CHECK(ReadVRAM(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);

    // Flip 1 pixel -> content hash changes -> NOT skipped and updates VRAM.
    pixels[17] = kPatB;
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const platform::VideoStats s4 = platform::GetVideoStats();
    CHECK(s4.vram_upload_total == s3.vram_upload_total + 1U);
    CHECK(s4.vram_upload_skips == s3.vram_upload_skips);
    CHECK(ReadVRAM(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);
}

struct PresentBorderCase
{
    int win_w;
    int win_h;
    platform::AspectMode mode;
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
    platform::SetAspectMode(static_cast<int>(c.mode));
    unsigned char* rgb = platform::AllocCapturedPresentFrame(c.win_w, c.win_h);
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
    platform::SetInternalResolution(1U);
    platform::SetPresentShader(1);
    UploadBorderTestFrame();
    constexpr std::array<PresentBorderCase, 8> kCases = {{
        {640, 360, platform::AspectMode::FourThree, 80, 0, 480, 360, false},
        {640, 360, platform::AspectMode::Integer, 160, 60, 320, 240, false},
        {640, 360, platform::AspectMode::Stretch, 0, 0, 640, 360, false},
        {640, 360, platform::AspectMode::Crop16x9, 0, 0, 640, 360, true},
        {1280, 720, platform::AspectMode::FourThree, 160, 0, 960, 720, false},
        {1280, 720, platform::AspectMode::Integer, 160, 0, 960, 720, false},
        {1280, 720, platform::AspectMode::Stretch, 0, 0, 1280, 720, false},
        {1280, 720, platform::AspectMode::Crop16x9, 0, 0, 1280, 720, true},
    }};
    for (const PresentBorderCase& c : kCases)
    {
        CheckPresentBorderCase(c);
    }
    platform::SetAspectMode(0);
    platform::SetPresentShader(0);
}

std::vector<unsigned char> CaptureFrameVec(int& w, int& h)
{
    unsigned char* raw = platform::AllocCapturedFrame(w, h);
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
    unsigned char* raw = platform::AllocCapturedPresentFrame(w, h);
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
                                                platform::TextureFilter mode, int& cw, int& ch)
{
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    BeginCanvas(4U);
    UploadTexPage16(tex);
    platform::SetTextureFilter(static_cast<int>(mode));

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
    CHECK(poly.red_leaks == 0 && sprt.red_leaks == 0 && edge.red_leaks == 0);
    if (expect_blended)
    {
        CHECK(poly.mid_greens > 0 && sprt.mid_greens > 0 && edge.mid_greens > 0);
    }
    else
    {
        CHECK(poly.mid_greens == 0 && sprt.mid_greens == 0 && edge.mid_greens == 0);
    }
}

void TestTextureFilterSelectors()
{
    const auto tex = BuildFilterTestTexture();
    int cw = 0;
    int ch = 0;
    const auto nearest = RenderTexFilterScene(tex, platform::TextureFilter::Nearest, cw, ch);
    const auto bilinear = RenderTexFilterScene(tex, platform::TextureFilter::Bilinear, cw, ch);
    const auto sharp = RenderTexFilterScene(tex, platform::TextureFilter::SharpBilinear, cw, ch);
    const auto pixel_aa = RenderTexFilterScene(tex, platform::TextureFilter::PixelArtAA, cw, ch);
    platform::SetTextureFilter(static_cast<int>(platform::TextureFilter::Nearest));

    CheckTexFilterBand(nearest, cw, false);
    CheckTexFilterBand(bilinear, cw, true);
    CheckTexFilterBand(sharp, cw, true);
    CHECK(sharp != nearest && sharp != bilinear);
    const auto aa_poly = AnalyzeGreenBand(pixel_aa, cw, 8 * 4, 8 * 4, 16 * 4, 16 * 4);
    const auto aa_sprt = AnalyzeGreenBand(pixel_aa, cw, 40 * 4, 8 * 4, 8 * 4, 8 * 4);
    const auto aa_edge = AnalyzeGreenBand(pixel_aa, cw, 64 * 4, 8 * 4, 8 * 4, 8 * 4);
    CHECK(aa_poly.red_leaks == 0 && aa_sprt.red_leaks == 0 && aa_edge.red_leaks == 0);
    CHECK(aa_poly.mid_greens > 0 && aa_sprt.mid_greens == 0 && aa_edge.mid_greens == 0);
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
        CHECK(!lit.empty() && lit == expected);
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
        CHECK(width >= 44 * scale && height >= 24 * scale && !image.empty());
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
    platform::SetInternalResolution(1U);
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
    platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    UploadStripePatternFrame();

    int gw = 0;
    int gh = 0;
    const auto base_game = CaptureFrameVec(gw, gh);
    constexpr int kOutW = 800;
    constexpr int kOutH = 600;

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    const auto out_nearest = CapturePresentVec(kOutW, kOutH);
    const auto game_nearest = CaptureFrameVec(gw, gh);

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Bilinear));
    const auto out_bilinear = CapturePresentVec(kOutW, kOutH);
    const auto game_bilinear = CaptureFrameVec(gw, gh);

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    const auto out_sharp = CapturePresentVec(kOutW, kOutH);
    const auto game_sharp = CaptureFrameVec(gw, gh);

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Bicubic));
    const auto out_bicubic = CapturePresentVec(kOutW, kOutH);
    const auto game_bicubic = CaptureFrameVec(gw, gh);

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));

    // Each output filter pass produces a distinct result.
    CHECK(out_nearest != out_bilinear);
    CHECK(out_sharp != out_nearest && out_sharp != out_bilinear);
    CHECK(out_bicubic != out_nearest && out_bicubic != out_bilinear && out_bicubic != out_sharp);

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
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    UploadDiagonalEdgeFrame();

    constexpr int kOutW = 640;
    constexpr int kOutH = 480;
    int gw = 0;
    int gh = 0;
    const auto base_game = CaptureFrameVec(gw, gh);
    const auto out_none = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_off = platform::GetVideoStats().vram_used_bytes;

    platform::SetPostFilter(static_cast<int>(platform::PostFilter::Fxaa));
    const auto out_fxaa = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_fxaa = platform::GetVideoStats().vram_used_bytes;
    CHECK(out_fxaa != out_none);
    CHECK(bytes_fxaa > bytes_off);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    platform::SetPostFilter(static_cast<int>(platform::PostFilter::Crt));
    const auto out_crt = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_crt = platform::GetVideoStats().vram_used_bytes;
    CHECK(out_crt != out_none && out_crt != out_fxaa);
    CHECK(bytes_crt > bytes_off);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    platform::SetPostFilter(static_cast<int>(platform::PostFilter::FxaaCrt));
    const auto out_both = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_both = platform::GetVideoStats().vram_used_bytes;
    CHECK(out_both != out_none && out_both != out_fxaa && out_both != out_crt);
    CHECK(bytes_both > bytes_crt);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    // Deselecting releases every post-filter target and returns GPU memory to exact baseline.
    platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);
    CHECK(CapturePresentVec(kOutW, kOutH) == out_none);

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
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
                                int scale = 1)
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
    CHECK(left_red[0] > 120U && left_red[2] < 60U);
    CHECK(right_blue[2] > 120U && right_blue[0] < 60U);
    CHECK(center_green[1] > 120U && center_green[0] < 60U);
    CHECK(left_fade[0] > 16U && left_fade[1] > 16U && left_fade[2] > 16U);
    CHECK(right_fade[0] == left_fade[0] && right_fade[1] == left_fade[1] &&
          right_fade[2] == left_fade[2]);
}

void TestWidescreenViewportGeometry()
{
    constexpr float kBaseAspect = 4.0F / 3.0F;
    CHECK(platform::ResolveWidescreenExtraCols(1280, 800, kBaseAspect) == 32);
    CHECK(platform::ResolveWidescreenExtraCols(1920, 1080, kBaseAspect) == 53);
    CHECK(platform::ResolveWidescreenExtraCols(2160, 1080, kBaseAspect) == 80);
    CHECK(platform::ResolveWidescreenExtraCols(3440, 1440, kBaseAspect) == 127);
    CHECK(platform::ResolveWidescreenExtraCols(3840, 1200, kBaseAspect) == 224);
    CHECK(platform::ResolveWidescreenExtraCols(3840, 1080, kBaseAspect) == 267);
    CHECK(platform::ResolveWidescreenExtraCols(5120, 1440, kBaseAspect) == 267);
    CHECK(platform::ResolveWidescreenExtraCols(3840, 960, kBaseAspect) == 320);
    const float console_par = platform::ConsoleDisplayAspect(256, 240, false);
    CHECK(platform::ResolveWidescreenExtraCols(5120, 1440, console_par) == 307);
    CHECK(platform::ResolveWidescreenExtraCols(3840, 960, console_par) == 365);
    CHECK(platform::ResolveWidescreenExtraCols(6000, 1000, kBaseAspect) ==
          psx::kMaxWidescreenExtraCols);
    CHECK(platform::ResolveWidescreenExtraCols(1024, 768, kBaseAspect) == 0);
    CHECK(platform::ResolveWidescreenExtraCols(1080, 2400, kBaseAspect) == 0);
    CHECK(platform::ResolveWidescreenExtraCols(0, 0, kBaseAspect) == 0);
    CHECK(platform::ResolveWidescreenExtraCols(1920, 1080, 0.0F) == 0);
    constexpr platform::PresentRect kWideSource{0, 240, 560, 240};
    constexpr platform::PresentRect kCropped{66, 240, 427, 240};
    const auto crop = platform::ComputePresentLayout(platform::AspectMode::Crop16x9, 1280, 720,
                                                     kWideSource, 560, 240, 21.0F / 9.0F);
    CHECK(crop.src == kCropped);
    constexpr platform::PresentRect kSafe{20, 10, 760, 420};
    constexpr platform::PresentRect kScaledSafe{40, 20, 1520, 840};
    CHECK(platform::MapSafeAreaToDrawable(kSafe, 800, 450, 1600, 900) == kScaledSafe);
}

void CheckWidescreenLayerClip(int extra)
{
    int cw = 0;
    int ch = 0;
    // A sliding menu must not cover the blue scenery marker beyond x=320.
    // The following layer can still draw a red marker in that margin.
    std::array<uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    TILE panel{};
    SetTile(&panel);
    setRGB0(&panel, 0, 240, 0);
    setXY0(&panel, 310, 20);
    setWH(&panel, 40, 20);
    AddPrim(&layers[1], &panel);
    TILE marker{};
    SetTile(&marker);
    setRGB0(&marker, 240, 0, 0);
    setXY0(&marker, 330, 20);
    setWH(&marker, 5, 5);
    AddPrim(layers.data(), &marker);
    psx::SetOrderingTableClip(
        [](const void* root, const void** begin, const void** end)
        {
            *begin = root;
            *end = static_cast<const OT_TYPE*>(root) - 1;
        });
    DrawOTag(&layers[1]);
    psx::SetOrderingTableClip(nullptr);
    DrawSync(0);
    const auto clipped = CaptureFrameVec(cw, ch);
    CHECK(clipped.at((GridIdx(extra + 315, 30, cw) * 3U) + 1U) > 200U);
    CHECK(clipped.at((GridIdx(extra + 340, 30, cw) * 3U) + 2U) > 120U);
    CHECK(clipped.at((GridIdx(extra + 332, 22, cw) * 3U)) > 200U);
}

void TestLeavingWideSceneAllocatesScaledTarget()
{
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(54);
    EmitWidescreenTestScene();
    platform::SetInternalResolution(2U);
    platform::PresentDisplay(true);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 256, 240);
    PutDispEnv(&disp);
    platform::PresentDisplay(true);
    const auto& gpu = platform::gfx::detail::ActiveGPU();
    CHECK(gpu.targets.display_nx && gpu.targets.display_nx_scale == 2U);
    platform::SetWidescreenExtraCols(0);
    platform::SetInternalResolution(1U);
}

void TestWidescreenWideTargetAndSnapshot()
{
    constexpr int kExtra16x9 = 54;
    constexpr int kWideW = 320 + (2 * kExtra16x9);
    constexpr int kDispH = 240;
    constexpr std::size_t kSentinelPixels = std::size_t{16U} * std::size_t{16U};

    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(0);
    const std::uint64_t bytes_off = platform::GetVideoStats().vram_used_bytes;

    std::vector<std::uint16_t> sentinel(kSentinelPixels, Rgb5551(31U, 0U, 31U));
    RECT tex_r{320, 0, 16, 16};
    LoadImage(&tex_r, reinterpret_cast<std::uint32_t*>(sentinel.data()));
    EmitWidescreenTestScene();

    std::vector<std::uint8_t> vram_43;
    std::vector<std::uint8_t> gpu_43;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_43, gpu_43));
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);

    platform::SetWidescreenExtraCols(kExtra16x9);
    CHECK(platform::GetWidescreenExtraCols() == kExtra16x9);
    EmitWidescreenTestScene();
    CHECK(platform::GetVideoStats().vram_used_bytes > bytes_off);

    int cw = 0;
    int ch = 0;
    const auto wide_rgb = CaptureFrameVec(cw, ch);
    CHECK(cw == kWideW && ch == kDispH);
    CheckWidescreenFramePixels(wide_rgb, cw, kExtra16x9);

    std::vector<std::uint8_t> vram_wide;
    std::vector<std::uint8_t> gpu_wide;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_wide, gpu_wide));
    CHECK(vram_wide == vram_43 && gpu_wide == gpu_43);

    CheckWidescreenLayerClip(kExtra16x9);
    CHECK(platform::RestoreVRAMAndGPUSnapshot(vram_43, gpu_43));

    platform::SetWidescreenExtraCols(0);
    CHECK(platform::GetWidescreenExtraCols() == 0);
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);
}

void ClipOrderingTableLayerOne(const void* root, const void** begin, const void** end)
{
    *begin = root;
    *end = static_cast<const OT_TYPE*>(root) - 1;
}

std::vector<unsigned char> RenderClippedClearAndSlide(int extra, int& cw, int& ch)
{
    EmitWidescreenTestScene();
    std::array<uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));

    TILE sliding_before{};
    SetTile(&sliding_before);
    setRGB0(&sliding_before, 0, 240, 0);
    setXY0(&sliding_before, 310, 20);
    setWH(&sliding_before, 40, 20);

    TILE clear_tile{};
    SetTile(&clear_tile);
    setRGB0(&clear_tile, 0, 0, 0);
    setXY0(&clear_tile, -extra, 0);
    setWH(&clear_tile, 320 + (2 * extra), 240);

    TILE sliding_after{};
    SetTile(&sliding_after);
    setRGB0(&sliding_after, 0, 240, 0);
    setXY0(&sliding_after, 310, 60);
    setWH(&sliding_after, 40, 20);

    TILE wide_stripe{};
    SetTile(&wide_stripe);
    setRGB0(&wide_stripe, 0, 180, 180);
    setXY0(&wide_stripe, -extra, 180);
    setWH(&wide_stripe, 320 + (2 * extra), 13);

    TILE top_marker{};
    SetTile(&top_marker);
    setRGB0(&top_marker, 240, 0, 0);
    setXY0(&top_marker, 330, 140);
    setWH(&top_marker, 8, 8);

    AddPrim(&layers[1], &wide_stripe);
    AddPrim(&layers[1], &sliding_after);
    AddPrim(&layers[1], &clear_tile);
    AddPrim(&layers[1], &sliding_before);
    AddPrim(layers.data(), &top_marker);

    psx::SetOrderingTableClip(&ClipOrderingTableLayerOne);
    DrawOTag(&layers[1]);
    psx::SetOrderingTableClip(nullptr);
    DrawSync(0);
    return CaptureFrameVec(cw, ch);
}

std::array<unsigned char, 3> SampleRgbPixel(const std::vector<unsigned char>& buf, int cw, int x,
                                            int y)
{
    const std::size_t off = GridIdx(x, y, cw) * 3U;
    return {buf[off], buf[off + 1U], buf[off + 2U]};
}

void CheckClippedLayerFullscreenFade(int extra, int cw)
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1;
    draw.r0 = 0;
    draw.g0 = 0;
    draw.b0 = 0;
    PutDrawEnv(&draw);
    std::array<uint64_t, 2> fade_layers{};
    ClearOTagR(fade_layers.data(), static_cast<int>(fade_layers.size()));
    POLY_F4 fade{};
    SetPolyF4(&fade);
    SetSemiTrans(&fade, 1);
    setRGB0(&fade, 96, 96, 96);
    setXY4(&fade, 0, 0, 320, 0, 0, 240, 320, 240);
    AddPrim(&fade_layers[1], &fade);
    psx::SetOrderingTableClip(&ClipOrderingTableLayerOne);
    DrawOTag(&fade_layers[1]);
    psx::SetOrderingTableClip(nullptr);
    DrawSync(0);
    int fw = 0;
    int fh = 0;
    const auto faded = CaptureFrameVec(fw, fh);
    CHECK(fw == cw && fh == 240);
    const auto fade_left = SampleRgbPixel(faded, fw, 6, 120);
    const auto fade_center = SampleRgbPixel(faded, fw, extra + 160, 120);
    const auto fade_right = SampleRgbPixel(faded, fw, fw - 7, 120);
    CHECK(fade_center[0] > 16U);
    CHECK(fade_left == fade_center && fade_right == fade_center);
}

void CheckWidescreenClippedLayerMargins(const std::vector<unsigned char>& rgb, int cw, int extra)
{
    constexpr std::array<unsigned char, 3> kBlack{0U, 0U, 0U};
    CHECK(SampleRgbPixel(rgb, cw, 6, 30) == kBlack);
    CHECK(SampleRgbPixel(rgb, cw, extra + 340, 30) == kBlack);
    CHECK(SampleRgbPixel(rgb, cw, cw - 7, 30) == kBlack);
    CHECK(SampleRgbPixel(rgb, cw, extra + 340, 70) == kBlack);
    const auto top_margin = SampleRgbPixel(rgb, cw, extra + 334, 144);
    const auto stripe_left = SampleRgbPixel(rgb, cw, 6, 186);
    const auto stripe_right = SampleRgbPixel(rgb, cw, cw - 7, 186);
    CHECK(top_margin[0] > 200U && top_margin[1] < 32U && top_margin[2] < 32U);
    CHECK(stripe_left[1] > 150U && stripe_left[2] > 150U);
    CHECK(stripe_right[1] > 150U && stripe_right[2] > 150U);
    CheckClippedLayerFullscreenFade(extra, cw);
}

void CheckWidescreenClippedLayerForExtra(int extra, const std::vector<std::uint8_t>& ref_vram,
                                         const std::vector<std::uint8_t>& ref_gpu)
{
    platform::SetWidescreenExtraCols(extra);
    int cw = 0;
    int ch = 0;
    const auto rgb = RenderClippedClearAndSlide(extra, cw, ch);
    CHECK(cw == 320 + (2 * extra) && ch == 240);

    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram, gpu));
    CHECK(vram == ref_vram && gpu == ref_gpu);

    constexpr std::array<unsigned char, 3> kBlack{0U, 0U, 0U};
    CHECK(SampleRgbPixel(rgb, cw, extra + 20, 110) == kBlack);
    const auto sliding_inside = SampleRgbPixel(rgb, cw, extra + 315, 70);
    const auto stripe_center = SampleRgbPixel(rgb, cw, extra + 160, 186);
    CHECK(sliding_inside[1] > 200U && sliding_inside[0] < 32U);
    CHECK(stripe_center[1] > 150U && stripe_center[2] > 150U);

    if (extra > 0)
    {
        CheckWidescreenClippedLayerMargins(rgb, cw, extra);
    }
}

void TestWidescreenClippedLayerFullViewportPrimitives()
{
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(0);
    EmitWidescreenTestScene();
    std::array<uint64_t, 2> ref_layers{};
    ClearOTagR(ref_layers.data(), static_cast<int>(ref_layers.size()));
    TILE ref_clear{};
    SetTile(&ref_clear);
    setRGB0(&ref_clear, 0, 0, 0);
    setXY0(&ref_clear, 0, 0);
    setWH(&ref_clear, 320, 240);
    TILE ref_slide{};
    SetTile(&ref_slide);
    setRGB0(&ref_slide, 0, 240, 0);
    setXY0(&ref_slide, 310, 60);
    setWH(&ref_slide, 40, 20);
    TILE ref_stripe{};
    SetTile(&ref_stripe);
    setRGB0(&ref_stripe, 0, 180, 180);
    setXY0(&ref_stripe, 0, 180);
    setWH(&ref_stripe, 320, 13);
    AddPrim(&ref_layers[1], &ref_stripe);
    AddPrim(&ref_layers[1], &ref_slide);
    AddPrim(&ref_layers[1], &ref_clear);
    DrawOTag(&ref_layers[1]);
    DrawSync(0);
    std::vector<std::uint8_t> ref_vram;
    std::vector<std::uint8_t> ref_gpu;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(ref_vram, ref_gpu));

    constexpr std::array<int, 3> kExtras = {0, 54, 120};
    for (int extra : kExtras)
    {
        CheckWidescreenClippedLayerForExtra(extra, ref_vram, ref_gpu);
    }
    platform::SetWidescreenExtraCols(0);
}

void TestWidescreenOutputFilters()
{
    constexpr int kExtra = 120;
    constexpr int kWidth = 840;
    constexpr int kHeight = 360;
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(kExtra);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
    EmitWidescreenTestScene();
    // A sky strip spanning both margins, with a different colour at each edge.
    EmitTile(-kExtra, 0, 280, 16, 240U, 0U, 0U);
    EmitTile(160, 0, 280, 16, 0U, 0U, 240U);
    for (const auto filter :
         {platform::OutputFilter::SharpBilinear, platform::OutputFilter::Nearest,
          platform::OutputFilter::Bilinear, platform::OutputFilter::Bicubic,
          platform::OutputFilter::PixelArtAA, platform::OutputFilter::Lanczos,
          platform::OutputFilter::Cas, platform::OutputFilter::Fsr1})
    {
        platform::SetOutputFilter(static_cast<int>(filter));
        const auto rgb = CapturePresentVec(kWidth, kHeight);
        if (!rgb.empty())
        {
            CHECK(rgb.front() > 200U);
            CHECK(rgb[(GridIdx(kWidth - 1, 0, kWidth) * 3U) + 2U] > 200U);
            CHECK(rgb[GridIdx(0, kHeight - 1, kWidth) * 3U] > 16U);
            CHECK(rgb.back() > 16U);
        }
    }
    platform::SetWidescreenExtraCols(0);
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
}

void TestSmaaTargetReuse()
{
    constexpr int kOutW = 800;
    constexpr int kOutH = 600;
    constexpr std::uint64_t kRgbaBytes = 4;
    for (const int extra : {0, 54, 120})
    {
        const unsigned scale = extra == 0 ? 1U : 4U;
        BeginCanvas(scale);
        platform::SetWidescreenExtraCols(extra);
        platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
        if (extra == 0)
        {
            UploadDiagonalEdgeFrame();
        }
        else
        {
            EmitWidescreenTestScene();
        }
        const auto base = CapturePresentVec(kOutW, kOutH);
        const auto before = platform::GetVideoStats().vram_used_bytes;
        platform::SetPostFilter(static_cast<int>(platform::PostFilter::Smaa));
        const auto filtered = CapturePresentVec(kOutW, kOutH);
        const auto width = 320U + (2U * static_cast<std::uint64_t>(extra));
        const auto target_bytes = width * 240U * scale * scale * kRgbaBytes;
        const auto used = platform::GetVideoStats().vram_used_bytes - before;
        CHECK(used == 2U * target_bytes);
        CHECK(filtered.size() == base.size() && !filtered.empty());
        CHECK(CapturePresentVec(kOutW, kOutH) == filtered);
        platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
        CHECK(platform::GetVideoStats().vram_used_bytes == before);
        CHECK(CapturePresentVec(kOutW, kOutH) == base);
        platform::SetWidescreenExtraCols(0);
    }
    platform::SetInternalResolution(1U);
}

void TestWidescreenReleases43Targets()
{
    constexpr int kExtra16x9 = 54;
    constexpr unsigned kScale4 = 4U;
    BeginCanvas(kScale4);
    platform::SetWidescreenExtraCols(0);
    const std::uint64_t bytes_43_4x = platform::GetVideoStats().vram_used_bytes;
    platform::SetWidescreenMode(kExtra16x9, false);
    CHECK(platform::GetWidescreenExtraCols() == 0);
    platform::PresentDisplay(true);
    CHECK(platform::GetWidescreenExtraCols() == kExtra16x9);
    EmitWidescreenTestScene();
    const std::uint64_t bytes_wide_4x = platform::GetVideoStats().vram_used_bytes;
    CHECK(bytes_wide_4x < bytes_43_4x);
    platform::SetWidescreenMode(0, false);
    CHECK(platform::GetWidescreenExtraCols() == kExtra16x9);
    platform::PresentDisplay(true);
    CHECK(platform::GetWidescreenExtraCols() == 0);
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_43_4x);
    platform::SetInternalResolution(1U);
}

std::vector<unsigned char> CaptureWidescreenScene(int extra, unsigned scale)
{
    BeginCanvas(scale);
    platform::SetWidescreenExtraCols(extra);
    EmitWidescreenTestScene();
    int width = 0;
    int height = 0;
    auto rgb = CaptureFrameVec(width, height);
    platform::SetWidescreenExtraCols(0);
    return rgb;
}

void TestPausedWidescreenAndScale()
{
    constexpr int kNativeWidth = 320;
    constexpr int kNativeHeight = 240;
    constexpr int kExtra = 54;
    constexpr int kWideWidth = kNativeWidth + (2 * kExtra);
    constexpr unsigned kScale = 2U;
    const auto wide_reference = CaptureWidescreenScene(kExtra, 1U);
    const auto scaled_wide_reference = CaptureWidescreenScene(kExtra, kScale);
    const auto scaled_native_reference = CaptureWidescreenScene(0, kScale);
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(0);
    EmitWidescreenTestScene();
    const auto vblank = VSyncCount();
    std::vector<std::uint8_t> vram_before;
    std::vector<std::uint8_t> gpu_before;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_before, gpu_before));

    int width = 0;
    int height = 0;
    const auto native = CaptureFrameVec(width, height);
    CHECK(!native.empty() && width == kNativeWidth && height == kNativeHeight);
    platform::SetWidescreenMode(kExtra, false);
    platform::PresentPausedFrame();
    const auto wide = CaptureFrameVec(width, height);
    CHECK(!wide.empty() && width == kWideWidth && height == kNativeHeight);
    CHECK(wide == wide_reference);
    if (!wide.empty())
    {
        CheckWidescreenFramePixels(wide, width, kExtra);
    }

    platform::SetInternalResolution(kScale);
    platform::PresentPausedFrame();
    const auto scaled_wide = CaptureFrameVec(width, height);
    CHECK(width == 2 * kWideWidth && height == 2 * kNativeHeight);
    CHECK(scaled_wide == scaled_wide_reference);
    CHECK(platform::GetInternalResolution() == kScale);

    platform::SetWidescreenMode(0, false);
    platform::PresentPausedFrame();
    const auto scaled_native = CaptureFrameVec(width, height);
    CHECK(width == 2 * kNativeWidth && height == 2 * kNativeHeight);
    CHECK(scaled_native == scaled_native_reference);

    std::vector<std::uint8_t> vram_after;
    std::vector<std::uint8_t> gpu_after;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_after, gpu_after));
    CHECK(vram_before == vram_after && gpu_before == gpu_after);
    CHECK(VSyncCount() == vblank);
    platform::SetInternalResolution(1U);
}

void TestPausedWidescreenRetainsGeometry()
{
    constexpr int kNativeWidth = 320;
    constexpr int kNativeHeight = 240;
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
    EmitWidescreenTestScene();
    int width = 0;
    int height = 0;
    const auto native = CaptureFrameVec(width, height);
    CHECK(!native.empty() && width == kNativeWidth && height == kNativeHeight);

    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenMode(54, false);
    platform::PresentPausedFrame();
    CHECK(CaptureFrameVec(width, height) == native);

    platform::SetWidescreenExtraCols(0);
    platform::MarkWidescreenWorld(VSyncCount());
    EmitWidescreenTestScene();
    CHECK(CaptureFrameVec(width, height) == native);
    const auto vblank = VSyncCount();
    const auto vram_bytes = platform::GetVideoStats().vram_used_bytes;
    for (const int extra : {32, 54, 120})
    {
        platform::SetWidescreenMode(extra, false);
        platform::PresentPausedFrame();
        const auto wide = CaptureFrameVec(width, height);
        CHECK(!wide.empty() && width == kNativeWidth + (2 * extra) && height == kNativeHeight);
        if (!wide.empty() && width == kNativeWidth + (2 * extra) && height == kNativeHeight)
        {
            CheckWidescreenFramePixels(wide, width, extra);
        }
        CHECK(platform::GetVideoStats().vram_used_bytes == vram_bytes);
    }

    platform::SetWidescreenMode(32, false);
    platform::PresentPausedFrame();
    const auto composite = CapturePresentVec(824, 360);
    const auto viewport = platform::GetDisplayViewport();
    CHECK(!composite.empty() && viewport.x == 124 && viewport.w == 576 && viewport.h == 360);

    platform::SetWidescreenMode(0, false);
    platform::PresentPausedFrame();
    CHECK(CaptureFrameVec(width, height) == native);
    CHECK(VSyncCount() == vblank);
    platform::KeepWidescreenOverscan(false);
}

void TestPausedWidescreenRescalesGeometry()
{
    constexpr int kExtra = 54;
    constexpr int kWideWidth = 320 + (2 * kExtra);
    BeginCanvas(1U);
    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenExtraCols(kExtra);
    const auto vblank = VSyncCount();
    platform::MarkWidescreenWorld(vblank);
    EmitWidescreenTestScene();
    for (const int scale : {2, 1})
    {
        platform::SetInternalResolution(static_cast<unsigned>(scale));
        platform::PresentPausedFrame();
        int width = 0;
        int height = 0;
        const auto wide = CaptureFrameVec(width, height);
        const bool resized = !wide.empty() && width == kWideWidth * scale && height == 240 * scale;
        CHECK(resized);
        if (resized)
        {
            CheckWidescreenFramePixels(wide, width, kExtra, scale);
        }
    }
    CHECK(VSyncCount() == vblank);
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
}

void TestWidescreenHoldsWhileGuestIdle()
{
    constexpr int kExtra = 54;
    constexpr int kWideWidth = 320 + (2 * kExtra);
    constexpr int kIdleVblanks = 30;
    BeginCanvas(1U);
    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenExtraCols(kExtra);
    platform::MarkWidescreenWorld(VSyncCount());
    EmitWidescreenTestScene();
    int width = 0;
    int height = 0;
    (void)CaptureFrameVec(width, height);
    CHECK(width == kWideWidth);

    for (int i = 0; i < kIdleVblanks; ++i)
    {
        ConsumeOneVBlank();
    }
    const auto idle = CaptureFrameVec(width, height);
    CHECK(!idle.empty() && width == kWideWidth && height == 240);
    if (!idle.empty() && width == kWideWidth && height == 240)
    {
        CheckWidescreenFramePixels(idle, width, kExtra);
    }

    EmitWidescreenTestScene();
    (void)CaptureFrameVec(width, height);
    CHECK(width == 320);
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
}

constexpr int kSwapBufferWidth = 320;
constexpr int kSwapBufferHeight = 240;

void ShowBufferAndDrawTriangle(int shown_y, int drawn_y, std::uint8_t r, std::uint8_t b)
{
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, shown_y, kSwapBufferWidth, kSwapBufferHeight);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, drawn_y, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1U;
    PutDrawEnv(&draw);
    auto* tri = AllocPrim<POLY_F3>();
    SetPolyF3(tri);
    tri->r0 = r;
    tri->b0 = b;
    tri->x0 = 13;
    tri->y0 = 7;
    tri->x1 = 301;
    tri->y1 = 61;
    tri->x2 = 97;
    tri->y2 = 229;
    SubmitPrim(tri);
}

void ShowBuffer(int shown_y)
{
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, shown_y, kSwapBufferWidth, kSwapBufferHeight);
    PutDispEnv(&disp);
}

struct SwapFrames
{
    std::vector<unsigned char> shown;
    std::vector<unsigned char> next;
};

SwapFrames DrawSwapFrames(unsigned capture_scale, unsigned paused_scale)
{
    constexpr std::uint8_t kFull = 240U;
    BeginCanvas(capture_scale);
    ShowBufferAndDrawTriangle(kSwapBufferHeight, 0, kFull, 0U);
    ShowBufferAndDrawTriangle(0, kSwapBufferHeight, 0U, kFull);
    DrawSync(0);
    if (paused_scale != capture_scale)
    {
        platform::SetInternalResolution(paused_scale);
        platform::PresentPausedFrame();
    }
    int width = 0;
    int height = 0;
    SwapFrames frames;
    frames.shown = CaptureFrameVec(width, height);
    CHECK(width == kSwapBufferWidth * static_cast<int>(paused_scale));
    ShowBuffer(kSwapBufferHeight);
    frames.next = CaptureFrameVec(width, height);
    return frames;
}

void TestPausedResolutionRedrawsLastFrames()
{
    constexpr unsigned kScale = 4U;
    const SwapFrames reference = DrawSwapFrames(kScale, kScale);
    const SwapFrames paused = DrawSwapFrames(1U, kScale);
    CHECK(!reference.shown.empty() && paused.shown == reference.shown);
    CHECK(!reference.next.empty() && paused.next == reference.next);
    CHECK(reference.shown != reference.next);
    platform::SetInternalResolution(1U);
}

void TestTexUpscaleAlgorithm()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    constexpr std::uint32_t kRedStp = 0xFF0000FFU;
    constexpr std::uint32_t kBlueOpaque = 0x00FF0000U;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW * kH), 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(kW)) +
                                    static_cast<std::size_t>(x);
            src[idx] = (x >= y) ? kRedStp : 0U;
        }
    }
    const platform::TexWindowParams no_win{};
    const auto wu = static_cast<std::size_t>(kW);
    const auto hu = static_cast<std::size_t>(kH);
    std::vector<std::uint32_t> out2(wu * 2U * hu * 2U, 0U);
    platform::UpscaleTextureRgba(src, kW, kH, 2, no_win, out2);
    for (std::uint32_t px : out2)
    {
        CHECK(px == 0U || px == kRedStp);
    }

    std::vector<std::uint32_t> out4(wu * 4U * hu * 4U, 0U);
    platform::UpscaleTextureRgba(src, kW, kH, 4, no_win, out4);
    for (std::uint32_t px : out4)
    {
        CHECK(px == 0U || px == kRedStp);
    }
    // Check diagonal smoothing: at (3,3) center is red, left/bottom are transparent;
    // bottom-left sub-pixel of (3,3) at 4x is smoothed to transparent.
    const std::size_t bl_sub = (std::size_t{15U} * wu * 4U) + std::size_t{12U};
    CHECK(out4[bl_sub] == 0U);

    // Check texture window periodic wrap smooths a diagonal crossing the x=7 -> x=0 seam.
    std::vector<std::uint32_t> win_src(wu * hu, kBlueOpaque);
    win_src[wu - 1U] = kRedStp; // (7, 0)
    win_src[wu] = kRedStp; // (0, 1)
    win_src[(2U * wu) + 1U] = kRedStp; // (1, 2)
    win_src[((hu - 1U) * wu) + 6U] = kRedStp; // (6, 7)
    const platform::TexWindowParams wrapped{0x07U, 0x07U, 0U, 0U, 0, 0, true};
    std::vector<std::uint32_t> clamp_out(wu * 2U * hu * 2U, 0U);
    std::vector<std::uint32_t> win_out(wu * 2U * hu * 2U, 0U);
    platform::UpscaleTextureRgba(win_src, kW, kH, 2, no_win, clamp_out);
    platform::UpscaleTextureRgba(win_src, kW, kH, 2, wrapped, win_out);
    const std::size_t bl_at_origin = wu * 2U; // (x=0, y=1) in 2x
    CHECK(clamp_out[bl_at_origin] == kBlueOpaque);
    CHECK(win_out[bl_at_origin] != kBlueOpaque);
}

void EmitTexScaleDiagSprite(std::uint16_t clut)
{
    constexpr int kDispW = 128;
    constexpr int kDispH = 128;
    RECT fb{0, 0, kDispW, kDispH};
    ClearImage(&fb, 0, 0, 0);
    auto* dr = AllocPrim<DR_TPAGE>();
    setDrawTPage(dr, 0, 0, getTPage(0, 0, 320, 0));
    SubmitPrim(dr);
    auto* sp = AllocPrim<SPRT>();
    setSprt(sp);
    setShadeTex(sp, 1);
    sp->x0 = 16;
    sp->y0 = 16;
    sp->w = 32;
    sp->h = 32;
    sp->u0 = 0;
    sp->v0 = 0;
    sp->clut = clut;
    SubmitPrim(sp);
    DrawSync(0);
}

void UploadDiag4bppPageAndCluts(std::uint16_t& clut_a, std::uint16_t& clut_b)
{
    constexpr int kTexWordsW = 16;
    constexpr int kTexH = 64;
    std::vector<std::uint16_t> words(static_cast<std::size_t>(kTexWordsW * kTexH), 0U);
    for (int y = 0; y < kTexH; ++y)
    {
        for (int x = 0; x < kTexWordsW * 4; ++x)
        {
            const std::uint16_t idx = (x >= y) ? 1U : 2U;
            const std::size_t widx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTexWordsW)) +
                static_cast<std::size_t>(x >> 2);
            words[widx] |= static_cast<std::uint16_t>(idx << static_cast<unsigned>((x & 3) * 4));
        }
    }
    RECT tex_r{320, 0, kTexWordsW, kTexH};
    LoadImage(&tex_r, reinterpret_cast<std::uint32_t*>(words.data()));

    std::array<std::uint16_t, 16> pal_a{};
    pal_a[1] = Rgb5551(31U, 4U, 4U);
    pal_a[2] = Rgb5551(4U, 4U, 31U);
    RECT pal_a_r{0, 480, 16, 1};
    LoadImage(&pal_a_r, reinterpret_cast<std::uint32_t*>(pal_a.data()));

    std::array<std::uint16_t, 16> pal_b{};
    pal_b[1] = Rgb5551(4U, 31U, 4U);
    pal_b[2] = Rgb5551(31U, 31U, 4U);
    RECT pal_b_r{16, 480, 16, 1};
    LoadImage(&pal_b_r, reinterpret_cast<std::uint32_t*>(pal_b.data()));

    clut_a = getClut(0, 480);
    clut_b = getClut(16, 480);
}

struct ItemSource final : platform::ITextureSource
{
    [[nodiscard]] bool HasItemIcons() const noexcept override { return active; }

    bool SetModPacks(std::span<const std::filesystem::path> packs) override
    {
        active = !packs.empty();
        return true;
    }

    bool Resolve(int /*width*/, int /*height*/, const platform::TextureSourceInfo& info,
                 std::span<const std::uint32_t> /*original*/,
                 std::span<std::uint32_t> /*output*/) override
    {
        seen = info.item_key;
        return false;
    }

    bool active = true;
    std::uint16_t seen = 0;
};

void TestPausedItemIcon()
{
    constexpr std::uint16_t kItem = 0x0102;
    BeginCanvas(4U);
    platform::SetTextureScale(0);
    ShowBuffer(0);
    ShowBuffer(0);
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    auto* page = AllocPrim<DR_TPAGE>();
    setDrawTPage(page, 0, 0, getTPage(0, 0, 320, 0));
    SubmitPrim(page);
    auto* icon = AllocPrim<SPRT_8>();
    setSprt8(icon);
    icon->x0 = 16;
    icon->y0 = 16;
    icon->v0 = 248;
    icon->clut = clut;
    psx::SetPrimitiveOwner(nullptr, {.item_key = [](const void*) { return kItem; }});
    SubmitPrim(icon);
    psx::SetPrimitiveOwner(nullptr);

    // Enabling replacements while paused must retain identity after the game drops its tags.
    auto source = std::make_unique<ItemSource>();
    const auto* observer = source.get();
    platform::SetTextureSource(std::move(source));
    platform::SetTextureScale(4);
    platform::PresentPausedFrame();
    CHECK(observer->seen == kItem);

    platform::SetTextureModPacks({});
    platform::PresentPausedFrame();
    CHECK(observer->seen == 0);
    platform::SetTextureScale(0);
    platform::SetTextureSource(nullptr);
}

void TestTexScaleEviction(std::uint16_t clut_a, std::uint16_t clut_b)
{
    const std::uint64_t saved_budget = platform::GetTextureScaleCacheBudgetBytes();
    constexpr std::uint64_t kTinyBudget = 96ULL * 1024ULL;
    platform::SetTextureScaleCacheBudgetBytes(kTinyBudget);
    platform::SetTextureScale(4);
    EmitTexScaleDiagSprite(clut_a);
    EmitTexScaleDiagSprite(clut_b);
    const platform::VideoStats st = platform::GetVideoStats();
    CHECK(st.tex_scale_evictions >= 1U);
    CHECK(st.tex_scale_cache_bytes <= kTinyBudget);
    platform::SetTextureScale(0);
    platform::SetTextureScaleCacheBudgetBytes(saved_budget);
}

void CheckTextureScalers(std::uint16_t clut_a, const std::vector<std::uint8_t>& rgb_off,
                         const std::vector<std::uint8_t>& vram_off,
                         const std::vector<std::uint8_t>& gpu_off)
{
    int w_4x = 0;
    int h_4x = 0;
    std::vector<std::uint8_t> vram_4x;
    std::vector<std::uint8_t> gpu_4x;
    platform::SetTextureScaleAlgo(static_cast<int>(platform::TextureScaleAlgo::Mmpx));
    for (const int scale : {2, 4, 8, 16})
    {
        platform::SetTextureScale(scale);
        EmitTexScaleDiagSprite(clut_a);
        CHECK(CaptureFrameVec(w_4x, h_4x) != rgb_off);
        CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_4x, gpu_4x));
        CHECK(vram_4x == vram_off && gpu_4x == gpu_off);
    }
}

void TestTextureScalingCacheAndInvariance()
{
    BeginCanvas(4U);
    platform::SetTextureScale(0);
    const std::uint64_t bytes_off = platform::GetVideoStats().vram_used_bytes;
    CHECK(platform::GetVideoStats().tex_scale_cache_bytes == 0U);

    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);

    EmitTexScaleDiagSprite(clut_a);
    std::vector<std::uint8_t> vram_off;
    std::vector<std::uint8_t> gpu_off;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_off, gpu_off));
    int w_off = 0;
    int h_off = 0;
    const auto rgb_off = CaptureFrameVec(w_off, h_off);

    platform::SetTextureScale(4);
    EmitTexScaleDiagSprite(clut_a);
    const platform::VideoStats st1 = platform::GetVideoStats();
    CHECK(st1.tex_scale_cache_misses == 1U && st1.tex_scale_cache_bytes > 0U);
    CHECK(st1.vram_used_bytes > bytes_off);

    std::vector<std::uint8_t> vram_4x;
    std::vector<std::uint8_t> gpu_4x;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_4x, gpu_4x));
    CHECK(vram_4x == vram_off && gpu_4x == gpu_off);
    int w_4x = 0;
    int h_4x = 0;
    const auto rgb_4x = CaptureFrameVec(w_4x, h_4x);
    CHECK(w_4x == w_off && h_4x == h_off && rgb_4x != rgb_off);

    EmitTexScaleDiagSprite(clut_a);
    const platform::VideoStats st2 = platform::GetVideoStats();
    CHECK(st2.tex_scale_cache_misses == 1U && st2.tex_scale_cache_hits > st1.tex_scale_cache_hits);

    EmitTexScaleDiagSprite(clut_b);
    CHECK(platform::GetVideoStats().tex_scale_cache_misses == 2U);

    CheckTextureScalers(clut_a, rgb_off, vram_off, gpu_off);
    TestTexScaleEviction(clut_a, clut_b);
    CHECK(platform::GetVideoStats().tex_scale_cache_bytes == 0U);
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);
}

void TestShadowHashInvalidation()
{
    BeginCanvas(4U);
    platform::SetTextureScale(4);
    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    const auto capture = [](std::uint16_t clut)
    {
        EmitTexScaleDiagSprite(clut);
        int width = 0;
        int height = 0;
        return CaptureFrameVec(width, height);
    };
    const auto original = capture(clut_a);
    const auto alternate = capture(clut_b);
    CHECK(original != alternate);
    RECT colors{17, 480, 2, 1};
    MoveImage(&colors, 1, 480);
    CHECK(capture(clut_a) == alternate);

    // Partial writes discard the covering upload and force the shadow hash path.
    RECT stripe{322, 1, 2, 16};
    ClearImage(&stripe, 0, 0, 0);
    const auto striped = capture(clut_a);
    CHECK(striped != alternate);
    RECT patch{323, 2, 2, 8};
    ClearImage(&patch, 0, 0, 0);
    CHECK(capture(clut_a) != striped);
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    CHECK(capture(clut_a) == original);
    platform::SetTextureScale(0);
}

void TestGlowPalette()
{
    BeginCanvas(1U);
    EmitTile(0, 0, kCanvasSize, kCanvasSize, 192, 0, 0);
    DrawSync(0);
    const auto raw = ReadVRAM(0, 0, kCanvasSize, kCanvasSize);
    platform::SetDisplayEffect(static_cast<int>(platform::DisplayEffect::SelectiveGlow));
    const auto neutral = CapturePresentVec(320, 240);
    const auto bytes = platform::GetVideoStats().vram_used_bytes;
    platform::SetGlowColors({0x0000C0, -1, -1, -1});
    CHECK(CapturePresentVec(320, 240) == neutral);
    platform::SetGlowColors({0x0000C0, 0xC00000, -1, -1});
    const auto red = CapturePresentVec(320, 240);
    CHECK(!neutral.empty() && red.size() == neutral.size() && red != neutral);
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes);
    CHECK(ReadVRAM(0, 0, kCanvasSize, kCanvasSize) == raw);
    platform::SetGlowColors({-1, -1, -1, -1});
    CHECK(CapturePresentVec(320, 240) == neutral);
    platform::SetDisplayEffect(static_cast<int>(platform::DisplayEffect::None));
}

constexpr int kBrightmapPageX = 512;
constexpr int kBrightmapClutY = 480;
constexpr int kBrightmapSpritePos = 32;

void UploadBrightmapSprite()
{
    constexpr int kSpriteHeight = 8;
    constexpr int kWordWidth = 4;
    alignas(std::uint32_t) std::array<std::uint16_t, std::size_t{kWordWidth} * kSpriteHeight>
        words{};
    for (int y = 0; y < kSpriteHeight; ++y)
    {
        words[GridIdx(0, y, kWordWidth)] = 0x1111U;
        words[GridIdx(1, y, kWordWidth)] = 0x2222U;
        words[GridIdx(2, y, kWordWidth)] = 0x3333U;
    }
    constexpr std::uint16_t kRed = Rgb5551(24U, 0U, 0U);
    constexpr std::uint16_t kGreen = Rgb5551(0U, 24U, 0U);
    alignas(std::uint32_t) std::array<std::uint16_t, 16> palette{0U, kRed, kGreen, kRed | 0x8000U};
    RECT tex{kBrightmapPageX, 0, kWordWidth, kSpriteHeight};
    RECT clut{0, kBrightmapClutY, 16, 1};
    LoadImage(&tex, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);
}

std::vector<std::uint8_t> CaptureBrightmapSprite(std::uint8_t shade)
{
    EmitTile(kBrightmapSpritePos, kBrightmapSpritePos, 16, 8, 0U, 0U, 64U);
    auto* page = AllocPrim<DR_TPAGE>();
    setDrawTPage(page, 0, 0, GetTPage(0, 0, kBrightmapPageX, 0));
    SubmitPrim(page);
    auto* sprite = AllocPrim<SPRT>();
    SetSprt(sprite);
    SetSemiTrans(sprite, 1);
    sprite->r0 = sprite->g0 = sprite->b0 = shade;
    sprite->x0 = sprite->y0 = kBrightmapSpritePos;
    sprite->w = 16;
    sprite->h = 8;
    sprite->u0 = sprite->v0 = 0;
    sprite->clut = GetClut(0, kBrightmapClutY);
    SubmitPrim(sprite);
    DrawSync(0);
    int w = 0;
    int h = 0;
    return CaptureFrameVec(w, h);
}

void CheckBrightmapSprite(const std::vector<std::uint8_t>& base,
                          const std::vector<std::uint8_t>& lit)
{
    constexpr int kRenderScale = 4;
    constexpr int kWidth = kCanvasSize * kRenderScale;
    const auto sample = [](int stripe, std::size_t channel)
    {
        constexpr int kY = (kBrightmapSpritePos + 3) * kRenderScale;
        const int x = (kBrightmapSpritePos + 2 + (stripe * 4)) * kRenderScale;
        return (GridIdx(x, kY, kWidth) * 3U) + channel;
    };
    CHECK(lit.size() == base.size() && lit.size() > sample(3, 2));
    if (lit.size() != base.size() || lit.size() <= sample(3, 2))
    {
        return;
    }
    CHECK(base[sample(0, 0)] > 50U && lit[sample(0, 0)] >= 190U);
    CHECK(base[sample(1, 1)] > 50U && lit[sample(1, 1)] == base[sample(1, 1)]);
    CHECK(lit[sample(2, 0)] > base[sample(2, 0)] && lit[sample(2, 0)] < lit[sample(0, 0)]);
    CHECK(lit[sample(2, 2)] == base[sample(2, 2)] && lit[sample(2, 2)] > 0U);
    CHECK(lit[sample(3, 2)] == base[sample(3, 2)] && lit[sample(3, 0)] == 0U);
}

void TestTextureBrightmap()
{
    struct RenderCase
    {
        int scale;
        platform::TextureFilter filter;
        bool color24;
    };

    constexpr std::array<RenderCase, 3> kCases{{
        {4, platform::TextureFilter::Nearest, false},
        {2, platform::TextureFilter::SharpBilinear, true},
        {4, platform::TextureFilter::Bilinear, false},
    }};
    constexpr platform::GlowColors kNoKeys{-1, -1, -1, -1};
    constexpr platform::GlowColors kRedKey{0xC60000, -1, -1, -1};
    constexpr platform::GlowColors kShadedRedKey{0x630000, -1, -1, -1};
    constexpr int kGlow = static_cast<int>(platform::DisplayEffect::SelectiveGlow);
    BeginCanvas(4U);
    UploadBrightmapSprite();
    platform::SetDisplayEffect(kGlow);
    for (const auto& test : kCases)
    {
        platform::SetTextureScale(test.scale);
        platform::SetTextureFilter(static_cast<int>(test.filter));
        platform::SetColor24Bit(test.color24);
        platform::SetGlowColors(kNoKeys);
        const auto base = CaptureBrightmapSprite(64U);
        const auto vram = ReadVRAM(kBrightmapSpritePos, kBrightmapSpritePos, 16, 8);
        // The darker red appears after lighting and has no source texel with that color.
        platform::SetGlowColors(kShadedRedKey);
        CHECK(CaptureBrightmapSprite(64U) == base);
        platform::SetGlowColors(kRedKey);
        CheckBrightmapSprite(base, CaptureBrightmapSprite(64U));
        CHECK(ReadVRAM(kBrightmapSpritePos, kBrightmapSpritePos, 16, 8) == vram);
        platform::SetDisplayEffect(0);
        CHECK(CaptureBrightmapSprite(64U) == base);
        platform::SetDisplayEffect(kGlow);
    }
    const auto neutral = CaptureBrightmapSprite(128U);
    platform::SetGlowColors(kNoKeys);
    CHECK(CaptureBrightmapSprite(128U) == neutral);
    BeginCanvas(1U);
    UploadBrightmapSprite();
    const auto one_x = CaptureBrightmapSprite(64U);
    platform::SetGlowColors(kRedKey);
    CHECK(CaptureBrightmapSprite(64U) == one_x);
    platform::SetGlowColors(kNoKeys);
    platform::SetDisplayEffect(0);
    platform::SetTextureFilter(0);
    platform::SetTextureScale(0);
}

FieldEnvironment s_field_environment{};
const void* s_light_actor = nullptr;
const void* s_light_model = nullptr;

std::uint64_t LightActor(const void* packet, const std::int16_t** anchor)
{
    static constexpr std::array<std::int16_t, 2> kFeet{186, 114};
    if (packet == s_light_actor)
    {
        *anchor = kFeet.data();
        return 1U;
    }
    return packet == s_light_model ? 2U : 0U;
}

struct LightPrimitive
{
    void* packet = nullptr;
    std::uint16_t tpage = GetTPage(0, 1, 0, 0);
};

void DrawLightScene(bool emitter, int source_x = 100, int page = 0,
                    std::array<unsigned char, 3> actor_color = {240, 240, 240},
                    LightPrimitive effect = {})
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(page);
    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    const auto tile =
        [](OT_TYPE* layer, SDL_Rect rect, std::array<unsigned char, 3> color, bool semi)
    {
        auto* t = AllocPrim<TILE>();
        SetTile(t);
        SetSemiTrans(t, semi ? 1 : 0);
        setRGB0(t, color[0], color[1], color[2]);
        setXY0(t, static_cast<std::int16_t>(rect.x), static_cast<std::int16_t>(rect.y));
        setWH(t, static_cast<std::int16_t>(rect.w), static_cast<std::int16_t>(rect.h));
        AddPrim(layer, t);
        return &t->r0;
    };
    tile(layers.data(), {108, 108, 20, 12}, {32, 96, 128}, true);
    tile(&layers[1], {128, 0, 8, 240}, {0, 0, 0}, false);
    if (effect.packet)
    {
        AddPrim(&layers[1], effect.packet);
    }
    else
    {
        tile(&layers[1], {source_x, 100, 10, 10}, {192, 64, 0}, emitter);
    }
    s_light_actor = tile(&layers[1], {180, 90, 12, 24}, actor_color, false);
    s_light_model = tile(&layers[1], {230, 82, 30, 32}, {48, 96, 128}, false);
    tile(&layers[1], {0, 0, 320, 240}, {48, 96, 128}, false);
    auto* mode = AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, effect.tpage, nullptr);
    AddPrim(&layers[1], mode);
    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = s_field_environment;
            return static_cast<const OT_TYPE*>(root) - 1;
        });
    psx::SetPrimitiveOwner(&LightActor, {.raised = [](std::uint64_t name) { return name == 2U; }});
    DrawOTag(&layers[1]);
    psx::SetPrimitiveOwner(nullptr);
    s_light_actor = nullptr;
    s_light_model = nullptr;
    psx::SetOrderingTableWorldEnd(nullptr);
    DrawSync(0);
}

void TestRadianceCascades()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    DrawLightScene(true);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto original = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
    const auto bytes = platform::GetVideoStats().vram_used_bytes;
    for (int quality : {1, 2})
    {
        platform::SetSceneLighting(quality, 0);
        DrawLightScene(true);
        const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == original);
        CHECK(platform::GetVideoStats().vram_used_bytes > bytes);
        const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
        const auto blocked_pixel = GridIdx(137, 104, kSwapBufferWidth) * 3U;
        CHECK(lit.at(near_pixel) > base.at(near_pixel));
        CHECK(lit.at(near_pixel + 2U) == base.at(near_pixel + 2U));
        CHECK(lit.at(blocked_pixel) == base.at(blocked_pixel));
        for (int y = 108; y < 120; ++y)
        {
            const auto offset = GridIdx(108, y, kSwapBufferWidth) * 3U;
            CHECK(std::memcmp(lit.data() + offset, base.data() + offset, std::size_t{20} * 3U) ==
                  0);
        }
        DrawLightScene(false, 100, kSwapBufferHeight);
        const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        ShowBuffer(0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == lit);
        ShowBuffer(kSwapBufferHeight);
        platform::SetSceneLighting(0, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == unlit);
        CHECK(platform::GetVideoStats().vram_used_bytes == bytes);
    }
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestEffectLighting()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    // Include the neighbouring column so the two UV windows draw identical green pixels.
    alignas(std::uint32_t) std::array<std::uint16_t, std::size_t{9} * 32> words{};
    words.fill(0x1111U);
    alignas(std::uint32_t) std::array<std::uint16_t, 16> palette{0U, 0x83E0U};
    RECT tex{704 + 55, 256 + 48, 9, 32};
    RECT clut{80, 483, 16, 1};
    LoadImage(&tex, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);

    const auto green = [](std::uint8_t u, std::uint8_t shade, int blend)
    {
        auto* sprite = AllocPrim<SPRT>();
        SetSprt(sprite);
        SetSemiTrans(sprite, 1);
        SetShadeTex(sprite, 0);
        sprite->r0 = sprite->g0 = sprite->b0 = shade;
        sprite->x0 = sprite->y0 = 100;
        sprite->w = sprite->h = 32;
        sprite->u0 = u;
        sprite->v0 = 48;
        sprite->clut = GetClut(80, 483);
        DrawLightScene(false, 100, 0, {}, {sprite, GetTPage(0, blend, 704, 256)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(96, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    const auto base = green(224, 72, 1);
    for (int quality : {1, 2})
    {
        platform::SetSceneLighting(quality, 0);
        const auto plant = green(224, 72, 1);
        CHECK(plant > base);
        CHECK(green(224, 40, 1) < plant);
        CHECK(green(223, 72, 1) == base);
        // Unprofiled cells still emit at the ordinary additive threshold.
        CHECK(green(223, 128, 1) > base);
        CHECK(green(224, 128, 0) == base);
        CHECK(green(224, 128, 2) == base);
        const auto quarter = green(224, 128, 3);
        CHECK(quarter > base);
        CHECK(quarter < green(224, 128, 1));
    }
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void CheckSuppressedSpellLighting(const auto& sample, std::uint8_t base)
{
    // Non-luminous battle magic suppresses additive effect pages without blocking stage lights.
    s_field_environment.flags = SceneEnvFlagNoEffectLight;
    for (int page : {320, 832, 896})
    {
        CHECK(sample(SceneBattle, page, 255) == base);
        CHECK(sample(SceneOutdoorBattle, page, 255) == base);
    }
    CHECK(sample(SceneBattle, 640, 255) > base);
    s_field_environment = {};
}

void TestSpellLighting()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    const auto sample = [](SceneEnvironment region, int page_x, std::uint8_t green = 160)
    {
        s_field_environment.region = region;
        auto* star = AllocPrim<POLY_F4>();
        SetPolyF4(star);
        SetSemiTrans(star, 1);
        setRGB0(star, 80, green, 96);
        setXY4(star, 100, 100, 112, 100, 100, 112, 112, 112);
        DrawLightScene(false, 100, 0, {}, {star, GetTPage(0, 1, page_x, 256)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(96, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    const auto base = sample(SceneBattle, 320);
    platform::SetSceneLighting(2, 0);
    CHECK(sample(SceneBattle, 320) > base);
    CHECK(sample(SceneOutdoorBattle, 320) > base);
    CHECK(sample(SceneBattle, 384) == base);
    // Bright additive geometry is independent of the spell atlas and encounter.
    for (int page : {0, 384, 640, 960})
    {
        CHECK(sample(SceneBattle, page, 255) > base);
        CHECK(sample(SceneOutdoorBattle, page, 255) > base);
    }
    CheckSuppressedSpellLighting(sample, base);
    const auto beam = [](std::uint8_t edge)
    {
        auto* ribbon = AllocPrim<POLY_G4>();
        SetPolyG4(ribbon);
        SetSemiTrans(ribbon, 1);
        setRGB0(ribbon, 64, 64, 64);
        setRGB1(ribbon, edge, edge, edge);
        setRGB2(ribbon, 64, 64, 64);
        setRGB3(ribbon, edge, edge, edge);
        setXY4(ribbon, 100, 100, 112, 100, 100, 112, 112, 112);
        DrawLightScene(false, 100, 0, {}, {ribbon, GetTPage(0, 1, 960, 0)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(96, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    CHECK(beam(0) > base);
    CHECK(beam(64) == base);
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestSpriteLightResponse()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    const auto sample = [](int quality, unsigned char shade)
    {
        platform::SetSceneLighting(quality, 0);
        DrawLightScene(true, 169, 0, {shade, shade, shade});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at(GridIdx(180, 104, kSwapBufferWidth) * 3U);
    };
    const auto outline = sample(0, 8);
    const auto fabric = sample(0, 112);
    for (int quality : {1, 2})
    {
        CHECK(sample(quality, 8) <= outline + 1);
        CHECK(sample(quality, 112) > fabric);
    }
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestSoftShadows()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    DrawLightScene(false);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto bytes = platform::GetVideoStats().vram_used_bytes;
    for (int quality : {1, 2})
    {
        platform::SetSceneLighting(0, quality);
        DrawLightScene(false);
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
        const auto actor = GridIdx(186, 112, kSwapBufferWidth) * 3U;
        const auto model = GridIdx(240, 110, kSwapBufferWidth) * 3U;
        const auto ground = GridIdx(240, 115, kSwapBufferWidth) * 3U;
        CHECK(image.at(ground) < base.at(ground));
        CHECK(image.at(model) == base.at(model));
        CHECK(image.at(feet) < base.at(feet));
        CHECK(image.at(actor) == base.at(actor));
        platform::SetSceneLighting(0, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == base);
        CHECK(platform::GetVideoStats().vram_used_bytes == bytes);
    }
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestRestoredLighting()
{
    BeginCanvas(1U);
    platform::SetSceneLighting(2, 2);
    DrawLightScene(true);
    const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    std::vector<std::uint8_t> scene;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram, gpu));
    platform::HostVideo().CaptureScene(scene);
    CHECK(!scene.empty());
    DrawLightScene(true, 220);
    CHECK(platform::RestoreVRAMAndGPUSnapshot(vram, gpu));
    const auto plain = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(plain != lit);
    platform::HostVideo().RestoreScene(gpu);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == plain);
    platform::HostVideo().RestoreScene(scene);
    std::vector<std::uint8_t> restored;
    platform::HostVideo().CaptureScene(restored);
    CHECK(restored == scene);
    const auto loaded = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(std::ranges::equal(loaded, lit, [](int a, int b) { return std::abs(a - b) <= 1; }));
    CHECK(platform::RestoreVRAMAndGPUSnapshot(vram, gpu));
    platform::HostVideo().RestoreScene(restored);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == loaded);
    platform::SetSceneLighting(0, 0);
    platform::HostVideo().CaptureScene(scene);
    CHECK(scene.empty());
}

void TestPausedShadows()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetSceneLighting(0, 2);
    DrawLightScene(false, 100, kSwapBufferHeight);
    DrawLightScene(false);
    platform::SetInternalResolution(2U);
    platform::PresentPausedFrame();
    const auto resized = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    DrawLightScene(false);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == resized);
    platform::SetSceneLighting(0, 0);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) > resized.at(feet));
    platform::SetInternalResolution(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestLightControls()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    const auto render = [](int light, int shadows, platform::LightControls controls,
                           std::array<unsigned char, 3> actor_color = {240, 240, 240})
    {
        platform::SetSceneLighting(light, shadows, controls);
        DrawLightScene(true, 100, 0, actor_color);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto base = render(0, 0, {});
    const auto base_mid = render(0, 0, {}, {144, 144, 144});
    for (const auto& controls : {platform::LightControls{.ambient_occlusion = true},
                                 platform::LightControls{.rim_lighting = true},
                                 platform::LightControls{.light_shafts = true}})
    {
        const std::array<unsigned char, 3> color =
            controls.rim_lighting ? std::array<unsigned char, 3>{144, 144, 144}
                                  : std::array<unsigned char, 3>{240, 240, 240};
        const auto& ref = controls.rim_lighting ? base_mid : base;
        const auto image = render(0, 0, controls, color);
        CHECK(image != ref);
        const auto overlay = GridIdx(110, 110, kSwapBufferWidth) * 3U;
        CHECK(image.at(overlay) == ref.at(overlay));
    }
    const auto near = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(render(2, 0, {.light_intensity = 150}).at(near) >
          render(2, 0, {.light_intensity = 50}).at(near));
    CHECK(render(2, 0, {.light_reach = 150}) != render(2, 0, {.light_reach = 50}));
    CHECK(render(0, 2, {.shadow_strength = 150}).at(feet) <
          render(0, 2, {.shadow_strength = 50}).at(feet));
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestSceneLightLimits()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    const auto render = [](SceneEnvironment region, int quality, bool occlusion)
    {
        s_field_environment.region = region;
        platform::SetSceneLighting(quality, 0, {.ambient_occlusion = occlusion});
        DrawLightScene(true);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto base = render(SceneRoad, 0, false);
    const auto field = render(SceneRoad, 0, true);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(field.at(feet) < base.at(feet));
    // Upper body / head of 2D sprite (height ~18px above feet) must not cast dark halos onto
    // ground.
    const auto head_side = GridIdx(179, 96, kSwapBufferWidth) * 3U;
    CHECK(field.at(head_side) == base.at(head_side));
    for (const int x : {126, 181, 231})
    {
        // Ground by a black stripe, sprite and raised model.
        const auto offset = GridIdx(x, 104, kSwapBufferWidth) * 3U;
        CHECK(field.at(offset) == base.at(offset));
    }
    CHECK(render(SceneMap, 0, true) == render(SceneMap, 0, false));
    const auto near = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto lit = render(SceneRoad, 2, false);
    for (const auto region : {SceneBattle, SceneOutdoorBattle})
    {
        const auto battle = render(region, 2, false);
        CHECK(battle.at(near) > base.at(near));
        CHECK(battle.at(near) < lit.at(near));
    }
    s_field_environment = {};
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestLightDirection()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    const auto shade = [](int source_x)
    {
        platform::SetSceneLighting(2, 0);
        DrawLightScene(true, source_x);
        const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        platform::SetSceneLighting(2, 2);
        DrawLightScene(true, source_x);
        const auto cast = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        int difference = 0;
        for (int y = 115; y < 121; ++y)
        {
            for (int x = 172; x < 200; ++x)
            {
                const auto offset = GridIdx(x, y, kSwapBufferWidth) * 3U;
                difference += (x < 186 ? -1 : 1) * (lit.at(offset) - cast.at(offset));
            }
        }
        return difference;
    };
    CHECK(shade(162) > 0);
    CHECK(shade(200) < 0);
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

FieldEnvironment MakeFieldEnv(SceneEnvironment region, std::uint32_t frame, std::int16_t foot_x = 0,
                              std::int16_t foot_y = 0, int walking = 0, float cam_x = 0.0F,
                              float cam_y = 0.0F, float cam_yaw = 0.0F)
{
    return FieldEnvironment{
        .region = region,
        .frame = frame,
        .foot_x = foot_x,
        .foot_y = foot_y,
        .walking = walking,
        .cam_x = cam_x,
        .cam_y = cam_y,
        .cam_yaw = cam_yaw,
        .clock_tick = 0U,
        .flags = 0U,
        .area_id = 0U,
        .active_bmagic_id = 0U,
    };
}

void TestWorldAnchoredWeather()
{
    for (int weather_mode : {2, 3})
    {
        platform::SetFieldEffects({.weather = weather_mode});
        s_field_environment = MakeFieldEnv(SceneRoad, 64U, 0, 0, 0, 0.0F, 0.0F, 0.0F);
        DrawLightScene(false);
        const auto w0 = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        s_field_environment = MakeFieldEnv(SceneRoad, 64U, 0, 0, 0, 40.0F, 12.0F, 0.0F);
        DrawLightScene(false);
        const auto w_pan = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        s_field_environment = MakeFieldEnv(SceneRoad, 64U, 0, 0, 0, 0.0F, 0.0F, 0.5F);
        DrawLightScene(false);
        const auto w_yaw = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(w0 != w_pan);
        CHECK(w0 != w_yaw);
    }
}

void TestFieldEffects()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    DrawLightScene(false);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto check = [&](platform::FieldEffects effects, FieldEnvironment field, bool changed)
    {
        s_field_environment = field;
        platform::SetFieldEffects(effects);
        DrawLightScene(false);
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK((image != base) == changed);
        CHECK(image == CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight));
    };
    check({.ambient_particles = true}, MakeFieldEnv(SceneMine, 64U), true);
    check({.environment_light = true}, MakeFieldEnv(SceneWoods, 64U), true);
    check({.environment_light = true}, MakeFieldEnv(SceneMine, 64U), false);
    check({.water_effects = true}, MakeFieldEnv(SceneWater, 64U), true);
    check({.mist = true}, MakeFieldEnv(SceneRoad, 64U), true);
    check({.mist = true}, MakeFieldEnv(SceneMine, 64U), false);
    check({.weather = 2}, MakeFieldEnv(SceneMine, 64U), false);
    for (int mode : {1, 2, 3, 4})
    {
        check({.weather = mode}, MakeFieldEnv(SceneRoad, 64U), true);
        check({.color_grade = mode}, MakeFieldEnv(SceneRoad, 64U), true);
    }
    TestWorldAnchoredWeather();
    check({.scene_detail = true}, MakeFieldEnv(SceneMine, 64U), true);
    check({.water_effects = true}, MakeFieldEnv(SceneRoad, 64U), false);
    check({.footstep_particles = true}, MakeFieldEnv(SceneRoad, 22U, 160, 120, 1), true);
    check({.footstep_particles = true}, MakeFieldEnv(SceneRoad, 22U, 160, 120, 0), false);
    platform::SetFieldEffects({});
    s_field_environment = {};
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestSelectiveGlow()
{
    BeginCanvas(1U);
    platform::SetDisplayEffect(static_cast<int>(platform::DisplayEffect::None));
    UploadDiagonalEdgeFrame();
    const auto base = CapturePresentVec(640, 480);
    platform::SetDisplayEffect(static_cast<int>(platform::DisplayEffect::SelectiveGlow));
    const auto lit = CapturePresentVec(640, 480);
    CHECK(!base.empty() && base.size() == lit.size() && base != lit);
    for (std::size_t i = 0; i < std::min(base.size(), lit.size()); ++i)
    {
        CHECK(lit[i] >= base[i] && lit[i] - base[i] <= 34);
    }
    platform::SetDisplayEffect(static_cast<int>(platform::DisplayEffect::CoolShadows));
    const auto dark = CapturePresentVec(640, 480);
    CHECK(dark.size() == base.size() && dark != base && dark != lit);
    for (std::size_t i = 0; i < std::min(base.size(), dark.size()); ++i)
    {
        CHECK(dark[i] <= base[i]);
    }
    platform::SetDisplayEffect(static_cast<int>(platform::DisplayEffect::None));
    CHECK(CapturePresentVec(640, 480) == base);
}

void TestExtendedOutputAndPostMethods()
{
    BeginCanvas(1U);
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    UploadDiagonalEdgeFrame();

    constexpr int kOutW = 800;
    constexpr int kOutH = 600;
    const auto base = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_off = platform::GetVideoStats().vram_used_bytes;

    for (const platform::OutputFilter of :
         {platform::OutputFilter::PixelArtAA, platform::OutputFilter::Lanczos,
          platform::OutputFilter::Cas, platform::OutputFilter::Fsr1})
    {
        platform::SetOutputFilter(static_cast<int>(of));
        CHECK(CapturePresentVec(kOutW, kOutH) != base);
    }
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);

    for (const platform::PostFilter pf :
         {platform::PostFilter::Smaa, platform::PostFilter::CrtHeavy, platform::PostFilter::Ntsc,
          platform::PostFilter::Lcd, platform::PostFilter::SmaaCrt,
          platform::PostFilter::SmaaCrtHeavy})
    {
        platform::SetPostFilter(static_cast<int>(pf));
        const auto img = CapturePresentVec(kOutW, kOutH);
        CHECK(img != base);
        CHECK(platform::GetVideoStats().vram_used_bytes > bytes_off);
    }
    platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);

    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Deband));
    (void)CapturePresentVec(kOutW, kOutH);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);

    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void EmitDiagGouraudPoly()
{
    constexpr std::int16_t kP4 = 4;
    constexpr std::int16_t kP12 = 12;
    constexpr std::int16_t kP16 = 16;
    constexpr std::int16_t kP58 = 58;
    constexpr std::uint8_t kHi = 240U;
    constexpr std::uint8_t kLo = 40U;
    auto* p = AllocPrim<POLY_G3>();
    SetPolyG3(p);
    p->x0 = kP4;
    p->y0 = kP4;
    p->r0 = kHi;
    p->g0 = kLo;
    p->b0 = kLo;
    p->x1 = kP58;
    p->y1 = kP12;
    p->r1 = kLo;
    p->g1 = kHi;
    p->b1 = kLo;
    p->x2 = kP16;
    p->y2 = kP58;
    p->r2 = kLo;
    p->g2 = kLo;
    p->b2 = kHi;
    SubmitPrim(p);
    DrawSync(0);
}

void TestAaAndCanonicalVRAMInvariance()
{
    BeginCanvas(1U);
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
    platform::SetColor24Bit(false);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
    platform::SetTextureFilter(static_cast<int>(platform::TextureFilter::Nearest));
    platform::SetTextureScale(0);
    const std::uint64_t bytes_off = platform::GetVideoStats().vram_used_bytes;

    EmitDiagGouraudPoly();
    std::vector<std::uint8_t> vram_base;
    std::vector<std::uint8_t> gpu_base;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_base, gpu_base));

    for (const platform::AntiAliasMode aa :
         {platform::AntiAliasMode::Msaa2x, platform::AntiAliasMode::Msaa4x,
          platform::AntiAliasMode::Ssaa2x})
    {
        BeginCanvas(1U);
        platform::SetAntiAliasMode(static_cast<int>(aa));
        platform::SetColor24Bit(true);
        platform::SetDitherMode(static_cast<int>(platform::DitherMode::Deband));
        platform::SetTextureFilter(static_cast<int>(platform::TextureFilter::PixelArtAA));
        platform::SetTextureScaleAlgo(static_cast<int>(platform::TextureScaleAlgo::Mmpx));
        platform::SetTextureScale(2);
        EmitDiagGouraudPoly();
        std::vector<std::uint8_t> vram_cur;
        std::vector<std::uint8_t> gpu_cur;
        CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_cur, gpu_cur));
        CHECK(vram_cur == vram_base && gpu_cur == gpu_base);
    }

    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
    platform::SetColor24Bit(false);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
    platform::SetTextureFilter(static_cast<int>(platform::TextureFilter::Nearest));
    platform::SetTextureScale(0);
    platform::SetTextureScaleAlgo(0);
    CHECK(platform::GetVideoStats().vram_used_bytes == bytes_off);
}

void UploadBorderedSpriteAtlas()
{
    constexpr int kTexX = 512;
    constexpr int kTexY = 0;
    constexpr int kAtlasW = 24;
    constexpr int kAtlasH = 24;
    constexpr int kSpriteSpan = 16;
    constexpr int kInnerLo = 4;
    constexpr int kInnerHi = 12;
    constexpr std::uint16_t kBrightCyan = 0x7FE0U;
    constexpr std::uint16_t kWarmOrange = 0x021FU;
    std::vector<std::uint16_t> atlas(static_cast<std::size_t>(kAtlasW) * kAtlasH, kBrightCyan);
    for (int y = 0; y < kSpriteSpan; ++y)
    {
        for (int x = 0; x < kSpriteSpan; ++x)
        {
            const bool inside = x >= kInnerLo && x < kInnerHi && y >= kInnerLo && y < kInnerHi;
            atlas[GridIdx(x, y, kAtlasW)] = inside ? kWarmOrange : 0U;
        }
    }
    RECT rc{kTexX, kTexY, kAtlasW, kAtlasH};
    LoadImage(&rc, reinterpret_cast<std::uint32_t*>(atlas.data()));
    DrawSync(0);
}

void TestSpriteMsaaNoEdgeBoxArtifact()
{
    constexpr unsigned kScale4 = 4U;
    constexpr int kTexX = 512;
    constexpr int kQuadX = 32;
    constexpr int kQuadY = 32;
    constexpr int kSpan = 16;
    constexpr std::uint8_t kNeutral = 128U;
    constexpr int kCyanBThresh = 120;
    BeginCanvas(kScale4);
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Msaa4x));
    UploadBorderedSpriteAtlas();
    auto* q = AllocPrim<POLY_FT4>();
    SetPolyFT4(q);
    q->r0 = q->g0 = q->b0 = kNeutral;
    q->tpage = GetTPage(2, 0, kTexX, 0);
    q->x0 = q->x2 = kQuadX;
    q->x1 = q->x3 = kQuadX + kSpan;
    q->y0 = q->y1 = kQuadY;
    q->y2 = q->y3 = kQuadY + kSpan;
    q->u0 = q->u2 = 0;
    q->u1 = q->u3 = kSpan;
    q->v0 = q->v1 = 0;
    q->v2 = q->v3 = kSpan;
    SubmitPrim(q);
    DrawSync(0);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    int cyan_leaks = 0;
    const int s = static_cast<int>(kScale4);
    for (int y = (kQuadY - 1) * s; y <= (kQuadY + kSpan + 1) * s; ++y)
    {
        for (int x = (kQuadX - 1) * s; x <= (kQuadX + kSpan + 1) * s; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            if (rgb[off + 2U] > kCyanBThresh)
            {
                ++cyan_leaks;
            }
        }
    }
    CHECK(cyan_leaks == 0);
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
}

POLY_G4* MakeAdditiveQuad(std::uint8_t value, std::int16_t x0, std::int16_t y0, std::int16_t x1,
                          std::int16_t y1, std::int16_t x2, std::int16_t y2, std::int16_t x3,
                          std::int16_t y3)
{
    auto* q = AllocPrim<POLY_G4>();
    SetPolyG4(q);
    SetSemiTrans(q, 1);
    q->r0 = q->g0 = q->b0 = value;
    q->r1 = q->g1 = q->b1 = value;
    q->r2 = q->g2 = q->b2 = value;
    q->r3 = q->g3 = q->b3 = value;
    q->x0 = x0;
    q->y0 = y0;
    q->x1 = x1;
    q->y1 = y1;
    q->x2 = x2;
    q->y2 = y2;
    q->x3 = x3;
    q->y3 = y3;
    return q;
}

int CountOverbrightPixels(const std::vector<std::uint8_t>& rgb, int w, int x0, int y0, int x1,
                          int y1, std::uint8_t max_allowed)
{
    int overbright = 0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            overbright += static_cast<int>(rgb[off] > max_allowed || rgb[off + 1U] > max_allowed ||
                                           rgb[off + 2U] > max_allowed);
        }
    }
    return overbright;
}

void CheckMsaaAdditiveQuadSeam(platform::AntiAliasMode mode)
{
    constexpr unsigned kScale4 = 4U;
    constexpr std::uint8_t kBg = 64U;
    constexpr std::uint8_t kAdd = 80U;
    constexpr std::uint8_t kMaxAllowed = kBg + kAdd + 4U;
    BeginCanvas(kScale4);
    platform::SetColor24Bit(true);
    platform::SetAntiAliasMode(static_cast<int>(mode));

    auto* bg = AllocPrim<POLY_F4>();
    SetPolyF4(bg);
    bg->r0 = bg->g0 = bg->b0 = kBg;
    bg->x0 = 0;
    bg->y0 = 0;
    bg->x1 = kCanvasSize;
    bg->y1 = 0;
    bg->x2 = 0;
    bg->y2 = kCanvasSize;
    bg->x3 = kCanvasSize;
    bg->y3 = kCanvasSize;
    SubmitPrim(bg);

    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 0, GetTPage(0, 1, 0, 0), nullptr);
    SubmitPrim(dm);

    OT_TYPE ot = 0U;
    ClearOTagR(&ot, 1);
    AddPrim(&ot, MakeAdditiveQuad(kAdd, 60, 20, 100, 20, 40, 60, 80, 60));
    AddPrim(&ot, MakeAdditiveQuad(kAdd, 20, 20, 60, 20, 10, 60, 40, 60));
    DrawOTag(&ot);
    DrawSync(0);

    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    const int s = static_cast<int>(kScale4);
    CHECK(CountOverbrightPixels(rgb, w, 35 * s, 22 * s, 65 * s, 58 * s, kMaxAllowed) == 0);
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
    platform::SetColor24Bit(false);
}

void TestMsaaAdjacentAdditiveQuadsNoDoubleBlendSeam()
{
    CheckMsaaAdditiveQuadSeam(platform::AntiAliasMode::Msaa2x);
    CheckMsaaAdditiveQuadSeam(platform::AntiAliasMode::Msaa4x);
}

constexpr int kSpriteAtlasOffset = 5;
constexpr int kSpriteAtlasSpan = 12;
constexpr int kSpriteAtlasPage = 512;
constexpr int kSpriteAtlasPaletteY = 480;

void UploadSpriteAtlas(std::uint16_t outside, int span)
{
    constexpr int kAtlas = 24;
    constexpr int kTexelsPerWord = 4;
    constexpr int kWordWidth = kAtlas / kTexelsPerWord;
    const int atlas_end = kSpriteAtlasOffset + span;
    alignas(std::uint32_t) std::array<std::uint16_t, std::size_t{kWordWidth} * kAtlas> words{};
    for (int y = 0; y < kAtlas; ++y)
    {
        for (int x = 0; x < kAtlas; ++x)
        {
            const bool inside = x >= kSpriteAtlasOffset && x < atlas_end &&
                                y >= kSpriteAtlasOffset && y < atlas_end;
            const unsigned sprite_color = x > y ? 1U : 2U;
            const unsigned idx = inside ? sprite_color : outside;
            const int shift = (x % kTexelsPerWord) * kTexelsPerWord;
            words[GridIdx(x / kTexelsPerWord, y, kWordWidth)] |=
                static_cast<std::uint16_t>(idx << shift);
        }
    }
    alignas(std::uint32_t) std::array<std::uint16_t, 16> palette{0U, 0x02AEU, 0x4524U, 0x7FE0U,
                                                                 0x7C1FU};
    RECT atlas{kSpriteAtlasPage, 0, kWordWidth, kAtlas};
    RECT clut_area{0, kSpriteAtlasPaletteY, 16, 1};
    LoadImage(&atlas, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&clut_area, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);
}

std::vector<std::uint8_t> CaptureSpriteAtlas(std::uint16_t outside, int span = kSpriteAtlasSpan,
                                             int growth = 0)
{
    RECT frame{0, 0, kCanvasSize, 240};
    ClearImage(&frame, 0, 0, 0);
    UploadSpriteAtlas(outside, span);
    constexpr int kOffset = kSpriteAtlasOffset;
    const int size = span + growth;
    constexpr int kDraw = 32;
    constexpr int kSecond = 72;
    constexpr int kThird = 112;
    const auto page = getTPage(0, 0, kSpriteAtlasPage, 0);
    const auto clut = getClut(0, kSpriteAtlasPaletteY);
    auto* dr = AllocPrim<DR_TPAGE>();
    setDrawTPage(dr, 0, 0, page);
    SubmitPrim(dr);
    auto* sprite = AllocPrim<SPRT>();
    SetSprt(sprite);
    SetShadeTex(sprite, 1);
    sprite->x0 = kDraw;
    sprite->y0 = kDraw;
    sprite->w = static_cast<std::int16_t>(span);
    sprite->h = static_cast<std::int16_t>(span);
    sprite->u0 = kOffset;
    sprite->v0 = kOffset;
    sprite->clut = clut;
    SubmitPrim(sprite);

    // Camera depth changes the projected extent without changing the source cell.
    const auto bottom = static_cast<std::int16_t>(kDraw + size);
    const auto uv_end = static_cast<std::uint8_t>(kOffset + span);
    const auto cell = [&](std::int16_t x, std::uint8_t u0, std::uint8_t u1)
    {
        const auto right = static_cast<std::int16_t>(x + size);
        EmitFt4(x, kDraw, right, kDraw, x, bottom, right, bottom, u0, kOffset, u1, uv_end, page,
                clut);
    };
    cell(kSecond, kOffset, uv_end);
    cell(kThird, static_cast<std::uint8_t>(uv_end - 1), kOffset - 1);
    DrawSync(0);
    int w = 0;
    int h = 0;
    return CaptureFrameVec(w, h);
}

void TestSpriteAtlasIsolation()
{
    BeginCanvas(4U);
    platform::SetTextureScale(0);
    for (const int growth : {-1, 1, 4})
    {
        const auto scaled = CaptureSpriteAtlas(3U, 16, growth);
        CHECK(!scaled.empty() && CaptureSpriteAtlas(4U, 16, growth) == scaled);
    }
    for (const int scale : {2, 4})
    {
        platform::SetTextureScale(scale);
        platform::SetTextureScaleAlgo(static_cast<int>(platform::TextureScaleAlgo::Mmpx));
        const auto sprite = CaptureSpriteAtlas(3U);
        CHECK(!sprite.empty() && CaptureSpriteAtlas(4U) == sprite);
        for (const int growth : {-1, 1})
        {
            const auto scaled = CaptureSpriteAtlas(3U, 16, growth);
            CHECK(!scaled.empty() && CaptureSpriteAtlas(4U, 16, growth) == scaled);
        }
    }
    platform::SetTextureScale(0);
    platform::SetTextureScaleAlgo(0);
}

void TestTexUpscaleTransparentAndEdgeRules()
{
    constexpr int kSize = 6;
    constexpr std::size_t kOut2Pixels = static_cast<std::size_t>(kSize) * 2U * kSize * 2U;
    constexpr std::uint32_t kBrown = 0x00284068U;
    constexpr std::uint32_t kCyan = 0x00E0E020U;
    const platform::TexWindowParams no_twin{};

    std::vector<std::uint32_t> src(static_cast<std::size_t>(kSize) * kSize, 0U);
    src[GridIdx(3, 2, kSize)] = kBrown;
    src[GridIdx(2, 3, kSize)] = kCyan;
    src[GridIdx(3, 3, kSize)] = kBrown;
    std::vector<std::uint32_t> dst(kOut2Pixels, 0U);
    platform::UpscaleTextureRgba(src, kSize, kSize, 2, no_twin, dst,
                                 platform::TextureScaleAlgo::Mmpx);
    CHECK(dst[GridIdx(5, 5, kSize * 2)] == 0U);
}

void TestForcedDitherSkipsRects()
{
    constexpr std::uint8_t kMidColor = 132U;
    constexpr int kRectX = 40;
    constexpr int kRectY = 40;
    constexpr int kRectSize = 16;
    BeginCanvas(1U);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::On));
    auto* tile = AllocPrim<TILE>();
    SetTile(tile);
    tile->r0 = tile->g0 = tile->b0 = kMidColor;
    tile->x0 = kRectX;
    tile->y0 = kRectY;
    tile->w = kRectSize;
    tile->h = kRectSize;
    SubmitPrim(tile);
    DrawSync(0);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    const std::size_t base_off =
        (static_cast<std::size_t>(kRectY) * static_cast<std::size_t>(w) + kRectX) * 3U;
    bool uniform_rect = true;
    for (int y = kRectY; y < kRectY + kRectSize; ++y)
    {
        for (int x = kRectX; x < kRectX + kRectSize; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            if (rgb[off] != rgb[base_off] || rgb[off + 1U] != rgb[base_off + 1U] ||
                rgb[off + 2U] != rgb[base_off + 2U])
            {
                uniform_rect = false;
            }
        }
    }
    CHECK(uniform_rect);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
}

void TestWidescreenDitherPhaseMatches4x3()
{
    constexpr int kWideExtraCols = 54;
    constexpr int kDispW = 320;
    constexpr int kDispH = 240;
    auto setup_scene = []()
    {
        BeginCanvas(2U);
        DRAWENV draw{};
        SetDefDrawEnv(&draw, 0, 0, kDispW, kDispH);
        draw.dtd = 1U;
        draw.isbg = 1U;
        PutDrawEnv(&draw);
        DISPENV disp{};
        SetDefDispEnv(&disp, 0, 0, kDispW, kDispH);
        PutDispEnv(&disp);
        platform::SetDitherMode(static_cast<int>(platform::DitherMode::On));
        EmitDiagGouraudPoly();
    };
    platform::SetWidescreenExtraCols(0);
    setup_scene();
    int w43 = 0;
    int h43 = 0;
    const auto img43 = CaptureFrameVec(w43, h43);
    platform::SetWidescreenExtraCols(kWideExtraCols);
    setup_scene();
    int w169 = 0;
    int h169 = 0;
    const auto img169 = CaptureFrameVec(w169, h169);
    const int x_pad = (w169 - w43) / 2;
    bool center_match = (h169 == h43) && (x_pad > 0);
    for (int y = 0; y < h43 && center_match; ++y)
    {
        const std::size_t row43 = static_cast<std::size_t>(y) * static_cast<std::size_t>(w43) * 3U;
        const std::size_t row169 = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w169) +
                                    static_cast<std::size_t>(x_pad)) *
                                   3U;
        center_match = std::memcmp(img43.data() + row43, img169.data() + row169,
                                   static_cast<std::size_t>(w43) * 3U) == 0;
    }
    CHECK(center_match);
    platform::SetWidescreenExtraCols(0);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
}

double MeasureGreenLocalDiffSum(const std::vector<unsigned char>& rgb, int w, int x0, int y0,
                                int x1, int y1) noexcept
{
    double sum = 0.0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            const std::size_t c = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                   static_cast<std::size_t>(x)) *
                                  3U;
            const std::size_t r = c + 3U;
            const std::size_t d = c + (static_cast<std::size_t>(w) * 3U);
            const double dx = static_cast<double>(rgb[c + 1U]) - static_cast<double>(rgb[r + 1U]);
            const double dy = static_cast<double>(rgb[c + 1U]) - static_cast<double>(rgb[d + 1U]);
            sum += (dx * dx) + (dy * dy);
        }
    }
    return sum;
}

void TestDebandReducesDitherVariance()
{
    constexpr int kOutW = 256;
    constexpr int kOutH = 256;
    constexpr int kRoiLo = 32;
    constexpr int kRoiHi = 192;
    constexpr std::uint8_t kLoG = 120U;
    constexpr std::uint8_t kHiG = 128U;
    BeginCanvas(1U, true);
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    platform::SetPostFilter(static_cast<int>(platform::PostFilter::None));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
    auto* g = AllocPrim<POLY_G4>();
    SetPolyG4(g);
    g->x0 = g->x2 = 0;
    g->x1 = g->x3 = kCanvasSize;
    g->y0 = g->y1 = 0;
    g->y2 = g->y3 = kCanvasSize;
    g->r0 = g->r1 = g->r2 = g->r3 = 0U;
    g->b0 = g->b1 = g->b2 = g->b3 = 0U;
    g->g0 = g->g2 = kLoG;
    g->g1 = g->g3 = kHiG;
    SubmitPrim(g);
    DrawSync(0);

    const auto img_auto = CapturePresentVec(kOutW, kOutH);
    const double var_auto =
        MeasureGreenLocalDiffSum(img_auto, kOutW, kRoiLo, kRoiLo, kRoiHi, kRoiHi);
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Deband));
    const auto img_deband = CapturePresentVec(kOutW, kOutH);
    const double var_deband =
        MeasureGreenLocalDiffSum(img_deband, kOutW, kRoiLo, kRoiLo, kRoiHi, kRoiHi);
    CHECK(var_auto > 0.0 && var_deband * 2.0 < var_auto);
}

void TestScaledDeband(platform::AntiAliasMode aa)
{
    constexpr int kScale = 4;
    constexpr int kWidth = kCanvasSize * kScale;
    BeginCanvas(kScale);
    platform::SetAntiAliasMode(static_cast<int>(aa));
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Deband));
    EmitTile(0, 0, 16, 16, 0U, 120U, 0U);
    EmitTile(8, 0, 1, 16, 0U, 128U, 0U);
    EmitTile(16, 0, 16, 16, 0U, 248U, 0U);
    const auto rgb = CapturePresentVec(kWidth, 240 * kScale);
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
    platform::SetInternalResolution(1U);
    if (rgb.empty())
    {
        return;
    }
    // A hard edge aligned to a pixel boundary must remain sharp after SSAA.
    CHECK(rgb[(GridIdx(16 * kScale, 8 * kScale, kWidth) * 3U) + 1U] == 255U);
    // Every subpixel of the stripe should sample both neighbouring logical pixels.
    for (int x = 8 * kScale; x < 9 * kScale; ++x)
    {
        const auto green = rgb[(GridIdx(x, 8 * kScale, kWidth) * 3U) + 1U];
        CHECK(green > 123U && green < 132U);
    }
}

void TestTexturedGouraudPrecision()
{
    BeginCanvas(1U);
    platform::SetColor24Bit(true);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31U, 31U, 31U)));
    auto* p = AllocPrim<POLY_GT4>();
    SetPolyGT4(p);
    SetQuadBox(p, 0);
    SetQuadUv(p, GetTPage(2, 0, kTexPageX, kTexPageY));
    p->r0 = p->r2 = 32U;
    p->r1 = p->r3 = 40U;
    SubmitPrim(p);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    CHECK(w == kCanvasSize && h == 240);
    if (!rgb.empty())
    {
        for (int x = 1; x < 16; ++x)
        {
            const auto offset = GridIdx(x, 8, w) * 3U;
            CHECK(rgb[offset] > rgb[offset - 3U]);
        }
    }
    platform::SetColor24Bit(false);
}

void TestMmpxScratchMatchesOwned()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    constexpr int kScale4 = 4;
    constexpr std::size_t kScale4U = 4U;
    constexpr std::size_t kScale2U = 2U;
    constexpr std::uint32_t kRedStp = 0xFF0000FFU;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW * kH), 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if (x >= y)
            {
                src[(static_cast<std::size_t>(y) * static_cast<std::size_t>(kW)) +
                    static_cast<std::size_t>(x)] = kRedStp;
            }
        }
    }
    const platform::TexWindowParams no_win{};
    const auto wu = static_cast<std::size_t>(kW);
    const auto hu = static_cast<std::size_t>(kH);
    std::vector<std::uint32_t> mmpx_owned(wu * kScale4U * hu * kScale4U, 0U);
    std::vector<std::uint32_t> mmpx_scratch_out(wu * kScale4U * hu * kScale4U, 0U);
    std::vector<std::uint32_t> mmpx_scratch(wu * kScale2U * hu * kScale2U, 0U);
    platform::UpscaleTextureRgba(src, kW, kH, kScale4, no_win, mmpx_owned,
                                 platform::TextureScaleAlgo::Mmpx);
    platform::UpscaleTextureRgba(src, kW, kH, kScale4, no_win, mmpx_scratch_out,
                                 platform::TextureScaleAlgo::Mmpx, mmpx_scratch);
    CHECK(mmpx_owned == mmpx_scratch_out);

    // Exercise the parallel row-band path (>= 128x128 input).
    constexpr int kLargeDim = 128;
    constexpr auto kLargeW = static_cast<std::size_t>(kLargeDim);
    std::vector<std::uint32_t> large_src(kLargeW * kLargeW, kRedStp);
    std::vector<std::uint32_t> large_dst(kLargeW * kScale2U * kLargeW * kScale2U, 0U);
    platform::UpscaleTextureRgba(large_src, kLargeDim, kLargeDim, 2, no_win, large_dst,
                                 platform::TextureScaleAlgo::Mmpx);
    CHECK(large_dst.front() == kRedStp);
    CHECK(large_dst[large_dst.size() / 2U] == kRedStp);
    CHECK(large_dst.back() == kRedStp);
}

void TestFaithfulMatchesOff()
{
    constexpr int kOutW = 256;
    constexpr int kOutH = 256;
    platform::SetDitherMode(static_cast<int>(platform::DitherMode::Auto));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    const auto img_off = CapturePresentVec(kOutW, kOutH);
    platform::SetInternalResolution(1U);
    platform::SetAntiAliasMode(0);
    platform::SetTextureScale(0);
    platform::SetTextureScaleAlgo(0);
    platform::SetTextureFilter(0);
    platform::SetOutputFilter(0);
    platform::SetPostFilter(0);
    platform::SetDitherMode(0);
    platform::SetColor24Bit(false);
    platform::SetChromaSmoothing(false);
    platform::SetPresentLinearFilter(false);
    platform::SetWidescreenExtraCols(0);
    CHECK(CapturePresentVec(kOutW, kOutH) == img_off);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void DrawScrollingPage(int page, int start, bool scrolling, int spacing = 24, int slope = 0,
                       bool backing = false)
{
    constexpr int kPageHeight = 240;
    platform::QueueFieldMotion(VSyncCount(), scrolling);
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    DISPENV display{};
    SetDefDispEnv(&display, 0, kPageHeight - page, 320, kPageHeight);
    PutDispEnv(&display);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, 320, kPageHeight);
    draw.dtd = 0;
    draw.isbg = 1;
    PutDrawEnv(&draw);

    const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (int i = 0; i < 12; ++i)
    {
        const auto x = static_cast<std::int16_t>(start + (i * spacing));
        const auto end = static_cast<std::int16_t>(x + 4);
        if (backing)
        {
            auto* p = AllocPrim<POLY_F4>();
            SetPolyF4(p);
            p->g0 = 255U;
            p->x0 = p->x2 = x;
            p->x1 = p->x3 = end;
            p->y0 = 10;
            p->y1 = static_cast<std::int16_t>(10 + slope);
            p->y2 = 14;
            p->y3 = static_cast<std::int16_t>(14 + slope);
            SubmitPrim(p);
        }
        EmitFt4(x, 10, end, static_cast<std::int16_t>(10 + slope), x, 14, end,
                static_cast<std::int16_t>(14 + slope), 0, 0, 4, 4, tpage);
    }
}

void TestFieldMotion()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    CHECK(!platform::MotionInterpolationEnabled());
    platform::SetMotionInterpolation(true);
    // Green backing quads stay hidden when they scroll with the red wall tiles.
    DrawScrollingPage(0, 10, false, 24, 0, true);
    DrawScrollingPage(240, 18, true, 24, 0, true);
    const auto pages = ReadVRAM(0, 0, 320, 480);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto endpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK(w == 320 && h == 240);
    if (!endpoint.empty() && !midpoint.empty() && w == 320 && h == 240)
    {
        for (int x = 10; x < 22; ++x)
        {
            const auto idx = GridIdx(x, 12, w) * 3U;
            CHECK(endpoint[idx] == (x < 14 ? 255U : 0U));
            CHECK(midpoint[idx] == (x >= 14 && x < 18 ? 255U : 0U));
            CHECK(midpoint[idx + 1U] == 0U);
        }
    }
    CHECK(ReadVRAM(0, 0, 320, 480) == pages);
    platform::SetMotionInterpolation(false);
    CHECK(CaptureFrameVec(w, h) == endpoint);
}

void DrawDiagonalFieldPage(int page, std::int16_t offset)
{
    DrawScrollingPage(page, 10 + offset, page != 0);
    const auto start = static_cast<std::int16_t>(40 + offset);
    const auto edge = static_cast<std::int16_t>(start + 16);
    const auto end = static_cast<std::int16_t>(edge + 16);
    const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    EmitFt4(start, start, edge, start, start, edge, edge, edge, 0, 0, 16, 16, tpage);

    // Two triangles share the red tile's right and lower edges.
    auto* right = AllocPrim<POLY_F3>();
    SetPolyF3(right);
    right->g0 = 255U;
    right->x0 = right->x2 = edge;
    right->x1 = end;
    right->y0 = right->y1 = start;
    right->y2 = edge;
    SubmitPrim(right);

    auto* below = AllocPrim<POLY_FT3>();
    SetPolyFT3(below);
    SetShadeTex(below, 1);
    below->tpage = tpage;
    below->x0 = below->x2 = start;
    below->x1 = edge;
    below->y0 = below->y1 = edge;
    below->y2 = end;
    below->u1 = below->v2 = 16;
    SubmitPrim(below);

    // The one-pixel wall seam closes at the endpoint but is still visible
    // halfway through the move. Only the green edge texels belong in it.
    const auto wall = static_cast<std::int16_t>(100 + offset);
    const auto tip = static_cast<std::int16_t>(wall - (page == 0 ? 1 : 0));
    EmitFt4(wall, start, wall, start, wall, edge, tip, end, 32, 0, 47, 16, tpage);
}

void TestDiagonalFieldMotion()
{
    for (const unsigned scale : {1U, 4U})
    {
        BeginCanvas(scale);
        std::vector<std::uint16_t> texture(static_cast<std::size_t>(kTexPageSize) * kTexPageSize,
                                           Rgb5551(31, 0, 0));
        for (int y = 0; y < kTexPageSize; ++y)
        {
            texture[GridIdx(32, y, kTexPageSize)] = Rgb5551(0, 31, 0);
        }
        UploadTexPage16(texture);
        platform::SetMotionInterpolation(true);
        DrawDiagonalFieldPage(0, 0);
        DrawDiagonalFieldPage(240, 7);
        ConsumeOneVBlank();
        int w = 0;
        int h = 0;
        const auto endpoint = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        const auto midpoint = CaptureFrameVec(w, h);
        CHECK(w == 320 * static_cast<int>(scale) && h == 240 * static_cast<int>(scale));
        if (!midpoint.empty() && w > 0 && h > 0)
        {
            const auto pixel = [&](int x, int y)
            { return GridIdx(x * (w / 320), y * (h / 240), w) * 3U; };
            // The common edge is at 59.5, rounded toward the origin at 1x.
            const int edge = scale == 1U ? 59 : 60;
            CHECK(midpoint[pixel(edge - 1, 50)] == 255U);
            CHECK(midpoint[pixel(edge, 50) + 1U] == 255U);
            CHECK(midpoint[pixel(50, edge)] == 255U);
        }
        if (scale == 4U)
        {
            CheckCapturedNoRedAndHasColor(103, 44, 3, 32, 4, false);
        }
        platform::SetMotionInterpolation(false);
        CHECK(CaptureFrameVec(w, h) == endpoint);
    }
    platform::SetInternalResolution(1U);
}

void TestRepeatedTerrainMotion()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::SetMotionInterpolation(true);
    // Each tile scrolls four pixels. Its identical neighbor is ten pixels away.
    DrawScrollingPage(0, 10, false, 14, 2);
    DrawScrollingPage(240, 14, true, 14, 2);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto endpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK(w == 320 && h == 240);
    if (!endpoint.empty() && !midpoint.empty() && w == 320 && h == 240)
    {
        for (int x = 10; x < 16; ++x)
        {
            const auto idx = GridIdx(x, 12, w) * 3U;
            CHECK(endpoint[idx] == (x < 14 ? 255U : 0U));
            CHECK(midpoint[idx] == (x >= 12 ? 255U : 0U));
        }
    }
    platform::SetMotionInterpolation(false);
}

std::uint64_t s_first_surface_name = 0;
std::uint64_t s_next_surface_name = 0;

std::uint64_t NameSurfacesInDrawOrder([[maybe_unused]] const void* packet,
                                      [[maybe_unused]] const std::int16_t** anchor)
{
    return s_next_surface_name++;
}

void DrawNamedPage(int page, int start, bool scrolling, int spacing, int slope = 2)
{
    s_next_surface_name = s_first_surface_name;
    DrawScrollingPage(page, start, scrolling, spacing, slope);
}

void TestNamedTerrainMotion()
{
    constexpr int kStart = 10;
    constexpr int kScroll = 6;
    constexpr int kSpacing = 2 * kScroll;
    constexpr int kTileWidth = 4;
    constexpr std::uint64_t kReusedSlots = 100U;
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::SetMotionInterpolation(true);
    psx::SetPrimitiveOwner(&NameSurfacesInDrawOrder);
    s_first_surface_name = 1U;
    DrawNamedPage(0, kStart, false, kSpacing);
    DrawNamedPage(240, kStart + kScroll, true, kSpacing);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto endpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK(w == 320 && h == 240);
    if (!endpoint.empty() && !midpoint.empty() && w == 320 && h == 240)
    {
        const int half = kStart + (kScroll / 2);
        for (int x = kStart; x < kStart + kSpacing; ++x)
        {
            const auto idx = GridIdx(x, 12, w) * 3U;
            CHECK(endpoint[idx] == (x < kStart + kTileWidth ? 255U : 0U));
            CHECK(midpoint[idx] == (x >= half && x < half + kTileWidth ? 255U : 0U));
        }
    }
    DrawNamedPage(0, kStart, false, kSpacing);
    s_first_surface_name += kReusedSlots;
    DrawNamedPage(240, kStart + kScroll, true, kSpacing);
    ConsumeOneVBlank();
    const auto renamed = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    CHECK(CaptureFrameVec(w, h) == renamed);
    psx::SetPrimitiveOwner(nullptr);
    platform::SetMotionInterpolation(false);
}

void TestTurningSurfaceMotion()
{
    constexpr int kStart = 10;
    constexpr int kSpacing = 24;
    constexpr int kTurn = 8;
    constexpr int kProbeX = kStart + 3;
    constexpr int kProbeY = 15;
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::SetMotionInterpolation(true);
    psx::SetPrimitiveOwner(&NameSurfacesInDrawOrder);
    s_first_surface_name = 1U;
    DrawNamedPage(0, kStart, false, kSpacing, 0);
    DrawNamedPage(240, kStart, true, kSpacing, kTurn);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto origin = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto endpoint = CaptureFrameVec(w, h);
    CHECK(w == 320 && h == 240);
    if (!origin.empty() && !midpoint.empty() && !endpoint.empty() && w == 320 && h == 240)
    {
        const auto idx = GridIdx(kProbeX, kProbeY, w) * 3U;
        CHECK(origin[idx] == 0U);
        CHECK(midpoint[idx] == 255U);
        CHECK(endpoint[idx] == 0U);
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::SetMotionInterpolation(false);
}

std::array<std::int16_t, 2> s_sprite_anchor{};

std::uint64_t AnchorEveryPrimitive([[maybe_unused]] const void* packet, const std::int16_t** anchor)
{
    constexpr std::uint64_t kSprite = 1U;
    *anchor = s_sprite_anchor.data();
    return kSprite;
}

void DrawAnchoredPage(int page, int start, int spacing)
{
    s_sprite_anchor = {static_cast<std::int16_t>(start), 0};
    DrawScrollingPage(page, start, true, spacing);
}

void CheckAnchoredSpriteMotion(int scale)
{
    constexpr int kStart = 10;
    constexpr int kStep = 6;
    constexpr int kSpacing = 2 * kStep;
    constexpr int kTileWidth = 4;
    BeginCanvas(static_cast<unsigned>(scale));
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::SetMotionInterpolation(true);
    psx::SetPrimitiveOwner(&AnchorEveryPrimitive);
    DrawAnchoredPage(0, kStart, kSpacing);
    DrawAnchoredPage(240, kStart + kStep, kSpacing);
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK(w == 320 * scale && h == 240 * scale);
    if (!midpoint.empty() && w == 320 * scale && h == 240 * scale)
    {
        const int half = kStart + (kStep / 2);
        for (int x = kStart * scale; x < (kStart + kSpacing) * scale; ++x)
        {
            const auto idx = GridIdx(x, 12 * scale, w) * 3U;
            CHECK(midpoint[idx] ==
                  (x >= half * scale && x < (half + kTileWidth) * scale ? 255U : 0U));
        }
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::SetMotionInterpolation(false);
}

void TestAnchoredSpriteMotion()
{
    for (int scale : {1, 2, 3, 4})
    {
        CheckAnchoredSpriteMotion(scale);
    }
}

void TestFieldMotionFallbacks()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::SetMotionInterpolation(true);
    int w = 0;
    int h = 0;
    const auto check_repeat = [&]
    {
        ConsumeOneVBlank();
        const auto start = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        CHECK(CaptureFrameVec(w, h) == start);
    };
    DrawScrollingPage(0, 10, false);
    DrawScrollingPage(240, 18, false); // Camera discontinuity.
    check_repeat();
    DrawScrollingPage(0, 10, false, 18);
    DrawScrollingPage(240, 18, true, 18); // Multiple plausible copies of the same tile.
    check_repeat();
    DrawScrollingPage(0, 10, false, 14, 2);
    DrawScrollingPage(240, 17, true, 14, 2); // Equidistant terrain tiles.
    check_repeat();
    DrawScrollingPage(0, 10, false, 14);
    DrawScrollingPage(240, 14, true, 14); // Repeated axis-aligned sprites.
    check_repeat();
    platform::SetMotionInterpolation(false);
}

class CCpuOnlyUpscalerAdapter final : public platform::ITextureUpscaler
{
public:
    explicit CCpuOnlyUpscalerAdapter(const platform::ITextureUpscaler* inner) noexcept
        : m_inner(inner)
    {
    }

    [[nodiscard]] const char* Name() const noexcept override
    {
        return m_inner != nullptr ? m_inner->Name() : "none";
    }

    [[nodiscard]] std::size_t ScratchPixels(int width, int height,
                                            int scale) const noexcept override
    {
        return m_inner != nullptr ? m_inner->ScratchPixels(width, height, scale) : 0U;
    }

    void Upscale(const platform::TextureUpscaleRequest& req) const noexcept override
    {
        if (m_inner != nullptr)
        {
            m_inner->Upscale(req);
        }
    }

private:
    const platform::ITextureUpscaler* m_inner = nullptr;
};

void TestGPUComputeUpscalersMatchCPU()
{
    BeginCanvas(4U);
    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    for (const auto algo : {platform::TextureScaleAlgo::Mmpx})
    {
        const platform::ITextureUpscaler* default_impl = platform::FindTextureUpscaler(algo);
        CHECK(default_impl != nullptr &&
              default_impl->ComputeKind() != platform::UpscalerComputeKind::None);
        const CCpuOnlyUpscalerAdapter cpu_only(default_impl);
        platform::SetTextureScaleAlgo(static_cast<int>(algo));
        for (const int scale : {2, 4, 8, 16})
        {
            platform::SetTextureScale(0);
            platform::SetTextureScale(scale);
            EmitTexScaleDiagSprite(clut_a);
            int wg = 0;
            int hg = 0;
            const auto gpu_rgb = CaptureFrameVec(wg, hg);

            platform::RegisterTextureUpscalerImpl(algo, &cpu_only);
            platform::SetTextureScale(0);
            platform::SetTextureScale(scale);
            EmitTexScaleDiagSprite(clut_a);
            int wc = 0;
            int hc = 0;
            const auto cpu_rgb = CaptureFrameVec(wc, hc);

            platform::RegisterTextureUpscalerImpl(algo, nullptr);
            CHECK(!gpu_rgb.empty() && wg == wc && hg == hc && gpu_rgb == cpu_rgb);
        }
    }
    platform::SetTextureScale(0);
    platform::SetTextureScaleAlgo(0);
}

void TestGPUBusyCounters()
{
    namespace detail = platform::gfx::detail;
    constexpr std::string_view kInfo = "pos:\t0\ndrm-driver:\tamdgpu\ndrm-client-id:\t7\n"
                                       "drm-pdev:\t0000:79:00.0\ndrm-engine-gfx:\t250 ns\n";
    const auto client = detail::ParseDrmFdinfo(kInfo, "amdgpu");
    CHECK(client && client->device == "0000:79:00.0" && client->client == 7U &&
          client->busy_ns == 250U);
    CHECK(!detail::ParseDrmFdinfo(kInfo, "i915"));
    CHECK(!detail::ParseDrmFdinfo("drm-driver:\tamdgpu\ndrm-engine-gfx:\t1 ns\n", "amdgpu"));
    CHECK(!detail::ParseDrmFdinfo("drm-driver:\tamdgpu\n", "amdgpu"));
    CHECK(detail::DrmDriverFor("radv") == "amdgpu" && detail::DrmDriverFor("NVIDIA").empty());
    const detail::DrmBusyTotals before{{"a", 100U}};
    const detail::DrmBusyTotals after{{"a", 600U}};
    CHECK(detail::DrmBusyPercent(before, after, 1000U) == 50.0F);
    CHECK(!detail::DrmBusyPercent({}, after, 1000U));
    CHECK(!detail::DrmBusyPercent(before, {{"a", 600U}, {"b", 1U}}, 1000U));
}

std::vector<std::uint8_t> RenderDaylightScene(int mode, std::uint32_t frame,
                                              SceneEnvironment region,
                                              std::uint32_t clock_tick = 0U,
                                              std::uint8_t flags = 0U)
{
    s_field_environment = {
        .region = region,
        .frame = frame,
        .foot_x = 0,
        .foot_y = 0,
        .walking = 0,
        .cam_x = 0.0F,
        .cam_y = 0.0F,
        .cam_yaw = 0.0F,
        .clock_tick = clock_tick,
        .flags = flags,
        .area_id = 0U,
        .active_bmagic_id = 0U,
    };
    platform::SetFieldEffects({.day_night_cycle = mode});
    DrawLightScene(false);
    return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
}

void TestDaylight()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    const auto noon = RenderDaylightScene(2, 0, SceneRoad);
    const auto night = RenderDaylightScene(4, 0, SceneRoad);
    const auto golden = RenderDaylightScene(7, 0, SceneRoad);
    CHECK(noon != night);
    CHECK(golden != noon && golden != night);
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
    platform::SetSceneLighting(0, 2);
    const auto dawn = RenderDaylightScene(1, 0, SceneRoad);
    const auto dusk = RenderDaylightScene(3, 0, SceneRoad);
    const auto left = GridIdx(178, 118, kSwapBufferWidth) * 3U;
    const auto right = GridIdx(193, 118, kSwapBufferWidth) * 3U;
    CHECK(dawn.at(left) > dawn.at(right));
    CHECK(dusk.at(left) < dusk.at(right));
    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    s_field_environment = {};
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestPausedLightAndSecondaryOt()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetSceneLighting(0, 0);
    s_field_environment = MakeFieldEnv(SceneCamp, 1U);
    DrawLightScene(false, 100, 0);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    // Toggle shadows ON while paused and confirm live replay updates the displayed frame.
    platform::SetSceneLighting(0, 2);
    platform::PresentPausedFrame();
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
    platform::SetSceneLighting(0, 0);
    s_field_environment = {};
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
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
    s_light_actor = &actor->r0;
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
            *field = s_field_environment;
            return static_cast<const OT_TYPE*>(root) - 1;
        });
    psx::SetPrimitiveOwner(&LightActor);
    DrawOTag(&deferred[1]);
    psx::SetPrimitiveOwner(nullptr);
    psx::SetOrderingTableWorldEnd(nullptr);
    s_light_actor = nullptr;
    DrawSync(0);
}

void TestDeferredLightAndWidescreenRetention()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetSceneLighting(0, 0);
    s_field_environment = MakeFieldEnv(SceneCamp, 1U);
    DrawLightScene(false, 100, 0);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetSceneLighting(0, 2);
    // Deferred BeginLightPage: OT starts while scissor is offscreen, then DR_AREA binds page 0.
    DrawDeferredActorOt();
    ShowBuffer(0);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) < unlit.at(feet));

    // SetSceneLayer(World) refreshes widescreen across >4 VBlanks without Port_OnFieldCamera.
    constexpr int kExtra = 54;
    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenExtraCols(kExtra);
    platform::MarkWidescreenWorld(VSyncCount());
    for (int i = 0; i < 6; ++i)
    {
        ConsumeOneVBlank();
        DrawLightScene(false, 100, 0);
    }
    int w = 0;
    int h = 0;
    (void)CaptureFrameVec(w, h);
    CHECK(w == 320 + (2 * kExtra));
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
    platform::SetSceneLighting(0, 0);
    s_field_environment = {};
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestFractionalMotionModes()
{
    for (const int mode : {static_cast<int>(platform::MotionInterpolationMode::Smooth),
                           static_cast<int>(platform::MotionInterpolationMode::Fluid)})
    {
        BeginCanvas(4U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        platform::SetMotionInterpolationMode(mode);
        CHECK(platform::MotionInterpolationModeValue() == mode);
        platform::SetMotionInterpolationAlpha(0.0F);
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        int w = 0;
        int h = 0;
        ConsumeOneVBlank();
        const auto a0 = CaptureFrameVec(w, h);
        platform::SetMotionInterpolationAlpha(0.5F);
        const auto a25 = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        platform::SetMotionInterpolationAlpha(0.0F);
        const auto a50 = CaptureFrameVec(w, h);
        platform::SetMotionInterpolationAlpha(0.5F);
        const auto a75 = CaptureFrameVec(w, h);
        CHECK(!a0.empty() && !a25.empty() && !a50.empty() && !a75.empty());
        CHECK(a25 != a0 && a25 != a50 && a75 != a50 && a75 != a25);
        // On a 60 Hz cadence (va == 0.0), dt == 1 must stay at the endpoint without backward jumps.
        platform::SetMotionInterpolationAlpha(0.0F);
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        ConsumeOneVBlank();
        const auto hold0 = CaptureFrameVec(w, h);
        const auto hold1 = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        const auto mid = CaptureFrameVec(w, h);
        CHECK(hold0 == hold1 && mid != hold0);
        platform::SetMotionInterpolationMode(0);
        platform::SetMotionInterpolationAlpha(0.0F);
    }
    platform::SetInternalResolution(1U);
}

void TestInternalResNoOpDoesNotRebuild()
{
    BeginCanvas(2U);
    int rebuilds = 0;
    platform::SetGPURebuildCallback(
        +[](void* user) noexcept { ++(*static_cast<int*>(user)); }, &rebuilds);
    platform::PresentDisplay(false);
    const int baseline = rebuilds;
    platform::SetDitherMode(1);
    platform::SetColor24Bit(true);
    platform::SetTextureFilter(1);
    platform::SetSceneLighting(1, 1);
    platform::SetFieldEffects({.color_grade = 1});
    platform::PresentDisplay(false);
    CHECK(rebuilds == baseline);
    platform::SetGPURebuildCallback(nullptr, nullptr);
    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    platform::SetDitherMode(0);
    platform::SetColor24Bit(false);
    platform::SetTextureFilter(0);
    platform::SetInternalResolution(1U);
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
    s_light_actor = actor_rgb;
    psx::SetOrderingTableWorldEnd(
        [](const void* r, FieldEnvironment* field) -> const void*
        {
            *field = s_field_environment;
            return static_cast<const OT_TYPE*>(r) - 1;
        });
    psx::SetPrimitiveOwner(&LightActor);
    DrawOTag(root);
    psx::SetPrimitiveOwner(nullptr);
    psx::SetOrderingTableWorldEnd(nullptr);
    s_light_actor = nullptr;
    DrawSync(0);
}

void TestSemiTransOverlayPreservesActorShadow()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    s_field_environment = MakeFieldEnv(SceneOutdoorBattle, 1U);
    platform::SetSceneLighting(0, 0);
    DrawLightScene(false, 100, 0);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetSceneLighting(0, 2);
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
    platform::SetSceneLighting(0, 0);
    s_field_environment = {};
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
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
    platform::MarkWidescreenWorld(VSyncCount());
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
    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    DrawOverlayFadeScene(true, 32);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);

    platform::SetSceneLighting(2, 2);
    platform::SetFieldEffects({});
    DrawOverlayFadeScene(true, 32);
    const auto faded_lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto feet_pixel = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(faded_lit != base);
    CHECK(faded_lit.at(near_pixel) > base.at(near_pixel));
    CHECK(faded_lit.at(feet_pixel) < base.at(feet_pixel));
    CheckUITileMatches(faded_lit, base);

    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({.weather = 3, .color_grade = 1});
    DrawOverlayFadeScene(true, 32);
    const auto faded_fx = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(faded_fx != base);
    CheckUITileMatches(faded_fx, base);

    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    DrawOverlayFadeScene(false, 0);
    const auto blackout_base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetSceneLighting(2, 2);
    platform::SetFieldEffects({.weather = 3, .color_grade = 1});
    DrawOverlayFadeScene(false, 0);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == blackout_base);
}

void TestWideFadeWingsPreserveEffects()
{
    constexpr int kExtra = 54;
    const int wide_w = kSwapBufferWidth + (2 * kExtra);
    s_field_environment = MakeFieldEnv(SceneRoad, 64U);
    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenExtraCols(kExtra);
    platform::MarkWidescreenWorld(VSyncCount());
    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    DrawWideFadeScene(kExtra, wide_w);
    const auto wide_base = CapturePresentVec(wide_w, kSwapBufferHeight);
    platform::SetFieldEffects({.color_grade = 1});
    DrawWideFadeScene(kExtra, wide_w);
    const auto wide_lit = CapturePresentVec(wide_w, kSwapBufferHeight);
    for (const int x : {16, wide_w / 2, wide_w - 16})
    {
        const auto px = GridIdx(x, 120, wide_w) * 3U;
        CHECK(std::memcmp(wide_lit.data() + px, wide_base.data() + px, 3U) != 0);
    }
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
}

void TestWorldDimAndMoveImagePreserveShaders()
{
    const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto feet_pixel = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    s_field_environment = MakeFieldEnv(SceneCamp, 64U);
    platform::SetFieldEffects({});
    platform::SetSceneLighting(0, 0);
    DrawWorldDimScene();
    const auto world_dim_base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetSceneLighting(0, 2);
    DrawWorldDimScene();
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet_pixel) <
          world_dim_base.at(feet_pixel));

    platform::SetSceneLighting(2, 2);
    platform::SetFieldEffects({});
    DrawLightScene(true, 100, 0);
    RECT copy_src{0, 0, kSwapBufferWidth, kSwapBufferHeight};
    MoveImage(&copy_src, 0, kSwapBufferHeight);
    DrawSync(0);
    ShowBuffer(kSwapBufferHeight);
    const auto moved_lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetFieldEffects({.color_grade = 1});
    platform::SetSceneLighting(0, 0);
    const auto moved_fx = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetFieldEffects({});
    const auto moved_unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(moved_lit != moved_unlit);
    CHECK(moved_lit.at(near_pixel) > moved_unlit.at(near_pixel));
    CHECK(moved_lit.at(feet_pixel) < moved_unlit.at(feet_pixel));
    CHECK(moved_fx != moved_unlit);
}

void TestTransitionShaderPersistence()
{
    BeginCanvas(1U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    s_field_environment = MakeFieldEnv(SceneCamp, 64U);
    TestOverlayFadePreservesShaders();
    TestWideFadeWingsPreserveEffects();
    TestWorldDimAndMoveImagePreserveShaders();
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    s_field_environment = {};
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void TestNightSpellLightingSmoothness()
{
    const FieldEnvironment prev_env = s_field_environment;
    BeginCanvas(2U);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    s_field_environment = MakeFieldEnv(SceneOutdoorBattle, 1U);
    platform::SetSceneLighting(2, 0);
    platform::FieldEffects fx{};
    fx.weather = 2;
    fx.day_night_cycle = 4;
    platform::SetFieldEffects(fx);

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

    platform::SetFieldEffects({});
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
    s_field_environment = prev_env;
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
    for (const int mode : {static_cast<int>(platform::MotionInterpolationMode::Standard),
                           static_cast<int>(platform::MotionInterpolationMode::Smooth),
                           static_cast<int>(platform::MotionInterpolationMode::Fluid)})
    {
        BeginCanvas(4U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        platform::SetMotionInterpolationMode(mode);
        platform::SetMotionInterpolationAlpha(0.0F, true);
        // Move +8 px (10 -> 18) then reverse -8 px (18 -> 10).
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        DrawScrollingPage(0, 10, true, 24, 0, true);
        int w = 0;
        int h = 0;
        ConsumeOneVBlank();
        if (mode != static_cast<int>(platform::MotionInterpolationMode::Standard))
        {
            platform::SetMotionInterpolationAlpha(0.5F, true);
            const auto q25 = CaptureFrameVec(w, h);
            CHECK(w == 320 * 4 && h == 240 * 4 && !q25.empty());
            if (w == 320 * 4 && h == 240 * 4 && !q25.empty())
            {
                const auto px = [&](int x) { return GridIdx((x * 4) + 2, (12 * 4) + 2, w) * 3U; };
                // At alpha=0.25 from 18 toward 10, tile sits at [16, 20): no backward lurch >18.
                CHECK(q25[px(16)] == 255U);
                CHECK(q25[px(21)] == 0U);
            }
        }
        ConsumeOneVBlank();
        platform::SetMotionInterpolationAlpha(0.0F, true);
        const auto mid = CaptureFrameVec(w, h);
        CHECK(w == 320 * 4 && h == 240 * 4 && !mid.empty());
        if (w == 320 * 4 && h == 240 * 4 && !mid.empty())
        {
            const auto px = [&](int x) { return GridIdx((x * 4) + 2, (12 * 4) + 2, w) * 3U; };
            // At alpha=0.5 from 18 toward 10, tile sits cleanly at [14, 18).
            CHECK(mid[px(15)] == 255U);
            CHECK(mid[px(19)] == 0U);
            CHECK(mid[px(21)] == 0U);
        }
        platform::SetMotionInterpolationMode(0);
        platform::SetMotionInterpolationAlpha(0.0F, true);
    }
    platform::SetInternalResolution(1U);
}

void TestFixed60HzCadenceLocksAlpha()
{
    for (const int mode : {static_cast<int>(platform::MotionInterpolationMode::Smooth),
                           static_cast<int>(platform::MotionInterpolationMode::Fluid)})
    {
        BeginCanvas(4U);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
        platform::SetMotionInterpolationMode(mode);
        platform::SetMotionInterpolationAlpha(0.0F, false);
        DrawScrollingPage(0, 10, false, 24, 0, true);
        DrawScrollingPage(240, 18, true, 24, 0, true);
        int w = 0;
        int h = 0;
        ConsumeOneVBlank();
        const auto endpoint = CaptureFrameVec(w, h);
        CHECK(!endpoint.empty());
        for (const float va : {0.25F, 0.5F, 0.75F, 0.99F})
        {
            platform::SetMotionInterpolationAlpha(va, false);
            CHECK(CaptureFrameVec(w, h) == endpoint);
        }
        ConsumeOneVBlank();
        platform::SetMotionInterpolationAlpha(0.0F, false);
        const auto midpoint = CaptureFrameVec(w, h);
        CHECK(!midpoint.empty() && midpoint != endpoint);
        for (const float va : {0.25F, 0.5F, 0.75F, 0.99F})
        {
            platform::SetMotionInterpolationAlpha(va, false);
            CHECK(CaptureFrameVec(w, h) == midpoint);
        }
        platform::SetMotionInterpolationMode(0);
        platform::SetMotionInterpolationAlpha(0.0F, true);
    }
    platform::SetInternalResolution(1U);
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
    CHECK(!integer_frame.empty() && subpixel_ortho == integer_frame);
    platform::SetInternalResolution(1U);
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
    CHECK(clamped->x0 == -1024 && clamped->x2 == -1024);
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
    platform::SetInternalResolution(1U);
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

void TestWideBypassClipSemiTransMargins()
{
    constexpr int kExtra = 54;
    constexpr int kFullW = 320 + (2 * kExtra);
    constexpr int kHeight = 240;
    BeginCanvas(1U);
    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenExtraCols(kExtra);
    platform::MarkWidescreenWorld(VSyncCount());
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, kHeight);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, kHeight);
    draw.tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    PutDrawEnv(&draw);

    platform::DefaultVideo().SetViewportClip(false);
    EmitFlatQuad(-kExtra, 320 + kExtra, 0, kHeight, 0U, 0U, 198U, false);
    platform::DefaultVideo().SetViewportClip(true);
    EmitFlatQuad(0, 319, 0, 239, 198U, 0U, 0U, true);
    int w = 0;
    int h = 0;
    const auto frame_a = CaptureFrameVec(w, h);
    CHECK(w == kFullW && h == kHeight && !frame_a.empty());
    if (w == kFullW && h == kHeight && !frame_a.empty())
    {
        for (const int x : {10, kExtra + 160, kExtra + 319, kFullW - 10})
        {
            const auto idx = GridIdx(x, 120, w) * 3U;
            CHECK(frame_a[idx] > 60U && frame_a[idx + 1U] < 16U && frame_a[idx + 2U] > 60U);
        }
    }
    platform::DefaultVideo().SetViewportClip(false);
    EmitFlatQuad(-kExtra, 320 + kExtra, 0, kHeight, 0U, 198U, 0U, false);
    platform::DefaultVideo().SetViewportClip(true);
    EmitFlatQuad(-kExtra, 320 + kExtra, 0, 239, 198U, 0U, 0U, true);
    const auto frame_b = CaptureFrameVec(w, h);
    CHECK(w == kFullW && h == kHeight && !frame_b.empty());
    if (w == kFullW && h == kHeight && !frame_b.empty())
    {
        for (const int x : {10, kExtra + 160, kFullW - 10})
        {
            const auto idx = GridIdx(x, 120, w) * 3U;
            CHECK(frame_b[idx] > 60U && frame_b[idx + 1U] > 60U && frame_b[idx + 2U] < 16U);
        }
    }
    platform::DefaultVideo().SetViewportClip(false);
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
}

std::uint64_t FixedModelOwner([[maybe_unused]] const void* packet,
                              [[maybe_unused]] const std::int16_t** anchor)
{
    constexpr std::uint64_t kModelName = 0x1234U;
    return kModelName;
}

void BeginMotionPage(int page, int page_height, bool scrolling)
{
    platform::QueueFieldMotion(VSyncCount(), scrolling);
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
    platform::SetMotionInterpolation(true);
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
    CHECK(w == 320 && h == kPageHeight && !mid.empty());
    if (w == 320 && h == kPageHeight && !mid.empty())
    {
        CHECK(mid[GridIdx(75, 48, w) * 3U] == 0U);
        CHECK(mid[GridIdx(120, 48, w) * 3U] == 0U);
        CHECK(mid[GridIdx(121, 48, w) * 3U] == 255U);
        CHECK(mid[GridIdx(129, 48, w) * 3U] == 255U);
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::SetMotionInterpolation(false);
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
    platform::QueueFieldMotion(VSyncCount(), scrolling, &camera);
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
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Fluid));
    s_rot_entries.clear();
    EmitFluidCameraRotationScene(kPageHeight, kYaw);
    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    // At dt=1, pending_alpha=0.0 must hold alpha=0.0 (not flash cam1 at alpha=1.0).
    platform::SetMotionInterpolationAlpha(0.0F, true);
    const auto q0 = CaptureFrameVec(w, h);
    CHECK(w == 320 * kScale && h == kPageHeight * kScale && !q0.empty());
    if (w == 320 * kScale && h == kPageHeight * kScale && !q0.empty())
    {
        CHECK(q0[(GridIdx((259 * kScale) + 2, (115 * kScale) + 2, w) * 3U) + 1U] == 255U);
        CHECK(q0[(GridIdx((259 * kScale) + 2, (145 * kScale) + 2, w) * 3U) + 1U] == 0U);
    }
    platform::SetMotionInterpolationAlpha(0.5F, true);
    const auto q25 = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_se3_rotation_q25", w, h, q25);
    CHECK(w == 320 * kScale && h == kPageHeight * kScale && !q25.empty());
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
    platform::SetMotionInterpolationMode(0);
    platform::SetMotionInterpolationAlpha(0.0F, true);
    platform::SetInternalResolution(1U);
}

void TestPreProjectionPerspectiveMidpoint()
{
    constexpr int kPageHeight = 240;
    constexpr int kScale = 4;
    BeginCanvas(static_cast<unsigned>(kScale));
    psx::SetPrecision(true);
    psx::SetProjectionHooks({nullptr, &LookupRotationEntry});
    psx::SetPrimitiveOwner(&RotationModelOwner);
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Smooth));
    s_rot_entries.clear();
    BeginMotionPage(0, kPageHeight, false);
    EmitDepthQuad(10U, 20.0F, 0.0F, 200.0F, 10.0F, 255U, 80U, 0U);
    BeginMotionPage(kPageHeight, kPageHeight, true);
    EmitDepthQuad(10U, 20.0F, 0.0F, 600.0F, 10.0F, 255U, 80U, 0U);
    int w = 0;
    int h = 0;
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    platform::SetMotionInterpolationAlpha(0.0F, true);
    const auto mid = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_preproj_persp_mid", w, h, mid);
    CHECK(w == 320 * kScale && h == kPageHeight * kScale && !mid.empty());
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
    platform::SetMotionInterpolationMode(0);
    platform::SetMotionInterpolationAlpha(0.0F, true);
    platform::SetInternalResolution(1U);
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
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Smooth));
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
    platform::SetMotionInterpolationAlpha(0.5F, true);
    const auto cut = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_epoch_hard_cut", w, h, cut);
    CHECK(w == 320 * kScale && h == kPageHeight * kScale && !cut.empty());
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
    platform::SetMotionInterpolationMode(0);
    platform::SetMotionInterpolationAlpha(0.0F, true);
    platform::SetInternalResolution(1U);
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
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Fluid));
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
    platform::SetMotionInterpolationAlpha(0.5F, true);
    const auto q25 = CaptureFrameVec(w, h);
    SaveMotionPpmIfRequested("motion_hud_crisp_q25", w, h, q25);
    CHECK(w == 320 * kScale && h == kPageHeight * kScale && !q25.empty());
    if (w == 320 * kScale && h == kPageHeight * kScale && !q25.empty())
    {
        // HUD quad stays locked at [200, 224) across every fractional alpha.
        CHECK(q25[(GridIdx((202 * kScale) + 2, (190 * kScale) + 2, w) * 3U) + 1U] == 255U);
        CHECK(q25[(GridIdx((222 * kScale) + 2, (190 * kScale) + 2, w) * 3U) + 2U] == 255U);
    }
    s_test_world_end = nullptr;
    psx::SetOrderingTableWorldEnd(nullptr);
    platform::SetMotionInterpolationMode(0);
    platform::SetMotionInterpolationAlpha(0.0F, true);
    platform::SetInternalResolution(1U);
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
    platform::KeepWidescreenOverscan(false);
    platform::SetWidescreenExtraCols(kExtra32x9);
    CHECK(psx::WidescreenHostExtraCols() == kExtra32x9 + psx::kWidescreenRenderGuardCols);
    constexpr int kW32x9 = 320 + (2 * kExtra32x9);
    EmitSolidTile(-kExtra32x9, 0, kW32x9, height, 0U, 180U, 220U);
    DrawSync(0);
    const auto wide_32x9 = CaptureFrameVec(cw, ch);
    CHECK(cw == kW32x9 && ch == height && !wide_32x9.empty());
    if (cw == kW32x9 && ch == height && !wide_32x9.empty())
    {
        const auto left_px = SampleRgbPixel(wide_32x9, cw, 0, 120);
        const auto right_px = SampleRgbPixel(wide_32x9, cw, cw - 1, 120);
        CHECK(left_px[1] > 140U && left_px[2] > 180U && left_px[0] < 32U);
        CHECK(right_px[1] > 140U && right_px[2] > 180U && right_px[0] < 32U);
    }

    constexpr int kMaxRenderW = 320 + (2 * psx::kMaxWidescreenRenderExtraCols);
    platform::SetWidescreenExtraCols(max_extra);
    EmitSolidTile(-psx::kMaxWidescreenRenderExtraCols, 0, kMaxRenderW, height, 30U, 200U, 90U);
    DrawSync(0);
    const auto full_max = CaptureFrameVec(cw, ch);
    CHECK(cw == presented_w && ch == height && !full_max.empty());
    if (cw == presented_w && ch == height && !full_max.empty())
    {
        const auto l = SampleRgbPixel(full_max, cw, 0, 120);
        const auto r = SampleRgbPixel(full_max, cw, cw - 1, 120);
        CHECK(l[1] > 160U && r[1] > 160U);
    }
}

void CheckWidescreenOverscanEdges(int height, int max_extra, int presented_w)
{
    platform::MarkWidescreenWorld(VSyncCount());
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
    CHECK(cw == presented_w && ch == height && !cropped.empty());
    if (cw == presented_w && ch == height && !cropped.empty())
    {
        const auto edge = SampleRgbPixel(cropped, cw, 0, 120);
        const auto right_edge = SampleRgbPixel(cropped, cw, cw - 1, 120);
        CHECK(edge[1] > 200U && edge[0] < 32U && edge[2] < 32U);
        CHECK(right_edge[1] > 200U && right_edge[0] < 32U && right_edge[2] < 32U);
    }
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Nearest));
    platform::SetScreenShakeOffset(2.0F, 0.0F);
    const auto shaken = CapturePresentVec(presented_w, height);
    CHECK(!shaken.empty());
    if (!shaken.empty())
    {
        const auto left_guard = SampleRgbPixel(shaken, presented_w, 0, 120);
        const auto interior = SampleRgbPixel(shaken, presented_w, 10, 120);
        CHECK(left_guard[0] > 200U && left_guard[1] < 32U && left_guard[2] < 32U);
        CHECK(interior[1] > 200U && interior[0] < 32U && interior[2] < 32U);
    }
}

void TestWidescreenRenderGuardAndOverscanShake()
{
    constexpr int kMaxExtra = psx::kMaxWidescreenExtraCols;
    constexpr int kPresentedW = 320 + (2 * kMaxExtra);
    constexpr int kHeight = 240;
    BeginCanvas(1U);
    platform::KeepWidescreenOverscan(true);
    platform::SetWidescreenExtraCols(kMaxExtra);
    CHECK(psx::kWidescreenRenderGuardCols == 48);
    CHECK(psx::WidescreenHostExtraCols() == psx::kMaxWidescreenRenderExtraCols);
    CHECK(psx::kMaxWidescreenRenderExtraCols == psx::kMaxWidescreenExtraCols + 48);
    CheckWidescreenOverscanEdges(kHeight, kMaxExtra, kPresentedW);
    CheckWidescreenUltraWings(kHeight, kMaxExtra, kPresentedW);
    platform::SetScreenShakeOffset(0.0F, 0.0F);
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    platform::SetWidescreenExtraCols(0);
    platform::KeepWidescreenOverscan(false);
}

void TestFieldMotionAndResNoOp()
{
    TestFieldMotion();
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
    TestScaledDeband(platform::AntiAliasMode::Off);
    TestScaledDeband(platform::AntiAliasMode::Ssaa2x);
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

void TestHwBlendChainedExactnessForMode(std::uint32_t scale, platform::AntiAliasMode aa)
{
    platform::SetAntiAliasMode(static_cast<int>(aa));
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
    platform::PresentDisplay(true);

    const platform::VideoStats stats = platform::GetVideoStats();
    CHECK(stats.gpu_hazard_flushes == 0U);
    if (scale == 1U)
    {
        CHECK(CompareVRAM1x(ref).count == 0);
    }
    CHECK(CompareCapturedNx(ref).count == 0);
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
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
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Msaa4x));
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
    platform::PresentDisplay(true);

    const auto vram = ReadVRAM(0, 0, kRuleCanvas, kRuleCanvas);
    // Start pixel (8,8): base (2,2,4) + (6,6,6) = (8,8,10).
    CHECK(vram[GridIdx(8, 8, kRuleCanvas)] == Rgb5551(8U, 8U, 10U, false));
    // End pixel (56,48): base (2,2,4) + (1,1,1) = (3,3,5).
    CHECK(vram[GridIdx(56, 48, kRuleCanvas)] == Rgb5551(3U, 3U, 5U, false));
    // Untouched background pixel (2,2): still (2,2,4).
    CHECK(vram[GridIdx(2, 2, kRuleCanvas)] == Rgb5551(2U, 2U, 4U, false));

    int cw = 0;
    int ch = 0;
    unsigned char* rgb = platform::AllocCapturedFrame(cw, ch);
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
    platform::SetAntiAliasMode(static_cast<int>(platform::AntiAliasMode::Off));
}

struct CompanionPbrSource final : platform::ITextureSource
{
    bool Resolve(int width, int height, const platform::TextureSourceInfo& info,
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
    platform::ClearRenderModOverrides();
    platform::SetPackRenderOverrides({});
    platform::RenderOverrides parsed{};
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
    CHECK(platform::ParseRenderOverridesTOML(kTOML, parsed));
    platform::SetPackRenderOverrides(parsed);
    CHECK(platform::HasAnyRenderOverrides());
    CHECK(platform::HasDynamicRenderLights());
    CHECK(platform::HasRenderVRAMLightRules());
    CHECK(platform::HasRenderMaterialOverrides());
    CHECK(platform::ResolveAtmosphereForArea(42U).fog_density.value_or(0.0F) > 0.45F);
    CHECK(platform::ResolveAtmosphereForArea(1U).fog_density.value_or(0.0F) < 0.25F);
    platform::SetRenderSpellRule(0x16DU, {.suppress = true, .gain = 0.5F});
    const auto s_rule = platform::ResolveRenderSpellRule(0x16DU);
    CHECK(s_rule.has_value() && s_rule->suppress.has_value() && *s_rule->suppress);
    platform::ClearRenderModOverrides();
    const auto p_rule = platform::ResolveRenderSpellRule(0x16DU);
    CHECK(p_rule.has_value() && p_rule->suppress.has_value() && !*p_rule->suppress);
    platform::SetPackRenderOverrides({});
    CHECK(!platform::HasAnyRenderOverrides());
}

void CheckRenderOverrideBulkRegistries()
{
    constexpr std::size_t kExtraEntries = 4U;
    const std::size_t total_lights = platform::kMaxDynamicLights + kExtraEntries;
    const std::size_t total_rules = platform::kMaxVRAMLightRules + kExtraEntries;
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
    platform::RenderOverrides bulk_parsed{};
    CHECK(platform::ParseRenderOverridesTOML(bulk_toml, bulk_parsed));
    CHECK(bulk_parsed.dynamic_lights.size() == total_lights);
    CHECK(bulk_parsed.vram_light_rules.size() == total_rules);
    std::vector<std::uint32_t> added_lights;
    for (std::size_t i = 0U; i < total_lights; ++i)
    {
        const std::uint32_t id =
            platform::UpsertRenderDynamicLight({.space = platform::LightSpace::Screen,
                                                .x = static_cast<float>(i),
                                                .y = 12.0F,
                                                .radius = 24.0F,
                                                .intensity = 1.0F});
        CHECK(id != 0U);
        added_lights.push_back(id);
    }
    for (std::size_t i = 0U; i < total_rules; ++i)
    {
        CHECK(platform::AddRenderVRAMLightRule(
                  {.page = static_cast<std::uint16_t>(i), .clut = -1, .gain = 1.0F}) != 0U);
    }
    CHECK(platform::GetEffectiveDynamicLights().size() == total_lights);
    CHECK(platform::GetEffectiveVRAMLightRules().size() == total_rules);
    CHECK(platform::RemoveRenderDynamicLight(added_lights.front()));
    const auto after_remove = platform::GetEffectiveDynamicLights();
    CHECK(after_remove.size() == total_lights - 1U);
    CHECK(after_remove.back().id == added_lights.back());
}

std::uint32_t ApplyCompanionPbrSceneOverrides()
{
    auto pbr_src = std::make_unique<CompanionPbrSource>();
    platform::SetTextureSource(std::move(pbr_src));
    platform::SetTextureScale(4);
    const std::uint32_t light_id =
        platform::UpsertRenderDynamicLight({.space = platform::LightSpace::Screen,
                                            .x = 160.0F,
                                            .y = 120.0F,
                                            .radius = 64.0F,
                                            .intensity = 2.0F,
                                            .color_rgb = 0xFFBB66U});
    CHECK(light_id != 0U);
    platform::RenderAtmosphereOverride atmo_patch;
    atmo_patch.fog_density = 0.15F;
    atmo_patch.fog_color = 0x112233U;
    platform::SetRenderAtmosphereOverride(atmo_patch);
    platform::RenderMaterialProfile mat_patch;
    mat_patch.roughness = 0.3F;
    mat_patch.metallic = 0.2F;
    mat_patch.normal_strength = 0.9F;
    mat_patch.specular_strength = 0.8F;
    platform::SetRenderMaterialProfile("ground", mat_patch);
    return light_id;
}

void TestRenderOverridesAndCompanionPbr()
{
    CheckRenderOverrideTOMLAndLayering();
    BeginCanvas(2U);
    platform::SetSceneLighting(1, 0, {.light_intensity = 80, .light_reach = 90});
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    s_field_environment = MakeFieldEnv(SceneWoods, 10U);
    s_field_environment.area_id = 7U;
    auto emit_scene = [&]()
    {
        DrawLightScene(false);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto base_frame = emit_scene();
    std::vector<std::uint8_t> vram_base;
    std::vector<std::uint8_t> gpu_base;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_base, gpu_base));

    const std::uint32_t light_id = ApplyCompanionPbrSceneOverrides();
    const auto mod_frame = emit_scene();
    std::vector<std::uint8_t> vram_mod;
    std::vector<std::uint8_t> gpu_mod;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_mod, gpu_mod));
    CHECK(mod_frame != base_frame && vram_mod == vram_base && gpu_mod == gpu_base);

    CHECK(platform::RemoveRenderDynamicLight(light_id));
    platform::ClearRenderModOverrides();
    platform::SetTextureScale(0);
    platform::SetTextureSource(nullptr);
    CHECK(emit_scene() == base_frame);
    CheckRenderOverrideBulkRegistries();
    (void)emit_scene();
    platform::ClearRenderModOverrides();
    platform::SetSceneLighting(0, 0);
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
            *field = s_field_environment;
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
    // 32 keeps HDR scRGB 8-bit readback covered while ensuring rim pixels avoid gray washout.
    constexpr int kMinRimChroma = 32;
    CHECK(std::abs(b_minus_r(sil_frame, 135 + sx, 112)) >= kMinRimChroma);
    CHECK(std::abs(b_minus_r(sil_frame, 180 + sx, 112)) >= kMinRimChroma);
    CHECK(std::abs(b_minus_r(trn_frame, 135 + sx, 112)) >= kMinRimChroma);
    CHECK(std::abs(b_minus_r(trn_frame, 180 + sx, 112)) >= kMinRimChroma);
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
    platform::SetWidescreenExtraCols(cfg.extra_cols);
    platform::SetSceneLighting(cfg.lighting ? 1 : 0, cfg.lighting ? 2 : 0);
    platform::FieldEffects fx{};
    if (cfg.field_fx)
    {
        fx.color_grade = 1;
        fx.scene_detail = true;
        fx.ambient_particles = true;
    }
    platform::SetFieldEffects(fx);
}

void RunBattleRevealCase(const BattleRevealCase& cfg)
{
    ConfigureBattleRevealState(cfg);
    auto& gpu = platform::gfx::detail::ActiveGPU();
    const auto prev_hdr_mode = gpu.present.active_hdr_mode;
    const auto prev_hdr_cfg = platform::GetHdrConfig();
    if (cfg.hdr_linear)
    {
        platform::SetHdrConfig({.mode = platform::HdrMode::On,
                                .tonemap = platform::TonemapMode::Agx,
                                .peak_nits = 1000.0F,
                                .paper_white_nits = 200.0F});
        gpu.present.active_hdr_mode = platform::HdrSwapchainMode::ScRgbLinear;
    }
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    const std::uint16_t tpage = getTPage(0, 0, 320, 0);
    const int out_w = 320 + (2 * cfg.extra_cols);
    auto render_mode = [&](platform::BattleOcclusionMode mode)
    {
        platform::SetBattleOcclusionReveal(mode);
        EmitBattleTestScene(cfg.page_y, clut, tpage);
        return CapturePresentVec(out_w, 240);
    };
    const auto off_frame = render_mode(platform::BattleOcclusionMode::Off);
    std::vector<std::uint8_t> vram_off;
    std::vector<std::uint8_t> gpu_off;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_off, gpu_off));
    const auto sil_frame = render_mode(platform::BattleOcclusionMode::Silhouette);
    const auto trn_frame = render_mode(platform::BattleOcclusionMode::Translucent);
    const auto off_again = render_mode(platform::BattleOcclusionMode::Off);
    std::vector<std::uint8_t> vram_sil;
    std::vector<std::uint8_t> gpu_sil;
    CHECK(platform::CaptureVRAMAndGPUSnapshot(vram_sil, gpu_sil));
    CHECK(vram_sil == vram_off && gpu_sil == gpu_off && off_again == off_frame);
    if (cfg.hdr_linear)
    {
        CHECK(platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::BattleReveal)
                  .target_format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        gpu.present.active_hdr_mode = prev_hdr_mode;
        platform::SetHdrConfig(prev_hdr_cfg);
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
    platform::SetWidescreenExtraCols(0);
    platform::SetSceneLighting(1, 2);
    platform::FieldEffects fx{};
    fx.color_grade = 1;
    fx.scene_detail = true;
    platform::SetFieldEffects(fx);
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Smooth));
    UploadDiag4bppPageAndCluts(clut, unused);
    auto run_motion_mode = [&](platform::BattleOcclusionMode mode)
    {
        platform::SetBattleOcclusionReveal(mode);
        platform::SetMotionInterpolationAlpha(0.0F);
        EmitBattleTestScene(0, clut, tpage, 0);
        ConsumeOneVBlank();
        EmitBattleTestScene(240, clut, tpage, 4);
        ConsumeOneVBlank();
        platform::SetMotionInterpolationAlpha(0.5F);
        return CapturePresentVec(320, 240);
    };
    const auto m_off = run_motion_mode(platform::BattleOcclusionMode::Off);
    const auto m_sil = run_motion_mode(platform::BattleOcclusionMode::Silhouette);
    const auto m_trn = run_motion_mode(platform::BattleOcclusionMode::Translucent);
    CHECK(!m_off.empty() && !m_sil.empty() && !m_trn.empty());
    CHECK(m_sil != m_off && m_trn != m_off && m_sil != m_trn);
    CHECK(BattlePixelDiff(m_off, m_sil, 320, 126, 112));
    CHECK(BattlePixelDiff(m_off, m_sil, 320, 190, 112));
    CHECK(BattlePixelDiff(m_off, m_trn, 320, 126, 112));
    CHECK(BattlePixelDiff(m_off, m_trn, 320, 190, 112));
    CHECK(!BattlePixelDiff(m_off, m_sil, 320, 126, 138));
    CHECK(!BattlePixelDiff(m_off, m_trn, 320, 126, 138));
    CHECK(!BattlePixelDiff(m_off, m_sil, 320, 20, 20));
    CHECK(!BattlePixelDiff(m_off, m_trn, 320, 20, 20));
    platform::SetMotionInterpolationMode(0);
    platform::SetMotionInterpolationAlpha(0.0F);
}

void TestBattleOcclusionMoveImageAndMotion()
{
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(0);
    platform::SetSceneLighting(1, 2);
    platform::SetFieldEffects({});
    platform::gfx::detail::ActiveGPU().targets.battle_actor_dst.Reset();
    platform::gfx::detail::ActiveGPU().targets.battle_actor_dst_w = 0U;
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    const std::uint16_t tpage = getTPage(0, 0, 320, 0);
    platform::SetBattleOcclusionReveal(platform::BattleOcclusionMode::Off);
    EmitBattleTestScene(0, clut, tpage);
    const auto off_p0 = CapturePresentVec(320, 240);
    platform::SetBattleOcclusionReveal(platform::BattleOcclusionMode::Silhouette);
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
}

void TestBattleOcclusionRevealAndOverdraw()
{
    const FieldEnvironment prev_env = s_field_environment;
    const platform::HdrConfig prev_hdr = platform::GetHdrConfig();
    psx::SetPrimitiveOwner(&TestBattleOwnerLookup,
                           {.raised = &TestBattleRaisedSurface, .battle_role = &TestBattleRole});
    s_field_environment = MakeFieldEnv(SceneBattle, 1U);
    RunBattleRevealMatrix();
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
    platform::SetWidescreenExtraCols(0);
    platform::SetSceneLighting(0, 0);
    platform::SetFieldEffects({});
    platform::SetHdrConfig(prev_hdr);
    psx::SetPrimitiveOwner(nullptr, {});
    s_field_environment = prev_env;
    platform::SetBattleOcclusionReveal(platform::BattleOcclusionMode::Silhouette);
}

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

std::vector<std::uint8_t> RenderZLayerScene(platform::LayerIsolationDebugMode mode,
                                            const char* shot_name)
{
    platform::SetLayerIsolationDebugMode(mode);
    s_prim_pool_used = 0U;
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
    unsigned char* raw = platform::AllocCapturedCompositeFrame(cap_w, cap_h);
    CHECK(raw != nullptr && cap_w == 320 && cap_h == 240);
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
    platform::SeedWeatherParticles(4242U);
    platform::SetWeatherOverride(
        platform::MakeDefaultWeatherConfig(platform::WeatherPreset::Rain, 1.4F));
    platform::StepWeatherParticles(0.4F, 0U);
    (void)platform::EmitParticles({
        .kind = platform::ParticleKind::ChrysmSparkle,
        .layer = platform::ParticleLayer::EffectFront,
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
    (void)platform::EmitParticles({
        .kind = platform::ParticleKind::Ember,
        .layer = platform::ParticleLayer::Effect,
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
        CHECK(!world_only.empty() && !ui_only.empty() && !composite.empty());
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
    CHECK(comp_hud[0] == 28 || std::abs(comp_hud[0] - 28) <= 8);
    CHECK(comp_hud[1] == 52 || std::abs(comp_hud[1] - 52) <= 8);
    CHECK(comp_hud[2] == 128 || std::abs(comp_hud[2] - 128) <= 8);
    CHECK(px_at(composite, 48, 200)[0] > comp_hud[0]);
    CHECK(px_at(composite, 112, 200)[1] > comp_hud[1]);
    CHECK(px_at(composite, 176, 200)[2] < comp_hud[2]);
    CHECK(px_at(composite, 240, 200)[0] > comp_hud[0]);
    const auto ui_pill = px_at(ui_only, 288, 22);
    const auto comp_pill = px_at(composite, 288, 22);
    CHECK(comp_pill[0] > px_at(world_only, 288, 22)[0]);
    CHECK(ui_pill[0] != comp_pill[0] || ui_pill[2] != comp_pill[2]);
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
    platform::KeepWidescreenOverscan(true);
    platform::SetSceneLighting(1, 0);
    platform::SetPostAaMode(static_cast<int>(platform::PostAaMode::Fxaa));
    platform::ClearWeatherModOverrides();
    platform::SetWeatherVanillaDisabled(false);
    EmitZLayerWeatherParticles();
    const FieldEnvironment prev_env = s_field_environment;
    s_field_environment = MakeFieldEnv(SceneDefault, 1U);
    platform::SetRenderAtmosphereOverride({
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
            *field = s_field_environment;
            return static_cast<const OT_TYPE*>(root) - 6;
        });
    VerifyZLayerCompositeOutputs(
        RenderZLayerScene(platform::LayerIsolationDebugMode::WorldOnly, "zlayer_world_only"),
        RenderZLayerScene(platform::LayerIsolationDebugMode::GameUIOnly, "zlayer_ui_only"),
        RenderZLayerScene(platform::LayerIsolationDebugMode::Composite,
                          "zlayer_composite_weather"));
    psx::SetOrderingTableWorldEnd(nullptr);
    psx::SetOrderingTableBuckets(nullptr);
    s_field_environment = prev_env;
    platform::SetLayerIsolationDebugMode(platform::LayerIsolationDebugMode::Composite);
    platform::SetPostAaMode(static_cast<int>(platform::PostAaMode::None));
    platform::SetSceneLighting(0, 0);
    platform::ClearRenderAtmosphereOverride();
    platform::ClearWeatherModOverrides();
    platform::KeepWidescreenOverscan(false);
}

void CheckSceneDepthMrtReuse()
{
    BeginCanvas(2U);
    platform::SetWidescreenExtraCols(0);
    s_field_environment = MakeFieldEnv(SceneOutdoor, 1U);
    platform::SetSceneLighting(2, 1);
    platform::SetFieldEffects({.day_night_cycle = 8, .weather = 2});
    DrawLightScene(true, 100, 0);
    const auto& gpu = platform::gfx::detail::ActiveGPU();
    CHECK(gpu.targets.scene_depth_mrt_supported);
    const auto fmt = gpu.targets.scene_depth_format;
    CHECK(fmt == SDL_GPU_TEXTUREFORMAT_R32_FLOAT || fmt == SDL_GPU_TEXTUREFORMAT_R16_FLOAT ||
          fmt == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    const auto& depth_slot =
        platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::SceneDepth);
    SDL_GPUTexture* first_tex = depth_slot.target.Get();
    CHECK(first_tex != nullptr);
    DrawLightScene(true, 110, 0);
    CHECK(depth_slot.target.Get() == first_tex);
    platform::SetRenderAtmosphereOverride({.fog_density = 0.08F});
    DrawLightScene(true, 110, 0);
    CHECK(depth_slot.target.Get() == first_tex);
    platform::ClearRenderAtmosphereOverride();
    platform::SetFieldEffects({});
    platform::SetSceneLighting(0, 0);
}

void CheckModernAtmosphereModes()
{
    BeginCanvas(1U);
    platform::SetWidescreenExtraCols(0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    s_field_environment = MakeFieldEnv(SceneOutdoor, 1U);
    platform::SetSceneLighting(1, 0);
    platform::SetFieldEffects({});
    DrawLightScene(false, 100, 0);
    const auto baseline = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    for (int time_mode : {8, 9, 10})
    {
        platform::SetFieldEffects({.day_night_cycle = time_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    for (int weather_mode : {5, 6, 7, 8})
    {
        platform::SetFieldEffects({.weather = weather_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    for (int grade_mode : {5, 6, 7, 8})
    {
        platform::SetFieldEffects({.color_grade = grade_mode});
        DrawLightScene(false, 100, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) != baseline);
    }
    platform::SetFieldEffects({});
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void CheckKhronosTonemapCmaa2AndCas()
{
    const auto black = platform::TonemapKhronosPbrNeutral({0.0F, 0.0F, 0.0F}, 1.0F);
    CHECK(black[0] == 0.0F && black[1] == 0.0F && black[2] == 0.0F);
    const auto bright = platform::TonemapKhronosPbrNeutral({4.0F, 2.0F, 1.0F}, 1.0F);
    CHECK(bright[0] <= 1.0F && bright[0] > bright[1] && bright[1] > bright[2]);
    const auto hdr = platform::TonemapKhronosPbrNeutral({4.0F, 2.0F, 1.0F}, 5.0F);
    CHECK(hdr[0] > 1.0F && hdr[0] <= 5.0F);

    BeginCanvas(2U);
    platform::SetWidescreenExtraCols(0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::Stretch));
    platform::SetSceneLighting(1, 0);
    platform::SetPostAaMode(static_cast<int>(platform::PostAaMode::None));
    DrawLightScene(true, 100, 0);
    const auto aa_off = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::SetPostAaMode(static_cast<int>(platform::PostAaMode::Cmaa2));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::Cas));
    DrawLightScene(true, 100, 0);
    const auto aa_cmaa2 = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(!aa_cmaa2.empty() && aa_cmaa2 != aa_off);
    CHECK(platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::Cmaa2Edge).pipe.Get() !=
          nullptr);
    CHECK(platform::gfx::detail::PostPass(platform::gfx::detail::PostSlot::Cmaa2Blend).pipe.Get() !=
          nullptr);
    platform::SetPostAaMode(static_cast<int>(platform::PostAaMode::None));
    platform::SetOutputFilter(static_cast<int>(platform::OutputFilter::SharpBilinear));
    platform::SetSceneLighting(0, 0);
    platform::SetAspectMode(static_cast<int>(platform::AspectMode::FourThree));
}

void CheckUltrawideBackdropWings()
{
    BeginCanvas(1U);
    constexpr int kExtraCols = 53;
    constexpr int kOutW = 320 + (2 * kExtraCols);
    platform::SetWidescreenExtraCols(kExtraCols);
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
    CHECK(frame[left_off + 2U] > 120U && frame[left_off] > 30U);
    CHECK(frame[right_off + 2U] > 120U && frame[right_off] > 30U);
    platform::SetWidescreenExtraCols(0);
}

void TestModernShadersAndSceneDepth()
{
    const FieldEnvironment prev_env = s_field_environment;
    CheckSceneDepthMrtReuse();
    CheckModernAtmosphereModes();
    CheckKhronosTonemapCmaa2AndCas();
    CheckUltrawideBackdropWings();
    s_field_environment = prev_env;
}

void TestShaderHotReloadAtomicSwap()
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3_shader_hot_reload_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    platform::SetShaderOverrideDirectory(dir);
    const std::size_t gen_before = platform::ShaderReloadGeneration();
    const platform::ShaderReloadResult ok_res = platform::ReloadShaders();
    CHECK(ok_res.ok);
    CHECK(platform::ShaderReloadGeneration() == gen_before + 1U);

    // Corrupt override SPIR-V must fail cleanly and preserve the active generation/pipelines.
    const std::filesystem::path bad_spv = dir / "psx.frag.spv";
    if (std::FILE* fp = std::fopen(bad_spv.string().c_str(), "wb"))
    {
        const std::array<std::uint8_t, 8> garbage{{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U}};
        (void)std::fwrite(garbage.data(), 1U, garbage.size(), fp);
        std::fclose(fp);
    }
    const std::size_t gen_mid = platform::ShaderReloadGeneration();
    const platform::ShaderReloadResult bad_res = platform::ReloadShaders();
    CHECK(!bad_res.ok);
    CHECK(!bad_res.error.empty());
    CHECK(platform::ShaderReloadGeneration() == gen_mid);

    platform::SetShaderOverrideDirectory({});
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
                platform::DecodePsxRegionToRgbaScalar(in.vram, 128, 64, bpp, in.clut, u0, 10, w, kH,
                                                      ref);
                platform::DecodePsxRegionToRgba(in.vram, 128, 64, bpp, in.clut, u0, 10, w, kH,
                                                simd);
                CHECK(simd == ref);
            }
        }
        std::vector<std::uint32_t> ref(std::size_t{48U} * 4U);
        std::vector<std::uint32_t> simd(std::size_t{48U} * 4U);
        platform::DecodePsxRegionToRgbaScalar(in.vram, 1020, 510, bpp, in.clut, 0, 0, 48, 4, ref);
        platform::DecodePsxRegionToRgba(in.vram, 1020, 510, bpp, in.clut, 0, 0, 48, 4, simd);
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
    CHECK(std::strcmp(platform::ActiveTexDecodeSimdName(), tier.tex_name) == 0);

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

void RunModernRenderConformanceTests()
{
    TestRenderOverridesAndCompanionPbr();
    TestBattleOcclusionRevealAndOverdraw();
    TestZLayerIsolationAndWeather();
    TestModernShadersAndSceneDepth();
    TestRuntimeSimdParity();
    TestShaderHotReloadAtomicSwap();
    TestPresentationPipeline();
}

int RunGPUConformanceTest()
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    platform::RegisterPostFilters();
    platform::RegisterTextureUpscaler();
    platform::SetHeadlessMode(true);
    if (!InitPlatform() || platform::SoftwareRendering())
    {
        if (platform::SoftwareRendering())
        {
            platform::ShutdownPlatform();
        }
        std::fprintf(stderr, "gpu_conformance_test: skipping (no GPU backend available)\n");
        constexpr int kSkipReturnCode = 77;
        return kSkipReturnCode;
    }

    ResetGraph(0);

    TestPolygonCornerSampling();
    TestSpriteAndWindowWrap();
    TestWideEffectUvs();
    TestPolygonRoundsUvToNearest();
    TestDitheringRules();
    TestMoveImageOverlapAndSetDrawEnv();
    TestScaledTargetRetry();
    TestLazyDstNxAllocation();
    TestLoadImageContentHashDedup();
    TestPs1RuleConformanceTable();
    TestHwBlendChainedExactnessForMode(1U, platform::AntiAliasMode::Off);
    TestHwBlendChainedExactnessForMode(4U, platform::AntiAliasMode::Off);
    TestHwBlendChainedExactnessForMode(4U, platform::AntiAliasMode::Msaa4x);
    TestFoldedTexturedQuad();
    TestHwBlendTexturedMixedStp();
    TestGouraudLineAndDeferredMsaa();
    TestGPUComputeUpscalersMatchCPU();
    TestGPUBusyCounters();
    RunModernRenderConformanceTests();
    platform::ShutdownPlatform();

    if (s_failures != 0)
    {
        std::fprintf(stderr, "gpu_conformance_test: %d failure(s)\n", s_failures);
        return 1;
    }
    return 0;
}
}

int main()
{
    return psx::test::RunGPUConformanceTest();
}

#endif
