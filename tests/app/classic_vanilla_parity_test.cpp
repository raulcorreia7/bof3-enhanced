#include "app/classic/config.h"
#include "base/fs.h"
#include "base/hash.h"
#include "base/os.h"
#include "console/gpu/video.h"
#include "console/memcard.h"
#include "console/pad_bits.h"
#include "console/spu/resampler.h"

#include "platform/classic/audio/audio_out.h"
#include "platform/classic/input/pad_input.h"
#include "platform/classic/video/video.h"
#include "platform/classic/window/host.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define CHECK(expr) ::classic_parity::Check((expr), #expr, __FILE__, __LINE__)

namespace classic_parity
{
namespace
{

int g_failures = 0;

constexpr std::uint16_t kStpBit = 0x8000U;
constexpr std::uint16_t kRgb5Mask = 0x1FU;
constexpr unsigned kGreenShift5 = 5U;
constexpr unsigned kBlueShift5 = 10U;
constexpr unsigned kGreenShift8 = 8U;
constexpr unsigned kBlueShift8 = 16U;
constexpr unsigned kOpShift = 24U;
constexpr unsigned kCoordShiftY = 16U;
constexpr unsigned kClutShiftY = 6U;
constexpr unsigned kTpageShiftY = 4U;
constexpr unsigned kTpageShiftSemi = 5U;
constexpr unsigned kTpageShiftBpp = 7U;
constexpr unsigned kCoordMask = 0xFFFFU;
constexpr unsigned kByteMask = 0xFFU;
constexpr unsigned kNibbleShift = 4U;
constexpr unsigned kXPageStep = 64U;
constexpr unsigned kXClutStep = 16U;

constexpr std::size_t kHeaderFrame = 0U;
constexpr std::size_t kTestSectorFrame = 63U;
constexpr std::size_t kBrokenFrameBegin = 16U;
constexpr std::size_t kBrokenFrameEnd = 36U;
constexpr int kSlotOne = 1;
constexpr int kInvalidSlotHigh = 16;

constexpr std::int16_t kVramW = static_cast<std::int16_t>(psx::kCanonicalVramWidth);
constexpr std::int16_t kVramH = static_cast<std::int16_t>(psx::kCanonicalVramHeight);
constexpr std::size_t kVramPixels = psx::kCanonicalVramWidth * psx::kCanonicalVramHeight;

constexpr std::int16_t kClut4X = 0;
constexpr std::int16_t kClut4Y = 256;
constexpr std::int16_t kClut8X = 0;
constexpr std::int16_t kClut8Y = 257;
constexpr std::int16_t kTex4X = 512;
constexpr std::int16_t kTex4Y = 0;
constexpr std::int16_t kTex8X = 576;
constexpr std::int16_t kTex8Y = 0;
constexpr std::int16_t kTex15X = 640;
constexpr std::int16_t kTex15Y = 0;
constexpr std::int16_t kTexTile = 16;
constexpr std::size_t kTex15Side = 16U;
constexpr std::size_t kClut4Count = 16U;
constexpr std::size_t kClut8Count = 256U;

constexpr std::uint32_t kCmdPolyTexturedQuadRaw = 0x2DU;
constexpr std::uint32_t kCmdPolyTexturedQuadSemiRaw = 0x2FU;
constexpr std::uint32_t kCmdPolyShadedTri = 0x30U;
constexpr std::uint32_t kCmdRectVar = 0x60U;
constexpr std::uint32_t kCmdRectPixel = 0x68U;
constexpr std::uint32_t kCmdPolyDepth4 = 0U;
constexpr std::uint32_t kCmdPolyDepth8 = 1U;
constexpr std::uint32_t kCmdPolyDepth15 = 2U;

constexpr std::uint32_t kNeutralTintRgb = 0x808080U;
constexpr std::uint32_t kFullBright = 31U;
constexpr std::uint32_t kMidChannel = 16U;
constexpr std::uint32_t kLowChannel = 8U;

constexpr std::uint32_t kAudioRate = 48000U;
constexpr std::uint32_t kAudioPeriod = 512U;
constexpr std::size_t kAudioPushFrames = 1024U;
constexpr std::size_t kAudioPullFrames = 512U;
constexpr std::uint32_t kWaveFreqStep = 257U;
constexpr std::uint32_t kWaveMask = 0x3FFFU;
constexpr int kWaveBias = 0x2000;
constexpr float kAnalogThreshold = 0.75F;

constexpr int kRoundTripX = 320;
constexpr int kRoundTripY = 300;
constexpr int kRoundTripW = 8;
constexpr int kRoundTripH = 4;
constexpr int kMoveDstX = 336;
constexpr int kMoveDstY = 300;
constexpr int kPixelParityX = 350;
constexpr int kPixelParityY = 300;
constexpr std::uint8_t kPixelR = 0xF8U;
constexpr std::uint8_t kPixelG = 0x16U;
constexpr std::uint8_t kPixelB = 0x60U;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
}

constexpr std::uint16_t Rgb555(unsigned r5, unsigned g5, unsigned b5, bool stp = false) noexcept
{
    return static_cast<std::uint16_t>((r5 & kRgb5Mask) | ((g5 & kRgb5Mask) << kGreenShift5) |
                                      ((b5 & kRgb5Mask) << kBlueShift5) | (stp ? kStpBit : 0U));
}

constexpr std::uint32_t PackXy(int x, int y) noexcept
{
    return (static_cast<std::uint32_t>(x) & kCoordMask) |
           ((static_cast<std::uint32_t>(y) & kCoordMask) << kCoordShiftY);
}

constexpr std::uint32_t PackRgb(unsigned r, unsigned g, unsigned b) noexcept
{
    return (r & kByteMask) | ((g & kByteMask) << kGreenShift8) | ((b & kByteMask) << kBlueShift8);
}

constexpr std::uint32_t PackUv(unsigned u, unsigned v, std::uint16_t attr) noexcept
{
    return (u & kByteMask) | ((v & kByteMask) << kGreenShift8) |
           (static_cast<std::uint32_t>(attr) << kCoordShiftY);
}

constexpr std::uint16_t MakeClut(int x, int y) noexcept
{
    return static_cast<std::uint16_t>((static_cast<unsigned>(x) / kXClutStep) |
                                      (static_cast<unsigned>(y) << kClutShiftY));
}

constexpr std::uint16_t MakeTpage(int x, int y, unsigned semi, unsigned bpp) noexcept
{
    return static_cast<std::uint16_t>((static_cast<unsigned>(x) / kXPageStep) |
                                      ((y != 0 ? 1U : 0U) << kTpageShiftY) |
                                      (semi << kTpageShiftSemi) | (bpp << kTpageShiftBpp));
}

constexpr std::uint32_t MakeCmd(std::uint32_t op, std::uint32_t rgb = 0U) noexcept
{
    return (op << kOpShift) | (rgb & 0x00FFFFFFU);
}

bool FrameChecksumValid(std::span<const std::uint8_t> card, std::size_t frame)
{
    const auto slice = card.subspan(frame * psx::kMemCardFrameSize, psx::kMemCardFrameSize);
    const std::span<const std::uint8_t, psx::kMemCardFrameSize> fixed(slice.data(),
                                                                      psx::kMemCardFrameSize);
    return slice[psx::kMemCardFrameSize - 1U] == psx::MemCardFrameChecksum(fixed);
}

void CheckMemCardGoldenFiles(std::span<const std::uint8_t> blank,
                             std::span<const std::uint8_t> one_slot)
{
    const char* golden_env = core::GetEnv("BOF3_GOLDEN_DIR");
    if (golden_env == nullptr || golden_env[0] == '\0')
    {
        return;
    }
    const std::filesystem::path dir(golden_env);
    const auto blank_expected = core::ReadFileBytes(dir / "memcard_blank.mcr");
    const auto one_slot_expected = core::ReadFileBytes(dir / "memcard_one_slot.mcr");
    CHECK(blank_expected.has_value());
    CHECK(one_slot_expected.has_value());
    if (blank_expected.has_value())
    {
        CHECK(std::ranges::equal(blank, *blank_expected));
    }
    if (one_slot_expected.has_value())
    {
        CHECK(std::ranges::equal(one_slot, *one_slot_expected));
    }
}

void TestMemoryCardParityAndGolden()
{
    std::vector<std::uint8_t> blank;
    psx::FormatBlankMemCard(blank);
    CHECK(blank.size() == psx::kMemCardSize);
    CHECK(psx::IsMemCardImage(blank));
    CHECK(blank[0] == 'M' && blank[1] == 'C');
    CHECK(FrameChecksumValid(blank, kHeaderFrame));
    CHECK(FrameChecksumValid(blank, kTestSectorFrame));
    for (std::size_t frame = 1U; frame <= psx::kMemCardSlotCount; ++frame)
    {
        CHECK(FrameChecksumValid(blank, frame));
    }
    for (std::size_t frame = kBrokenFrameBegin; frame < kBrokenFrameEnd; ++frame)
    {
        CHECK(FrameChecksumValid(blank, frame));
    }
    CHECK(!psx::IsMemCardSlotOccupied(blank, kSlotOne));
    CHECK(psx::CanWriteSingleBlockSlot(blank, kSlotOne));
    CHECK(!psx::IsMemCardSlotOccupied(blank, 0));
    CHECK(!psx::CanWriteSingleBlockSlot(blank, kInvalidSlotHigh));

    std::vector<std::uint8_t> one_slot = blank;
    constexpr std::string_view kSaveName = "BASLUS-00422TEST";
    psx::WriteMemCardSlotEntry(one_slot, kSlotOne, kSaveName);
    CHECK(psx::IsMemCardSlotOccupied(one_slot, kSlotOne));
    CHECK(psx::CanWriteSingleBlockSlot(one_slot, kSlotOne));
    CHECK(psx::ReadMemCardSlotFilename(one_slot, kSlotOne) == kSaveName);
    CHECK(FrameChecksumValid(one_slot, kSlotOne));
    CHECK(!psx::IsMemCardSlotOccupied(one_slot, 2));

    std::vector<std::uint8_t> bad_magic = blank;
    bad_magic[0] = 'X';
    CHECK(!psx::IsMemCardImage(bad_magic));
    const std::array<std::uint8_t, 4> short_buf{'M', 'C', 0U, 0U};
    CHECK(!psx::IsMemCardImage(short_buf));

    std::vector<std::uint8_t> bad_checksum = one_slot;
    bad_checksum[(kSlotOne * psx::kMemCardFrameSize) + 2U] ^= 0x5AU;
    CHECK(!FrameChecksumValid(bad_checksum, kSlotOne));

    CheckMemCardGoldenFiles(blank, one_slot);
}

void UploadPixels(psx::IVideo& video, psx::VideoRect rect, std::span<const std::uint16_t> pixels)
{
    std::vector<std::uint32_t> words((pixels.size() + 1U) / 2U, 0U);
    std::memcpy(words.data(), pixels.data(), pixels.size() * sizeof(std::uint16_t));
    video.LoadImage(rect, words.data());
}

std::vector<std::uint16_t> ReadPixels(psx::IVideo& video, psx::VideoRect rect)
{
    const auto count = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
    std::vector<std::uint32_t> words((count + 1U) / 2U, 0U);
    video.StoreImage(rect, words.data());
    std::vector<std::uint16_t> out(count, 0U);
    std::memcpy(out.data(), words.data(), count * sizeof(std::uint16_t));
    return out;
}

std::uint64_t HashFullVram(psx::IVideo& video)
{
    std::vector<std::uint32_t> words(kVramPixels / 2U, 0U);
    video.StoreImage({0, 0, kVramW, kVramH}, words.data());
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(words.data()),
                                              words.size() * sizeof(std::uint32_t));
    return core::Fnv1a64(bytes);
}

void UploadTestCluts(psx::IVideo& video)
{
    std::array<std::uint16_t, kClut4Count> clut4{};
    for (std::size_t i = 0U; i < kClut4Count; ++i)
    {
        clut4[i] = Rgb555(static_cast<unsigned>(i * 2U),
                          static_cast<unsigned>((kClut4Count - 1U - i) * 2U), kMidChannel);
    }
    clut4[0] = 0U;
    UploadPixels(video, {kClut4X, kClut4Y, static_cast<std::int16_t>(kClut4Count), 1}, clut4);

    std::array<std::uint16_t, kClut8Count> clut8{};
    for (std::size_t i = 0U; i < kClut8Count; ++i)
    {
        clut8[i] = Rgb555(static_cast<unsigned>(i & kRgb5Mask),
                          static_cast<unsigned>((i >> 3U) & kRgb5Mask),
                          static_cast<unsigned>((i >> 2U) & kRgb5Mask));
    }
    clut8[0] = 0U;
    UploadPixels(video, {kClut8X, kClut8Y, static_cast<std::int16_t>(kClut8Count), 1}, clut8);
}

void UploadTestTexturesAndCluts(psx::IVideo& video)
{
    UploadTestCluts(video);

    std::array<std::uint16_t, (kTex15Side * kTex15Side) / 4U> tex4{};
    for (std::size_t i = 0U; i < tex4.size(); ++i)
    {
        const auto n0 = static_cast<unsigned>(((i * 4U) + 1U) % kClut4Count);
        const auto n1 = static_cast<unsigned>(((i * 4U) + 2U) % kClut4Count);
        tex4[i] = static_cast<std::uint16_t>(n0 | (n1 << kNibbleShift) |
                                             (n0 << (kNibbleShift * 2U)) |
                                             (n1 << (kNibbleShift * 3U)));
    }
    UploadPixels(video, {kTex4X, kTex4Y, kTexTile / 4, kTexTile}, tex4);

    std::array<std::uint16_t, (kTex15Side * kTex15Side) / 2U> tex8{};
    for (std::size_t i = 0U; i < tex8.size(); ++i)
    {
        const auto b0 = static_cast<unsigned>(((i * 2U) + 17U) & kByteMask);
        const auto b1 = static_cast<unsigned>(((i * 2U) + 53U) & kByteMask);
        tex8[i] = static_cast<std::uint16_t>(b0 | (b1 << kGreenShift8));
    }
    UploadPixels(video, {kTex8X, kTex8Y, kTexTile / 2, kTexTile}, tex8);

    std::array<std::uint16_t, kTex15Side * kTex15Side> tex15{};
    for (std::size_t y = 0U; y < kTex15Side; ++y)
    {
        for (std::size_t x = 0U; x < kTex15Side; ++x)
        {
            tex15[(y * kTex15Side) + x] =
                Rgb555(static_cast<unsigned>(x * 2U), static_cast<unsigned>(y * 2U), kFullBright,
                       true);
        }
    }
    UploadPixels(video, {kTex15X, kTex15Y, kTexTile, kTexTile}, tex15);
}

void EmitTexturedQuad(psx::IVideo& video, int x, int y, std::uint32_t op, std::uint16_t clut,
                      std::uint16_t tpage)
{
    constexpr int kSize = 16;
    const std::array<std::uint32_t, 9> quad{
        MakeCmd(op, kNeutralTintRgb),
        PackXy(x, y),
        PackUv(0U, 0U, clut),
        PackXy(x + kSize, y),
        PackUv(kSize - 1U, 0U, tpage),
        PackXy(x, y + kSize),
        PackUv(0U, kSize - 1U, 0U),
        PackXy(x + kSize, y + kSize),
        PackUv(kSize - 1U, kSize - 1U, 0U),
    };
    CHECK(video.PushPrim(quad.data(), static_cast<int>(quad.size())) ==
          static_cast<int>(quad.size()));
}

void EmitSolidRect(psx::IVideo& video, int x, int y, int w, int h, unsigned r, unsigned g,
                   unsigned b)
{
    const std::array<std::uint32_t, 3> rect{
        MakeCmd(kCmdRectVar, PackRgb(r, g, b)),
        PackXy(x, y),
        PackXy(w, h),
    };
    CHECK(video.PushPrim(rect.data(), static_cast<int>(rect.size())) ==
          static_cast<int>(rect.size()));
}

void ReplayGpuParityScene(psx::IVideo& video)
{
    video.HardReset();
    video.SetAreaStart(0, 0);
    video.SetAreaEnd(kVramW - 1, kVramH - 1);
    video.SetOffset(0, 0);
    video.SetMask(0, 0);
    UploadTestTexturesAndCluts(video);

    EmitSolidRect(video, 8, 8, 32, 24, 0x20U, 0x60U, 0xC0U);

    constexpr std::array<std::uint32_t, 6> kGouraudTri{
        MakeCmd(kCmdPolyShadedTri, PackRgb(0xF8U, 0x00U, 0x00U)),
        PackXy(48, 8),
        PackRgb(0x00U, 0xF8U, 0x00U),
        PackXy(96, 16),
        PackRgb(0x00U, 0x00U, 0xF8U),
        PackXy(64, 56),
    };
    CHECK(video.PushPrim(kGouraudTri.data(), static_cast<int>(kGouraudTri.size())) ==
          static_cast<int>(kGouraudTri.size()));

    EmitTexturedQuad(video, 120, 8, kCmdPolyTexturedQuadRaw, MakeClut(kClut4X, kClut4Y),
                     MakeTpage(kTex4X, kTex4Y, 0U, kCmdPolyDepth4));
    EmitTexturedQuad(video, 152, 8, kCmdPolyTexturedQuadRaw, MakeClut(kClut8X, kClut8Y),
                     MakeTpage(kTex8X, kTex8Y, 0U, kCmdPolyDepth8));
    EmitTexturedQuad(video, 184, 8, kCmdPolyTexturedQuadRaw, 0U,
                     MakeTpage(kTex15X, kTex15Y, 0U, kCmdPolyDepth15));

    constexpr int kAbrBaseX = 8;
    constexpr int kAbrBaseY = 96;
    constexpr int kAbrStride = 24;
    for (unsigned mode = 0U; mode < 4U; ++mode)
    {
        const int bx = kAbrBaseX + (static_cast<int>(mode) * kAbrStride);
        EmitSolidRect(video, bx, kAbrBaseY, kTexTile, kTexTile, 0x80U, 0x40U, 0x20U);
        EmitTexturedQuad(video, bx, kAbrBaseY, kCmdPolyTexturedQuadSemiRaw, 0U,
                         MakeTpage(kTex15X, kTex15Y, mode, kCmdPolyDepth15));
    }
}

void TestLoadMoveStoreAndHeadlessParity()
{
    auto sw = classic_host::CreateSoftwareVideo(nullptr);
    auto headless = psx::MakeHeadlessVideo();
    CHECK(sw != nullptr && headless != nullptr);
    if (!sw || !headless)
    {
        return;
    }
    sw->HardReset();
    headless->HardReset();

    std::array<std::uint16_t, static_cast<std::size_t>(kRoundTripW * kRoundTripH)> pattern{};
    for (std::size_t i = 0U; i < pattern.size(); ++i)
    {
        pattern[i] = Rgb555(static_cast<unsigned>((i * 3U) & kRgb5Mask),
                            static_cast<unsigned>((i + kLowChannel) & kRgb5Mask),
                            static_cast<unsigned>(kFullBright - (i & kRgb5Mask)));
    }
    const psx::VideoRect src{kRoundTripX, kRoundTripY, kRoundTripW, kRoundTripH};
    const psx::VideoRect dst{kMoveDstX, kMoveDstY, kRoundTripW, kRoundTripH};
    UploadPixels(*sw, src, pattern);
    UploadPixels(*headless, src, pattern);
    CHECK(ReadPixels(*sw, src) == ReadPixels(*headless, src));
    CHECK(std::ranges::equal(ReadPixels(*sw, src), pattern));

    sw->MoveImage(src, static_cast<unsigned>(kMoveDstX), static_cast<unsigned>(kMoveDstY));
    headless->MoveImage(src, static_cast<unsigned>(kMoveDstX), static_cast<unsigned>(kMoveDstY));
    CHECK(ReadPixels(*sw, dst) == ReadPixels(*headless, dst));
    CHECK(std::ranges::equal(ReadPixels(*sw, dst), pattern));

    sw->SetAreaStart(kPixelParityX, kPixelParityY);
    sw->SetAreaEnd(kPixelParityX, kPixelParityY);
    headless->SetAreaStart(kPixelParityX, kPixelParityY);
    headless->SetAreaEnd(kPixelParityX, kPixelParityY);
    const std::array<std::uint32_t, 2> px_prim{
        MakeCmd(kCmdRectPixel, PackRgb(kPixelR, kPixelG, kPixelB)),
        PackXy(kPixelParityX, kPixelParityY),
    };
    CHECK(sw->PushPrim(px_prim.data(), 2) == 2);
    CHECK(headless->PushPrim(px_prim.data(), 2) == 2);
    CHECK(ReadPixels(*sw, {kPixelParityX, kPixelParityY, 1, 1}) ==
          ReadPixels(*headless, {kPixelParityX, kPixelParityY, 1, 1}));
}

void TestAbrModesDistinct(psx::IVideo& video)
{
    constexpr int kSampleX = 16;
    constexpr int kSampleY = 104;
    constexpr int kAbrStride = 24;
    std::array<std::uint16_t, 4> samples{};
    for (std::size_t mode = 0U; mode < samples.size(); ++mode)
    {
        const auto x = static_cast<std::int16_t>(kSampleX + (static_cast<int>(mode) * kAbrStride));
        const auto px = ReadPixels(video, {x, kSampleY, 1, 1});
        samples[mode] = px[0];
    }
    for (std::size_t i = 0U; i < samples.size(); ++i)
    {
        for (std::size_t j = i + 1U; j < samples.size(); ++j)
        {
            CHECK(samples[i] != samples[j]);
        }
    }
}

void TestGpuRasterizerAndVramDeterminism()
{
    auto first = classic_host::CreateSoftwareVideo(nullptr);
    auto second = classic_host::CreateSoftwareVideo(nullptr);
    CHECK(first != nullptr && second != nullptr);
    if (!first || !second)
    {
        return;
    }

    ReplayGpuParityScene(*first);
    ReplayGpuParityScene(*second);
    const std::uint64_t hash_first = HashFullVram(*first);
    const std::uint64_t hash_second = HashFullVram(*second);
    CHECK(hash_first != core::kFnv1a64OffsetBasis);
    CHECK(hash_first == hash_second);
    TestAbrModesDistinct(*first);

    classic_host::SetPreferredRenderer("software");
    const bool ready = classic_host::InitHostPlatform();
    CHECK(ready);
    if (ready)
    {
        auto& active = classic_host::HostVideo();
        CHECK(psx::ActiveVideo() == &active);
        ReplayGpuParityScene(active);
        const std::uint64_t hash_active = HashFullVram(active);
        CHECK(hash_active == hash_first);
        std::printf("parity vram fnv1a64: %016llx (replay1=%016llx replay2=%016llx active=%016llx)\n",
                    static_cast<unsigned long long>(hash_first),
                    static_cast<unsigned long long>(hash_first),
                    static_cast<unsigned long long>(hash_second),
                    static_cast<unsigned long long>(hash_active));
    }
    classic_host::ShutdownHostPlatform();
    CHECK(psx::ActiveVideo() == nullptr);
}

std::vector<std::int16_t> RunDeterministicResampler()
{
    psx::AudioRingResampler resampler;
    resampler.Configure(kAudioRate, kAudioPeriod);
    const std::size_t push_frames =
        std::max<std::size_t>(kAudioPushFrames, resampler.TargetFillFrames());
    std::vector<std::int16_t> input(push_frames * 2U, 0);
    for (std::size_t i = 0U; i < push_frames; ++i)
    {
        const auto s = static_cast<std::int16_t>(
            static_cast<int>((static_cast<std::uint32_t>(i) * kWaveFreqStep) & kWaveMask) -
            kWaveBias);
        input[i * 2U] = s;
        input[(i * 2U) + 1U] = static_cast<std::int16_t>(-s);
    }
    const auto push_count = static_cast<std::uint32_t>(push_frames);
    CHECK(resampler.Push(input.data(), push_count) == push_count);
    std::vector<std::int16_t> output(kAudioPullFrames * 2U, 0);
    resampler.ReserveCallbackFrames(static_cast<std::uint32_t>(kAudioPullFrames));
    resampler.Pull(output.data(), static_cast<std::uint32_t>(kAudioPullFrames), false, 1.0F);
    CHECK(resampler.Stats().underruns == 0U);
    CHECK(resampler.Stats().overflows == 0U);
    return output;
}

void CheckSingleButtonMap(psx::PadToken token, std::uint16_t expected_bit)
{
    psx::PadDeviceState state{};
    state.buttons[static_cast<std::size_t>(token)] = true;
    CHECK(classic_host::PadStateToDigital(state) == expected_bit);
}

void TestAudioAndInputContract()
{
    classic_host::AudioOut audio;
    CHECK(!audio.IsOutputMuted());
    CHECK(!audio.IsLowPassEnabled());

    const auto pcm_a = RunDeterministicResampler();
    const auto pcm_b = RunDeterministicResampler();
    CHECK(pcm_a == pcm_b);
    CHECK(std::ranges::any_of(pcm_a, [](std::int16_t sample) { return sample != 0; }));

    const psx::PadDeviceState empty{};
    CHECK(classic_host::PadStateToDigital(empty) == 0U);

    constexpr std::array<std::pair<psx::PadToken, std::uint16_t>, 12> kButtonMap{{
        {psx::PadToken::DpadUp, psx::PadBit::kUp},
        {psx::PadToken::DpadDown, psx::PadBit::kDown},
        {psx::PadToken::DpadLeft, psx::PadBit::kLeft},
        {psx::PadToken::DpadRight, psx::PadBit::kRight},
        {psx::PadToken::South, psx::PadBit::kCross},
        {psx::PadToken::East, psx::PadBit::kCircle},
        {psx::PadToken::West, psx::PadBit::kSquare},
        {psx::PadToken::North, psx::PadBit::kTriangle},
        {psx::PadToken::LeftShoulder, psx::PadBit::kL1},
        {psx::PadToken::RightShoulder, psx::PadBit::kR1},
        {psx::PadToken::Start, psx::PadBit::kStart},
        {psx::PadToken::Back, psx::PadBit::kSelect},
    }};
    psx::PadDeviceState all_state{};
    std::uint16_t expected_all = 0U;
    for (const auto& [tok, bit] : kButtonMap)
    {
        CheckSingleButtonMap(tok, bit);
        all_state.buttons[static_cast<std::size_t>(tok)] = true;
        expected_all = static_cast<std::uint16_t>(expected_all | bit);
    }

    psx::PadDeviceState triggers{};
    triggers.left_trigger = kAnalogThreshold;
    CHECK(classic_host::PadStateToDigital(triggers) == psx::PadBit::kL2);
    triggers = {};
    triggers.right_trigger = kAnalogThreshold;
    CHECK(classic_host::PadStateToDigital(triggers) == psx::PadBit::kR2);

    all_state.left_trigger = kAnalogThreshold;
    all_state.right_trigger = kAnalogThreshold;
    expected_all = static_cast<std::uint16_t>(expected_all | psx::PadBit::kL2 | psx::PadBit::kR2);
    CHECK(classic_host::PadStateToDigital(all_state) == expected_all);
    CHECK(psx::PadBit::FromPsyqMask(psx::PadBit::ToPsyqMask(expected_all)) == expected_all);
}

void CheckCliRendererOption(std::string_view flag, std::string_view expected)
{
    std::string arg0 = "bof3-classic";
    std::string arg1(flag);
    std::array<char*, 2> argv{arg0.data(), arg1.data()};
    const classic::Options opts = classic::ParseOptions(2, argv.data());
    CHECK(!opts.invalid && opts.renderer == expected);
}

void TestCliRendererContract()
{
    CheckCliRendererOption("--renderer=software", "software");
    CheckCliRendererOption("--renderer=vulkan", "vulkan");
    CheckCliRendererOption("--renderer=auto", "auto");
    CheckCliRendererOption("--software", "software");
    CheckCliRendererOption("--vulkan", "vulkan");

    CHECK(classic::ResolveRenderer("software", "vulkan", "auto") == "software");
    CHECK(classic::ResolveRenderer("", "vulkan", "software") == "vulkan");
    CHECK(classic::ResolveRenderer("", "", "software") == "software");
    CHECK(classic::ResolveRenderer("", "", "") == "auto");

    std::string arg0 = "bof3-classic";
    for (const std::string_view rejected :
         {"--vanilla", "--config", "--headless", "--renderer=opengl"})
    {
        std::string arg1(rejected);
        std::array<char*, 2> argv{arg0.data(), arg1.data()};
        CHECK(classic::ParseOptions(2, argv.data()).invalid);
    }
}

} // namespace
} // namespace classic_parity

int main()
{
    classic_parity::TestMemoryCardParityAndGolden();
    classic_parity::TestLoadMoveStoreAndHeadlessParity();
    classic_parity::TestGpuRasterizerAndVramDeterminism();
    classic_parity::TestAudioAndInputContract();
    classic_parity::TestCliRendererContract();
    return classic_parity::g_failures == 0 ? 0 : 1;
}
