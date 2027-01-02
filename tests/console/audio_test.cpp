#include "../test_util.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd_xa.h"
#include "compat/psx/cdrom/xa_decoder.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/spu/audio.h"
#include "compat/psx/spu/resampler.h"
#include "compat/psx/spu/spu.h"
#include "compat/psx/spu/spu_internal.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/math.h"
#include "engine/platform/os/cpu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <doctest.h>
#include <numbers>
#include <span>
#include <vector>

void MasterStudioOutput(std::span<float> stereo, std::span<float, 192U> history,
                        std::uint32_t rate) noexcept;

namespace psx::test
{
namespace
{

constexpr std::uint32_t kVoiceStride = 0x10U;
constexpr std::uint32_t kRegRevVolL = 0x184U;
constexpr std::uint32_t kRegRevVolR = 0x186U;
constexpr std::uint32_t kRegKeyOnLo = 0x188U;
constexpr std::uint32_t kRegKeyOffLo = 0x18CU;
constexpr std::uint32_t kRegPmonLo = 0x190U;
constexpr std::uint32_t kRegNonLo = 0x194U;
constexpr std::uint32_t kRegEonLo = 0x198U;
constexpr std::uint32_t kRegEndxLo = 0x19CU;
constexpr std::uint32_t kRegRevBase = 0x1A2U;
constexpr std::uint32_t kRegSPUCnt = 0x1AAU;
constexpr std::uint32_t kRegMainVolL = 0x180U;
constexpr std::uint32_t kRegMainVolCurL = 0x1B8U;
constexpr std::uint32_t kRegRevStart = 0x1C0U;

std::array<std::uint8_t, 16> MakeAdpcmBlock(std::uint8_t shift_filter, std::uint8_t flags,
                                            std::uint8_t nibble_byte)
{
    std::array<std::uint8_t, 16> blk{};
    blk[0] = shift_filter;
    blk[1] = flags;
    std::memset(&blk[2], nibble_byte, 14U);
    return blk;
}

void SetupBasicVoice(SPU& spu, std::uint32_t voice, std::uint32_t addr, std::uint16_t pitch,
                     std::uint16_t adsr1, std::uint16_t adsr2)
{
    const std::uint32_t base = voice * kVoiceStride;
    spu.WriteReg(base + 0x00U, 0x3FFFU);
    spu.WriteReg(base + 0x02U, 0x3FFFU);
    spu.WriteReg(base + 0x04U, pitch);
    spu.WriteReg(base + 0x06U, static_cast<std::uint16_t>(addr >> 3U));
    spu.WriteReg(base + 0x08U, adsr1);
    spu.WriteReg(base + 0x0AU, adsr2);
    spu.WriteReg(base + 0x0EU, static_cast<std::uint16_t>(addr >> 3U));
}

std::array<std::int16_t, 128> RenderSingleBlockVoice(std::uint8_t shift_filter,
                                                     std::uint8_t nibble_byte)
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    const auto blk = MakeAdpcmBlock(shift_filter, 0x03U, nibble_byte);
    spu.MemWrite(0x1000U, blk.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 128> out{};
    spu.PullSamples(out.data(), 64, nullptr);
    return out;
}

void TestSPUAdpcmGoldenAndFullBlock()
{
    // Reserved shift 13..15 -> 9; reserved filter 5..15 -> 0.
    const auto out_s15 = RenderSingleBlockVoice(0x0FU, 0x44U);
    const auto out_s9 = RenderSingleBlockVoice(0x09U, 0x44U);
    CHECK(out_s15 == out_s9);
    CHECK(std::ranges::any_of(out_s15, [](std::int16_t s) { return s != 0; }));
    CHECK(RenderSingleBlockVoice(0x74U, 0x22U) == RenderSingleBlockVoice(0x04U, 0x22U));

    // Full 28-sample end-block completion (no chop-off at sample 20!).
    auto spu_end_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu_end = *spu_end_owner;
    spu_end.Init();
    const auto blk_end = MakeAdpcmBlock(0x04U, 0x01U, 0x44U);
    spu_end.MemWrite(0x2000U, blk_end.data(), 16U);
    SetupBasicVoice(spu_end, 0U, 0x2000U, 0x1000U, 0x00FFU, 0x0000U);
    spu_end.WriteReg(kRegKeyOnLo, 1U);
    spu_end.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 80> end_out{};
    spu_end.PullSamples(end_out.data(), 40, nullptr);
    CHECK(end_out[std::size_t{24U} * 2U] != 0);
    CHECK(end_out[std::size_t{26U} * 2U] != 0);
    CHECK(end_out[std::size_t{32U} * 2U] == 0);
    CHECK(spu_end.ActiveVoiceCount() == 0U);
    CHECK((spu_end.ReadReg(kRegEndxLo) & 1U) != 0U);
}

void TestSPUGaussAndPitchClamp()
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    const auto dc = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    spu.MemWrite(0x1000U, dc.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1234U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 128> pcm{};
    spu.PullSamples(pcm.data(), 64, nullptr);
    for (std::size_t i = 10U; i < 64U; ++i)
    {
        CHECK(std::abs(static_cast<int>(pcm[i * 2U]) - 1024) <= 12);
    }

    auto spu_hi_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu_hi = *spu_hi_owner;
    auto spu_max_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu_max = *spu_max_owner;
    spu_hi.Init();
    spu_max.Init();
    const auto ramp = MakeAdpcmBlock(0x14U, 0x03U, 0x12U);
    spu_hi.MemWrite(0x1000U, ramp.data(), 16U);
    spu_max.MemWrite(0x1000U, ramp.data(), 16U);
    SetupBasicVoice(spu_hi, 0U, 0x1000U, 0xFFFFU, 0x00FFU, 0x0000U);
    SetupBasicVoice(spu_max, 0U, 0x1000U, 0x4000U, 0x00FFU, 0x0000U);
    spu_hi.WriteReg(kRegKeyOnLo, 1U);
    spu_max.WriteReg(kRegKeyOnLo, 1U);
    spu_hi.WriteReg(0x0CU, 0x7FFFU);
    spu_max.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 64> o1{};
    std::array<std::int16_t, 64> o2{};
    spu_hi.PullSamples(o1.data(), 32, nullptr);
    spu_max.PullSamples(o2.data(), 32, nullptr);
    CHECK(o1 == o2);
}

void TestSPUAdsrCurve()
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    const auto dc = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    spu.MemWrite(0x1000U, dc.data(), 16U);
    const std::uint16_t adsr1 = 0x8000U | (8U << 10U) | (4U << 4U) | 7U;
    const std::uint16_t adsr2 = 0x0026U;
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1000U, adsr1, adsr2);
    spu.WriteReg(kRegKeyOnLo, 1U);
    std::array<std::int16_t, 512> scratch{};
    spu.PullSamples(scratch.data(), 256, nullptr);
    const std::uint16_t env = spu.ReadReg(0x0CU);
    CHECK((env > 0U && env <= 0x7FFFU));

    spu.WriteReg(kRegKeyOffLo, 1U);
    for (int b = 0; b < 32; ++b)
    {
        spu.PullSamples(scratch.data(), 256, nullptr);
        CHECK(static_cast<std::int16_t>(spu.ReadReg(0x0CU)) >= 0);
    }
    CHECK(spu.ReadReg(0x0CU) == 0U);
    CHECK(spu.ActiveVoiceCount() == 0U);
}

void TestSPUNoisePmonSweep()
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    const auto osc = MakeAdpcmBlock(0x02U, 0x03U, 0x79U);
    spu.MemWrite(0x1100U, osc.data(), 16U);
    std::array<std::int16_t, 512> scratch{};

    SetupBasicVoice(spu, 0U, 0x1100U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegSPUCnt, 0xC001U | (15U << 10U));
    spu.WriteReg(kRegNonLo, 1U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    spu.PullSamples(scratch.data(), 128, nullptr);
    int noise_changes = 0;
    for (std::size_t i = 2U; i < 256U; i += 2U)
    {
        if (scratch[i] != scratch[i - 2U])
        {
            ++noise_changes;
        }
    }
    CHECK(noise_changes > 16);

    spu.WriteReg(kRegNonLo, 0U);
    SetupBasicVoice(spu, 1U, 0x1100U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegPmonLo, 0x0003U);
    spu.WriteReg(kRegKeyOnLo, 0x0003U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    spu.WriteReg(0x1CU, 0x7FFFU);
    spu.PullSamples(scratch.data(), 128, nullptr);
    CHECK(std::ranges::any_of(scratch, [](std::int16_t s) { return s != 0; }));

    spu.WriteReg(kRegMainVolL, 0xA010U);
    const std::uint16_t cur_before = spu.ReadReg(kRegMainVolCurL);
    spu.PullSamples(scratch.data(), 256, nullptr);
    CHECK(spu.ReadReg(kRegMainVolCurL) < cur_before);
}

void ConfigureRoomReverb(SPU& spu, std::uint16_t base_reg)
{
    static constexpr std::array<std::uint16_t, 32> kRoomRegs = {
        0x007DU, 0x005BU, 0x6D80U, 0x54B8U, 0xBED0U, 0x0000U, 0x0000U, 0xBA80U,
        0x5800U, 0x5300U, 0x04D6U, 0x0333U, 0x03F0U, 0x0227U, 0x0374U, 0x01EFU,
        0x0334U, 0x01B5U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x0000U, 0x01B4U, 0x0136U, 0x00B8U, 0x005CU, 0x8000U, 0x8000U,
    };
    for (std::size_t i = 0U; i < kRoomRegs.size(); ++i)
    {
        spu.WriteReg(kRegRevStart + static_cast<std::uint32_t>(i * 2U), kRoomRegs[i]);
    }
    spu.WriteReg(kRegRevBase, base_reg);
    spu.WriteReg(kRegRevVolL, 0x4000U);
    spu.WriteReg(kRegRevVolR, 0x4000U);
    spu.WriteReg(kRegSPUCnt, 0xC081U);
    spu.WriteReg(kRegEonLo, 1U);
}

void TestSPUReverbWrapAndSnapshot()
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    constexpr std::uint16_t kRoomBaseReg = 0xFB28U;
    constexpr std::uint32_t kRoomBaseBytes = static_cast<std::uint32_t>(kRoomBaseReg) << 3U;
    constexpr std::uint32_t kSentinelStart = 0x70000U;
    constexpr std::uint8_t kSentinel = 0xA5U;
    std::memset(spu.Ram() + kSentinelStart, kSentinel, kRoomBaseBytes - kSentinelStart);
    ConfigureRoomReverb(spu, kRoomBaseReg);

    const auto tone = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    spu.MemWrite(0x1000U, tone.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);

    std::array<std::int16_t, 512> buf{};
    for (int iter = 0; iter < 200; ++iter)
    {
        spu.PullSamples(buf.data(), 256, nullptr);
    }
    const bool intact = std::all_of(spu.Ram() + kSentinelStart, spu.Ram() + kRoomBaseBytes,
                                    [](std::uint8_t b) { return b == kSentinel; });
    CHECK(intact);

    spu.WriteReg(kRegRevStart + 4U, 0xC000U);
    spu.PullSamples(buf.data(), 256, nullptr);
    CHECK(spu.Ram()[kRoomBaseBytes - 1U] == kSentinel);

    std::vector<std::uint8_t> snap(SPU::SnapshotSize());
    CHECK(spu.CaptureSnapshot(snap.data(), snap.size()));
    std::array<std::int16_t, 512> ref_next{};
    spu.PullSamples(ref_next.data(), 256, nullptr);

    auto restored_owner = test_util::MakeOnHeap<SPU>();
    SPU& restored = *restored_owner;
    CHECK(restored.RestoreSnapshot(snap.data(), snap.size()));
    std::array<std::int16_t, 512> rest_next{};
    restored.PullSamples(rest_next.data(), 256, nullptr);
    CHECK(ref_next == rest_next);
}

void TestSPUReverbDifferentialBitExact();
void TestSPUReverbSimdKernelParity();
void TestSPUReverbStudioHdMode();

void TestSPUMusicSfxBusSeparation()
{
    // Music vs SFX bus separation: voice 0 marked as SEQ music scales with MusicVolume, not
    // SfxVolume.
    auto bus_spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& bus_spu = *bus_spu_owner;
    bus_spu.Init();
    const auto tone = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    bus_spu.MemWrite(0x1000U, tone.data(), 16U);
    SetupBasicVoice(bus_spu, 0U, 0x1000U, 0x1000U, 0x00FFU, 0x0000U);
    bus_spu.MarkNextKeyOnMusic(0U);
    bus_spu.WriteReg(kRegKeyOnLo, 1U);
    bus_spu.WriteReg(0x0CU, 0x7FFFU);
    bus_spu.SetMusicVolume(0.0F);
    bus_spu.SetSfxVolume(1.0F);
    std::array<std::int16_t, 512> muted_music{};
    bus_spu.PullSamples(muted_music.data(), 256, nullptr);
    CHECK(std::ranges::all_of(muted_music, [](std::int16_t s) { return s == 0; }));
    bus_spu.SetMusicVolume(1.0F);
    bus_spu.SetSfxVolume(0.0F);
    std::array<std::int16_t, 512> audible_music{};
    bus_spu.PullSamples(audible_music.data(), 256, nullptr);
    CHECK(std::ranges::any_of(audible_music, [](std::int16_t s) { return s != 0; }));

    // Isolate the music on the left. A sustained right-channel impact must
    // duck once, then release even if the same effect keeps playing.
    SPU& spu = bus_spu;
    spu.SetMixQuality(MixQuality::StudioFloat32);
    spu.SetReverbQuality(ReverbQuality::StudioHd);
    detail::MusicDuck duck;
    const auto bed = MakeAdpcmBlock(0x01U, 0x07U, 0x4CU);
    const auto hit = MakeAdpcmBlock(0x00U, 0x07U, 0x55U);
    spu.MemWrite(0x1000U, bed.data(), 16U);
    spu.MemWrite(0x1010U, hit.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x0800U, 0x00FFU, 0U);
    SetupBasicVoice(spu, 1U, 0x1010U, 0x1000U, 0x00FFU, 0U);
    spu.WriteReg(2U, 0U);
    spu.WriteReg(kVoiceStride, 0U);
    spu.MarkNextKeyOnMusic(0U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 735U * 2U> pcm{};
    const auto music = [&]
    {
        duck.Pull(spu, pcm, nullptr, 0.5F, 1.0F);
        double energy = 0.0;
        for (std::size_t i = pcm.size() - 128U; i < pcm.size(); i += 2U)
        {
            energy += static_cast<double>(pcm[i]) * pcm[i];
        }
        return std::sqrt(energy / 64.0);
    };
    (void)music();
    const double base = music();
    CHECK(base > 100.0);
    spu.SetSfxVolume(0.1F);
    spu.WriteReg(kRegKeyOnLo, 2U);
    spu.WriteReg(kVoiceStride + 0x0CU, 0x7FFFU);
    CHECK(std::abs(music() - base) < base * 0.01);
    spu.SetSfxVolume(1.0F);
    spu.WriteReg(kRegKeyOnLo, 2U);
    spu.WriteReg(kVoiceStride + 0x0CU, 0x7FFFU);
    const double attack = music() / base;
    const double held = music() / base;
    CHECK((attack > 0.76 && attack < 0.95));
    CHECK(std::abs(held - 0.75) < 0.015);
    double last = held;
    for (int i = 0; i < 36; ++i)
    {
        const double current = music() / base;
        CHECK(current >= last - 0.01);
        if (i == 17)
        {
            CHECK((current > 0.84 && current < 0.92));
        }
        last = current;
    }
    CHECK(std::abs(last - 1.0) < 0.01);
    std::printf("Studio music gain attack %.3f, held %.3f, recovered %.3f\n", attack, held, last);
}

auto RenderMusicImpact(MixQuality quality, float gain)
{
    auto owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *owner;
    spu.Init();
    spu.SetMixQuality(quality);
    constexpr float kMusicVolume = 0.25F;
    spu.SetMusicVolume(kMusicVolume);
    // Identical looping voices, with SEQ on the left and a quiet effect on the right.
    const auto tone = MakeAdpcmBlock(0x01U, 0x07U, 0x4CU);
    spu.MemWrite(0x1000U, tone.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x0800U, 0x00FFU, 0U);
    SetupBasicVoice(spu, 1U, 0x1000U, 0x0800U, 0x00FFU, 0U);
    spu.WriteReg(2U, 0U);
    spu.WriteReg(kVoiceStride, 0U);
    spu.MarkNextKeyOnMusic(0U);
    spu.WriteReg(kRegKeyOnLo, 3U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    spu.WriteReg(kVoiceStride + 0x0CU, 0x7FFFU);

    detail::MusicDuck duck;
    const std::array gains{gain, gain, 1.0F, 1.0F};
    using Block = std::array<std::int16_t, 2U * kAudioSampleRate / 60U>;
    std::array<Block, gains.size()> pcm{};
    duck.Pull(spu, pcm.front(), nullptr, kMusicVolume, 1.0F);
    for (std::size_t i = 0; i < gains.size(); ++i)
    {
        duck.Pull(spu, pcm[i], nullptr, kMusicVolume, gains[i]);
    }
    return pcm;
}

void TestImpactMusicDuck(MixQuality quality)
{
    CAPTURE(static_cast<int>(quality));
    const auto baseline = RenderMusicImpact(quality, 1.0F);
    const auto ducked = RenderMusicImpact(quality, 0.8F);
    std::array<double, baseline.size()> music_gain{};
    int effect_delta = 0;
    int effect_peak = 0;
    for (std::size_t block = 0; block < baseline.size(); ++block)
    {
        const auto& original = baseline[block];
        const auto& actual = ducked[block];
        double before = 0.0;
        double during = 0.0;
        for (std::size_t i = 0; i < original.size(); i += 2U)
        {
            before += std::abs(original[i]);
            during += std::abs(actual[i]);
            effect_delta = std::max(effect_delta, std::abs(original[i + 1U] - actual[i + 1U]));
            effect_peak = std::max(effect_peak, std::abs(original[i + 1U]));
        }
        music_gain[block] = before > 0.0 ? during / before : 0.0;
    }
    CHECK((music_gain[0] > 0.8 && music_gain[0] < 1.0));
    CHECK(music_gain[1] == doctest::Approx(0.8).epsilon(0.01));
    CHECK((music_gain[2] > 0.8 && music_gain[2] < 1.0));
    CHECK(music_gain[3] == doctest::Approx(1.0).epsilon(0.01));
    CHECK(effect_peak > 0);
    CHECK(effect_delta == 0);
}

void FeedXaSineSector(XaDecoder& dec, std::size_t& sample_idx, int& prev1, int& prev2)
{
    constexpr double kInRate = 37800.0;
    constexpr double kFreq = 1000.0;
    constexpr double kAmp = 22000.0;
    constexpr int kRange = 5;
    std::array<std::uint8_t, 2352> raw{};
    raw[18] = 0x44U;
    raw[19] = 0x10U;
    for (std::size_t g = 0U; g < 18U; ++g)
    {
        std::uint8_t* grp = raw.data() + 24U + (g * 128U);
        std::memset(grp, 0x20 | kRange, 16U);
        for (std::size_t b = 0U; b < 4U; ++b)
        {
            for (std::size_t n = 0U; n < 28U; ++n)
            {
                const double ramp = std::min(1.0, static_cast<double>(sample_idx) / 256.0);
                const double phase =
                    2.0 * std::numbers::pi * kFreq * static_cast<double>(sample_idx++) / kInRate;
                const int pred = ((prev1 * 115) + (prev2 * -52) + 32) >> 6;
                const int q = core::math::Clamp(
                    static_cast<int>(std::lround(
                        ((ramp * kAmp * std::sin(phase)) - static_cast<double>(pred)) / 8.0)),
                    -128, 127);
                grp[16U + (n * 4U) + b] = static_cast<std::uint8_t>(static_cast<std::int8_t>(q));
                const int cur = core::math::Clamp(pred + (q * 8), -32768, 32767);
                prev2 = prev1;
                prev1 = cur;
            }
        }
    }
    dec.DecodeSector(raw.data());
}

std::vector<std::int16_t> CheckXaSnapshotReplay(XaDecoder& dec)
{
    std::vector<std::uint8_t> snapshot;
    CHECK(dec.CaptureSnapshot(snapshot));
    CHECK(snapshot.size() == XaDecoder::SnapshotSize());
    std::vector<std::int16_t> pcm(std::size_t{32768U} * 2U, 0);
    const auto samples = dec.PullSamples(pcm.data(), 32768U);
    CHECK(samples > 12000U);
    dec.Reset();
    CHECK(dec.RestoreSnapshot(snapshot));
    std::vector<std::int16_t> restored(pcm.size());
    CHECK(dec.PullSamples(restored.data(), 32768U) == samples);
    CHECK(restored == pcm);
    return pcm;
}

void TestXaPolyphaseSineSnr()
{
    constexpr double kOutRate = 44100.0;
    constexpr std::size_t kStart = 512U;
    constexpr std::size_t kWindow = 8192U;
    auto dec_owner = test_util::MakeOnHeap<XaDecoder>();
    XaDecoder& dec = *dec_owner;
    dec.Reset();
    dec.SetMute(false);
    dec.SetVolume({kXaUnityVolume, 0, kXaUnityVolume, 0});

    std::size_t sample_idx = 0U;
    int prev1 = 0;
    int prev2 = 0;
    for (int s = 0; s < 6; ++s)
    {
        FeedXaSineSector(dec, sample_idx, prev1, prev2);
    }
    const auto pcm = CheckXaSnapshotReplay(dec);

    double sum_cos = 0.0;
    double sum_sin = 0.0;
    double spur_cos = 0.0;
    double spur_sin = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const auto y = static_cast<double>(pcm[(kStart + i) * 2U]);
        const double a1 = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kOutRate;
        const double a6 = 2.0 * std::numbers::pi * 6300.0 * static_cast<double>(i) / kOutRate;
        sum_cos += y * std::cos(a1);
        sum_sin += y * std::sin(a1);
        spur_cos += y * std::cos(a6);
        spur_sin += y * std::sin(a6);
    }
    const double a = (2.0 / static_cast<double>(kWindow)) * sum_cos;
    const double b = (2.0 / static_cast<double>(kWindow)) * sum_sin;
    double sig_pow = 0.0;
    double err_pow = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const double ang = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kOutRate;
        const double ideal = (a * std::cos(ang)) + (b * std::sin(ang));
        const double err = static_cast<double>(pcm[(kStart + i) * 2U]) - ideal;
        sig_pow += ideal * ideal;
        err_pow += err * err;
    }
    CHECK(10.0 * std::log10(sig_pow / std::max(err_pow, 1e-12)) > 60.0);
    const double spur_amp = (2.0 / static_cast<double>(kWindow)) * std::hypot(spur_cos, spur_sin);
    CHECK(20.0 * std::log10(std::max(spur_amp, 1e-9) / std::hypot(a, b)) < -65.0);
}

void TestAudioRingResamplerSteadyState()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    std::array<std::int16_t, std::size_t{1024U} * 2U> push_buf{};
    std::array<std::int16_t, std::size_t{1024U} * 2U> pull_buf{};
    r.Push(push_buf.data(), 1024U);

    double prod_rem = 0.0;
    double cons_rem = 0.0;
    double steady_sum = 0.0;
    int steady_n = 0;
    for (int vb = 0; vb < 600; ++vb)
    {
        prod_rem += 44100.0 * 1001.0 / 60000.0;
        const auto push_n = static_cast<std::uint32_t>(prod_rem);
        prod_rem -= static_cast<double>(push_n);
        r.Push(push_buf.data(), push_n);
        if (vb >= 450)
        {
            steady_sum += static_cast<double>(r.Stats().ring_fill_ms);
            ++steady_n;
        }
        cons_rem += 48000.0 * 1001.0 / 60000.0;
        const std::uint32_t jitter = ((vb % 3) == 0) ? 360U : 310U;
        while (cons_rem >= 333.0)
        {
            const auto pull_n =
                std::min<std::uint32_t>(jitter, static_cast<std::uint32_t>(cons_rem));
            r.Pull(pull_buf.data(), pull_n, false, 1.0F);
            cons_rem -= static_cast<double>(pull_n);
        }
        if (vb >= 450)
        {
            steady_sum += static_cast<double>(r.Stats().ring_fill_ms);
            ++steady_n;
        }
    }
    const double avg_fill_ms = steady_sum / static_cast<double>(steady_n);
    const ResamplerStats st = r.Stats();
    CHECK((avg_fill_ms >= 20.0 && avg_fill_ms <= 42.0));
    CHECK(st.total_latency_ms < 45.0F);
    CHECK(st.underruns == 0U);
    CHECK(st.overflows == 0U);
}

void TestAudioRingResamplerTrimsOnSmallPulls()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    constexpr std::uint32_t kOverrunPush = AudioRingResampler::kHighWaterHeadroom + 1024U;
    constexpr std::uint32_t kWarmupFrames = AudioRingResampler::kFadeFrames + 64U;
    std::vector<std::int16_t> input(static_cast<std::size_t>(kOverrunPush) * 2U, 12000);
    std::vector<float> output(static_cast<std::size_t>(kWarmupFrames) * 2U, 0.0F);
    r.Push(input.data(), 2048U);
    r.PullFloat(output.data(), kWarmupFrames, false, 1.0F);
    float previous = output.back();
    CHECK(previous > 0.36F);

    std::ranges::fill(input, static_cast<std::int16_t>(-12000));
    r.Push(input.data(), kOverrunPush);
    for (int batch = 0; batch < 10; ++batch)
    {
        r.PullFloat(output.data(), 32U, false, 1.0F);
        for (std::size_t sample = 0; sample < 64U; sample += 2U)
        {
            CHECK(std::abs(output[sample] - previous) < 0.02F);
            CHECK(output[sample] == output[sample + 1U]);
            previous = output[sample];
        }
    }
    CHECK(previous < -0.36F);
    CHECK(r.FillFrames() < r.TargetFillFrames());
    CHECK(r.Stats().overflows == 1U);
    CHECK(r.Stats().underruns == 0U);
}

void CheckFastForwardAtDisplayRate(double hz, unsigned speed)
{
    constexpr std::uint32_t kVBlankFrames = 735U;
    constexpr std::uint32_t kWarmupTicks = 120U;
    constexpr std::uint32_t kMeasureTicks = 360U;
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    std::array<std::int16_t, std::size_t{1024U} * 2U> push_buf{};
    std::array<std::int16_t, std::size_t{1024U} * 2U> pull_buf{};
    r.Push(push_buf.data(), 1024U);
    double vblank_accum = 0.0;
    double pull_accum = 0.0;
    ResamplerStats base{};
    for (std::uint32_t tick = 0U; tick < kWarmupTicks + kMeasureTicks; ++tick)
    {
        vblank_accum += (60.0 * static_cast<double>(speed)) / hz;
        while (vblank_accum >= 1.0)
        {
            vblank_accum -= 1.0;
            r.PushDecimated(push_buf.data(), kVBlankFrames, speed);
        }
        pull_accum += 48000.0 / hz;
        const auto pull_n = static_cast<std::uint32_t>(pull_accum);
        pull_accum -= static_cast<double>(pull_n);
        r.Pull(pull_buf.data(), pull_n, false, 1.0F);
        if (tick + 1U == kWarmupTicks)
        {
            base = r.Stats();
        }
    }
    const ResamplerStats st = r.Stats();
    CHECK(st.underruns == base.underruns);
    CHECK(st.overflows == base.overflows);
    CHECK(st.ring_fill_ms < 45.0F);
}

void PullDeliveryCallback(AudioRingResampler& r, std::int16_t* output, std::uint32_t frames)
{
    r.ReserveCallbackFrames(frames);
    while (frames > 0U)
    {
        const auto batch = std::min(frames, 512U);
        r.Pull(output, batch, false, 1.0F);
        frames -= batch;
    }
}

void CheckResamplerDeliveryTiming(std::uint32_t rate, std::uint32_t period, double hz)
{
    AudioRingResampler r;
    r.Configure(rate, period);
    r.SetLatencyTargetMs(35);
    std::array<std::int16_t, std::size_t{1024U} * 2U> input{};
    std::array<std::int16_t, std::size_t{512U} * 2U> output{};
    double source_remainder = 0.0;
    double next_push = 0.0;
    double next_pull = 0.0;
    double time = 0.0;
    std::uint32_t dropped = 0U;
    bool measured = false;
    ResamplerStats baseline{};
    while (time < 12.0)
    {
        const unsigned speed = time >= 4.0 && time < 7.0 ? 4U : 1U;
        if (next_push <= next_pull)
        {
            time = next_push;
            source_remainder += static_cast<double>(AudioRingResampler::kSourceRate) / hz;
            const auto frames = static_cast<std::uint32_t>(source_remainder);
            source_remainder -= static_cast<double>(frames);
            const auto accepted = r.PushDecimated(input.data(), frames, speed);
            dropped += (frames - accepted) * static_cast<unsigned>(speed == 1U);
            next_push += 1.0 / static_cast<double>(hz * speed);
        }
        else
        {
            time = next_pull;
            PullDeliveryCallback(r, output.data(), period);
            next_pull += static_cast<double>(period) / static_cast<double>(rate);
        }
        if (!measured && time >= 2.0)
        {
            baseline = r.Stats();
            measured = true;
        }
    }
    CHECK(r.Stats().underruns == baseline.underruns);
    CHECK(r.Stats().overflows == baseline.overflows);
    CHECK(dropped == 0U);
}

void TestAudioRingResamplerDeliveryTiming()
{
    constexpr double kPal = static_cast<double>(kPalRateNum) / static_cast<double>(kPalRateDen);
    constexpr double kNtsc = static_cast<double>(kNtscRateNum) / static_cast<double>(kNtscRateDen);
    CheckResamplerDeliveryTiming(44100U, 256U, kPal);
    CheckResamplerDeliveryTiming(44100U, 256U, kNtsc);
    CheckResamplerDeliveryTiming(48000U, 2048U, kPal);
    CheckResamplerDeliveryTiming(48000U, 2048U, kNtsc);
}

void TestAudioRingResamplerReservesWholeCallback()
{
    AudioRingResampler r;
    r.Configure(48000U, 1024U);
    const std::uint32_t target = r.TargetFillFrames();
    std::vector<std::int16_t> input(static_cast<std::size_t>(target) * 2U, 12000);
    CHECK(r.Push(input.data(), target) == target);
    r.ReserveCallbackFrames(1024U);
    CHECK(r.TargetFillFrames() == target);
    std::vector<std::int16_t> output(std::size_t{256U} * 2U, 0);
    r.Pull(output.data(), 256U, false, 1.0F);
    const float ratio = r.Stats().drc_ratio;
    for (int batch = 0; batch < 3; ++batch)
    {
        r.Pull(output.data(), 256U, false, 1.0F);
        CHECK(r.Stats().drc_ratio == ratio);
    }
    CHECK(r.Stats().underruns == 0U);
    CHECK(std::abs(output[std::size_t{255U} * 2U] - 12000) <= 16);
    r.ReserveCallbackFrames(4096U);
    CHECK(r.TargetFillFrames() == target);
}

void TestAudioRingResamplerRequestedRefill()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    const std::uint32_t target = r.TargetFillFrames();
    std::vector<std::int16_t> input(static_cast<std::size_t>(target + 2048U) * 2U, 12000);
    std::vector<std::int16_t> output(std::size_t{512U} * 2U, 0);
    CHECK(r.Push(input.data(), target) == target);
    r.ReserveCallbackFrames(512U);
    r.Pull(output.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);
    CHECK(std::abs(output[std::size_t{511U} * 2U] - 12000) <= 16);

    r.RequestRefill();
    r.ReserveCallbackFrames(512U);
    r.Pull(output.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);
    CHECK(output[std::size_t{511U} * 2U] == 0);
    const std::uint32_t held = r.FillFrames();
    CHECK((held > 0U && held < target));

    const std::uint32_t add = target - held + 128U;
    CHECK(r.Push(input.data(), add) == add);
    r.ReserveCallbackFrames(512U);
    r.Pull(output.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);
    CHECK(std::abs(output[std::size_t{511U} * 2U] - 12000) <= 16);

    // Genuine starvation still reports an underrun.
    for (int i = 0; i < 8; ++i)
    {
        r.ReserveCallbackFrames(512U);
        r.Pull(output.data(), 512U, false, 1.0F);
    }
    CHECK(r.Stats().underruns >= 1U);
}

void TestAudioRingResamplerCountsRejectedFrames()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    std::vector<std::int16_t> input(std::size_t{AudioRingResampler::kRingFrames} * 2U);
    CHECK(r.Push(input.data(), AudioRingResampler::kRingFrames - 4U) ==
          AudioRingResampler::kRingFrames - 4U);
    CHECK(r.Push(input.data(), 8U) == 4U);
    CHECK(r.Stats().overflows == 1U);
    CHECK(r.Stats().dropped_frames == 4U);
    CHECK(r.Push(input.data(), 1U) == 0U);
    CHECK(r.Stats().overflows == 2U);
    CHECK(r.Stats().dropped_frames == 5U);
}

void TestAudioRingResamplerRecoveryFallback()
{
    constexpr std::uint32_t kPeriod = 512U;
    constexpr std::uint32_t kRecoveryFrames = AudioRingResampler::kRecoveryFillFrames;
    std::vector<std::int16_t> input(static_cast<std::size_t>(kRecoveryFrames) * 2U, 12000);
    std::vector<std::int16_t> output(static_cast<std::size_t>(kPeriod) * 2U, 0);

    AudioRingResampler starved;
    starved.Configure(48000U, kPeriod);
    starved.SetLatencyTargetMs(80);
    CHECK(starved.TargetFillFrames() > kRecoveryFrames);
    CHECK(starved.Push(input.data(), kRecoveryFrames) == kRecoveryFrames);
    starved.ReserveCallbackFrames(kPeriod);
    starved.Pull(output.data(), kPeriod, false, 1.0F);
    CHECK(std::ranges::all_of(output, [](std::int16_t sample) { return sample == 0; }));

    AudioRingResampler recovered;
    recovered.Configure(48000U, kPeriod);
    recovered.SetLatencyTargetMs(80);
    CHECK(recovered.TargetFillFrames() == starved.TargetFillFrames());
    CHECK(recovered.Push(input.data(), kRecoveryFrames) == kRecoveryFrames);
    recovered.RequestRecovery();
    recovered.ReserveCallbackFrames(kPeriod);
    std::ranges::fill(output, 0);
    recovered.Pull(output.data(), kPeriod, false, 1.0F);
    CHECK((recovered.Stats().underruns == 0U && recovered.Stats().overflows == 0U));
    CHECK(std::abs(output[std::size_t{kPeriod - 1U} * 2U] - 12000) <= 16);
}

void TestSPUReverbFirNoQuietBias()
{
    // Verify the 39-tap reverb FIR accumulates before shifting (no negative-tap bias on small DC).
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    // Configure unity pass-through reverb (mLSAME=1, vIIR=0x7FFF, vCOMB1=0x7FFF, vLIN=0x7FFF).
    spu.WriteReg(0x180U, 0x0000U); // MainVolL = 0 (isolate reverb output)
    spu.WriteReg(0x182U, 0x0000U); // MainVolR = 0
    spu.WriteReg(0x184U, 0x7FFFU); // RevVolL = +1.0
    spu.WriteReg(0x186U, 0x7FFFU); // RevVolR = +1.0
    spu.WriteReg(0x1A2U, 0xE000U); // mBASE = 0x70000
    spu.WriteReg(0x1C4U, 0x7FFFU); // vIIR = +1.0
    spu.WriteReg(0x1C6U, 0x7FFFU); // vCOMB1 = +1.0
    spu.WriteReg(0x1D0U, 0x7FFFU); // vAPF1 = +1.0
    spu.WriteReg(0x1D2U, 0x7FFFU); // vAPF2 = +1.0
    spu.WriteReg(0x1D4U, 0x0001U); // mLSAME
    spu.WriteReg(0x1D6U, 0x0002U); // mRSAME
    spu.WriteReg(0x1D8U, 0x0001U); // mLCOMB1
    spu.WriteReg(0x1DAU, 0x0002U); // mRCOMB1
    spu.WriteReg(0x1F4U, 0x0100U); // mLAPF1
    spu.WriteReg(0x1F6U, 0x0200U); // mRAPF1
    spu.WriteReg(0x1F8U, 0x0300U); // mLAPF2
    spu.WriteReg(0x1FAU, 0x0400U); // mRAPF2
    spu.WriteReg(0x1FCU, 0x7FFFU); // vLIN = +1.0
    spu.WriteReg(0x1FEU, 0x7FFFU); // vRIN = +1.0
    spu.WriteReg(0x1AAU, 0xC085U); // SPU on, unmute, reverb master enable, CD enable + CD reverb
    spu.WriteReg(0x1B0U, 0x7FFFU); // CD vol L
    spu.WriteReg(0x1B2U, 0x7FFFU); // CD vol R

    // Feed quiet constant +32 DC into CD input (reverb send); steady-state reverb output must stay
    // near +24..+32 (prior per-tap shifting lost ~10 LSB per FIR pass and inverted tiny signals).
    const auto cd_dc_provider = [](std::int16_t* dst, std::size_t frames) -> std::size_t
    {
        std::fill_n(dst, frames * 2U, std::int16_t{32});
        return frames;
    };
    std::array<std::int16_t, 512> out{};
    spu.PullSamples(out.data(), 256, cd_dc_provider);
    for (std::size_t i = 200U; i < 256U; ++i)
    {
        CHECK((out[i * 2U] >= 24 && out[i * 2U] <= 32));
        CHECK((out[(i * 2U) + 1U] >= 24 && out[(i * 2U) + 1U] <= 32));
    }
}

void TestAudioRingResamplerFastForwardAtDisplayRates()
{
    for (const double hz : {60.0, 144.0})
    {
        for (const unsigned speed : {2U, 8U})
        {
            CheckFastForwardAtDisplayRate(hz, speed);
        }
    }
}

void TestAudioRingResamplerFlushDiscardsStaleAudio()
{
    AudioRingResampler r;
    r.Configure(44100U, 512U);
    std::vector<std::int16_t> stale(std::size_t{2048U} * 2U, 12000);
    CHECK(r.Push(stale.data(), 2048U) == 2048U);
    r.Flush();
    std::vector<std::int16_t> fresh(std::size_t{2048U} * 2U, -6000);
    CHECK(r.Push(fresh.data(), 2048U) == 2048U);
    std::vector<std::int16_t> out(std::size_t{1024U} * 2U, 0);
    r.Pull(out.data(), 1024U, false, 1.0F);
    bool saw_stale = false;
    bool saw_fresh = false;
    for (const std::int16_t sample : out)
    {
        if (sample > 1000)
        {
            saw_stale = true;
        }
        if (sample < -1000)
        {
            saw_fresh = true;
        }
    }
    CHECK((!saw_stale && saw_fresh));
}

struct ResamplerTone
{
    double snr_db = 0.0;
    double gain = 0.0;
};

// NOLINTNEXTLINE(readability-function-size)
ResamplerTone MeasureResamplerTone(std::uint32_t rate, double freq)
{
    AudioRingResampler r;
    r.Configure(rate, 512U);
    std::uint64_t src = 0U;
    std::vector<std::int16_t> in(std::size_t{4096U} * 2U);
    auto push = [&](std::uint32_t n)
    {
        for (std::uint32_t i = 0U; i < n; ++i)
        {
            const double v = 12000.0 * std::sin(2.0 * std::numbers::pi * freq *
                                                (static_cast<double>(src + i) / 44100.0));
            in[static_cast<std::size_t>(i) * 2U] = static_cast<std::int16_t>(std::llround(v));
            in[(static_cast<std::size_t>(i) * 2U) + 1U] = in[static_cast<std::size_t>(i) * 2U];
        }
        CHECK(r.Push(in.data(), n) == n);
        src += n;
    };
    push(r.TargetFillFrames());
    std::vector<float> out(std::size_t{512U} * 2U, 0.0F);
    std::vector<double> captured;
    captured.reserve(std::size_t{4096U} * 2U);
    double acc = 0.0;
    while (captured.size() < std::size_t{4096U} * 2U)
    {
        r.ReserveCallbackFrames(512U);
        r.PullFloat(out.data(), 512U, false, 1.0F);
        for (std::size_t i = 0U; i < std::size_t{512U} * 2U; ++i)
        {
            captured.push_back(static_cast<double>(out[i]) * 32768.0);
        }
        acc += (44100.0 / static_cast<double>(rate)) * 512.0;
        const auto n = static_cast<std::uint32_t>(acc);
        acc -= static_cast<double>(n);
        push(n);
    }
    constexpr std::size_t kSkip = 256U;
    constexpr std::size_t kWindow = 2048U;
    double sum_s = 0.0;
    double sum_c = 0.0;
    double sum_ss = 0.0;
    double sum_cc = 0.0;
    double sum_sc = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const double angle = 2.0 * std::numbers::pi * freq * static_cast<double>(kSkip + i) /
                             static_cast<double>(rate);
        const double sn = std::sin(angle);
        const double cs = std::cos(angle);
        const double y = captured[((kSkip + i) * 2U)];
        sum_s += y * sn;
        sum_c += y * cs;
        sum_ss += sn * sn;
        sum_cc += cs * cs;
        sum_sc += sn * cs;
    }
    const double det = std::max(1e-12, (sum_ss * sum_cc) - (sum_sc * sum_sc));
    const double a = ((sum_s * sum_cc) - (sum_c * sum_sc)) / det;
    const double b = ((sum_c * sum_ss) - (sum_s * sum_sc)) / det;
    double sig = 0.0;
    double err = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const double angle = 2.0 * std::numbers::pi * freq * static_cast<double>(kSkip + i) /
                             static_cast<double>(rate);
        const double fit = (a * std::sin(angle)) + (b * std::cos(angle));
        const double y = captured[((kSkip + i) * 2U)];
        sig += fit * fit;
        err += (y - fit) * (y - fit);
    }
    return {.snr_db = 10.0 * std::log10(sig / std::max(err, 1e-9)),
            .gain = std::hypot(a, b) / 12000.0};
}

void TestResamplerSincQuality()
{
    for (const double freq : {1000.0, 8000.0, 16000.0})
    {
        const ResamplerTone tone = MeasureResamplerTone(48000U, freq);
        CHECK(tone.snr_db > 70.0);
        CHECK(std::fabs(tone.gain - 1.0) < 0.01);
    }
}

void TestResamplerSteadyStartupNoPitchGlide()
{
    constexpr std::array kPeriods{512U, 2048U};
    const std::array<double, 2> hz = {
        static_cast<double>(kPalRateNum) / static_cast<double>(kPalRateDen),
        static_cast<double>(kNtscRateNum) / static_cast<double>(kNtscRateDen)};
    std::vector<std::int16_t> in(std::size_t{2048U} * 2U, 12000);
    std::vector<std::int16_t> out(std::size_t{2048U} * 2U, 0);
    for (const std::uint32_t period : kPeriods)
    {
        for (const double rate_hz : hz)
        {
            AudioRingResampler r;
            r.Configure(48000U, period);
            double t = 0.0;
            double next_tick = 0.0;
            double next_pull = static_cast<double>(period) / 48000.0;
            double remaining = 0.0;
            double max_skew = 0.0;
            while (t < 2.5)
            {
                if (next_tick <= next_pull)
                {
                    t = next_tick;
                    remaining += 44100.0 / rate_hz;
                    const auto frames = static_cast<std::uint32_t>(remaining);
                    remaining -= static_cast<double>(frames);
                    CHECK(r.Push(in.data(), frames) == frames);
                    next_tick += 1.0 / rate_hz;
                }
                else
                {
                    t = next_pull;
                    r.ReserveCallbackFrames(period);
                    r.Pull(out.data(), period, false, 1.0F);
                    max_skew = std::max(max_skew,
                                        std::fabs(static_cast<double>(r.Stats().drc_ratio) - 1.0));
                    next_pull += static_cast<double>(period) / 48000.0;
                }
            }
            const ResamplerStats st = r.Stats();
            CHECK(st.underruns == 0U);
            CHECK(st.overflows == 0U);
            CHECK(max_skew <= 0.0005);
            CHECK(st.target_fill_ms > 20.0F);
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity, readability-function-size)
void TestResamplerFastForwardDecimator()
{
    constexpr std::uint32_t kPeriod = 512U;
    constexpr std::array kSpeeds{2U, 4U, 16U, 32U};
    constexpr double kPal = static_cast<double>(kPalRateNum) / static_cast<double>(kPalRateDen);
    std::vector<std::int16_t> in(std::size_t{2048U} * 2U, 12000);
    std::vector<std::int16_t> out(std::size_t{kPeriod} * 2U, 0);

    for (const unsigned speed : kSpeeds)
    {
        AudioRingResampler r;
        r.Configure(48000U, kPeriod);
        double t = 0.0;
        double next_tick = 0.0;
        double next_pull = static_cast<double>(kPeriod) / 48000.0;
        double remaining = 0.0;
        double max_skew = 0.0;
        while (t < 1.5)
        {
            if (next_tick <= next_pull)
            {
                t = next_tick;
                for (unsigned v = 0U; v < speed; ++v)
                {
                    remaining += 44100.0 / kPal;
                    const auto frames = static_cast<std::uint32_t>(remaining);
                    remaining -= static_cast<double>(frames);
                    (void)r.PushDecimated(in.data(), frames, speed);
                }
                next_tick += 1.0 / kPal;
            }
            else
            {
                t = next_pull;
                r.ReserveCallbackFrames(kPeriod);
                r.Pull(out.data(), kPeriod, false, 1.0F);
                max_skew =
                    std::max(max_skew, std::fabs(static_cast<double>(r.Stats().drc_ratio) - 1.0));
                next_pull += static_cast<double>(kPeriod) / 48000.0;
            }
        }
        CHECK(r.Stats().underruns == 0U);
        CHECK(r.Stats().overflows == 0U);
        CHECK(max_skew <= 0.0005);
    }

    std::vector<std::int16_t> decim_in(std::size_t{8192U} * 2U);
    for (const double freq : {1000.0, 12000.0})
    {
        for (std::size_t i = 0U; i < 8192U; ++i)
        {
            const double v = 12000.0 * std::sin(2.0 * std::numbers::pi * freq *
                                                (static_cast<double>(i) / 44100.0));
            decim_in[i * 2U] = static_cast<std::int16_t>(std::llround(v));
            decim_in[(i * 2U) + 1U] = decim_in[i * 2U];
        }
        AudioRingResampler r;
        r.Configure(44100U, kPeriod);
        const std::uint32_t accepted = r.PushDecimated(decim_in.data(), 8192U, 4U);
        CHECK(accepted > 1500U);
        std::vector<std::int16_t> decim_out(std::size_t{1024U} * 2U, 0);
        r.ReserveCallbackFrames(512U);
        r.Pull(decim_out.data(), 1024U, false, 1.0F);
        double sum_sq = 0.0;
        std::size_t count = 0U;
        for (std::size_t i = 256U; i < 1024U; ++i)
        {
            const auto v = static_cast<double>(decim_out[i * 2U]);
            sum_sq += v * v;
            ++count;
        }
        const double rms = std::sqrt(sum_sq / static_cast<double>(count));
        if (freq < 2000.0)
        {
            CHECK(rms > 6000.0);
        }
        else
        {
            CHECK(rms < 300.0);
        }
    }

    AudioRingResampler r;
    r.Configure(48000U, kPeriod);
    double t = 0.0;
    double next_tick = 0.0;
    double next_pull = static_cast<double>(kPeriod) / 48000.0;
    double remaining = 0.0;
    while (t < 4.0)
    {
        const unsigned speed = (t >= 1.0 && t < 2.0) || (t >= 3.0) ? 4U : 1U;
        if (next_tick <= next_pull)
        {
            t = next_tick;
            for (unsigned v = 0U; v < speed; ++v)
            {
                remaining += 44100.0 / kPal;
                const auto frames = static_cast<std::uint32_t>(remaining);
                remaining -= static_cast<double>(frames);
                if (speed > 1U)
                {
                    (void)r.PushDecimated(in.data(), frames, speed);
                }
                else
                {
                    CHECK(r.Push(in.data(), frames) == frames);
                }
            }
            next_tick += 1.0 / kPal;
        }
        else
        {
            t = next_pull;
            r.ReserveCallbackFrames(kPeriod);
            r.Pull(out.data(), kPeriod, false, 1.0F);
            next_pull += static_cast<double>(kPeriod) / 48000.0;
        }
    }
    CHECK(r.Stats().underruns == 0U);
    CHECK(r.Stats().overflows == 0U);
}

void TestResamplerLatencyTargetChanges()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    const std::uint32_t configured = r.TargetFillFrames();
    CHECK(configured > 0U);
    CHECK(r.Stats().target_fill_ms > 20.0F);
    r.SetLatencyTargetMs(75);
    const std::uint32_t high = r.TargetFillFrames();
    CHECK(high > configured);
    CHECK(r.Stats().target_fill_ms > 60.0F);
    r.SetLatencyTargetMs(55);
    const std::uint32_t mid = r.TargetFillFrames();
    CHECK(mid < high);
    r.SetLatencyTargetMs(10);
    CHECK(r.TargetFillFrames() == configured);

    std::vector<std::int16_t> in(static_cast<std::size_t>(high) * 2U, 12000);
    CHECK(r.Push(in.data(), high) == high);
    std::vector<std::int16_t> out(std::size_t{512U} * 2U, 0);
    r.SetLatencyTargetMs(75);
    r.ReserveCallbackFrames(512U);
    r.Pull(out.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);
    r.SetLatencyTargetMs(10);
    CHECK(r.TargetFillFrames() == configured);
    r.ReserveCallbackFrames(512U);
    r.Pull(out.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);

    // A marker behind one target fill measures the actual ring-to-callback
    // delay independently of the device period or controller transport.
    r.Configure(48000U, 512U);
    const auto low = r.Stats();
    std::vector<std::int16_t> marker(configured * 2U);
    marker[(configured - 1U) * 2U] = 24000;
    CHECK(r.Push(marker.data(), configured) == configured);
    constexpr auto kRefill = 512U * AudioRingResampler::kSourceRate / 48000U;
    std::array<float, 5U * 512U * 2U> rendered{};
    for (std::size_t offset = 0U; offset < rendered.size(); offset += 1024U)
    {
        r.PullFloat(rendered.data() + offset, 512U, false, 1.0F);
        CHECK(r.Push(marker.data(), kRefill) == kRefill);
    }
    const auto at = std::ranges::max_element(rendered);
    CHECK(*at > 0.4F);
    const double delay = static_cast<double>(at - rendered.begin()) / 2.0 / 48.0;
    CHECK(std::abs(delay - low.target_fill_ms) < 1.0);
    std::printf("48 kHz/512 target %.2f ms, marker %.2f ms, period %.2f ms\n",
                static_cast<double>(low.target_fill_ms), delay,
                static_cast<double>(low.hardware_period_ms));
}

void TestResamplerDrcDrift()
{
    constexpr std::uint32_t kRate = 48000U;
    constexpr std::uint32_t kPeriod = 512U;
    std::vector<std::int16_t> in(std::size_t{2048U} * 2U, 8000);
    std::vector<std::int16_t> out(static_cast<std::size_t>(kPeriod) * 2U, 0);
    for (const double drift : {1.0001, 0.9999, 1.0025, 0.9975})
    {
        AudioRingResampler r;
        r.Configure(kRate, kPeriod);
        const std::uint32_t target = r.TargetFillFrames();
        CHECK(r.Push(in.data(), target) == target);
        const double nominal =
            (static_cast<double>(kPeriod) * AudioRingResampler::kSourceRate) / kRate;
        const int callbacks = std::fabs(drift - 1.0) > 0.001 ? 350 : 120;
        double push_accum = 0.0;
        float prev_ratio = 1.0F;
        for (int cb = 0; cb < callbacks; ++cb)
        {
            r.ReserveCallbackFrames(kPeriod);
            r.Pull(out.data(), kPeriod, false, 1.0F);
            const float ratio = r.Stats().drc_ratio;
            CHECK(std::fabs(ratio - prev_ratio) <= 0.00005F);
            CHECK((ratio >= 0.994F && ratio <= 1.006F));
            prev_ratio = ratio;
            push_accum += nominal * drift;
            const auto to_push = static_cast<std::uint32_t>(push_accum);
            push_accum -= static_cast<double>(to_push);
            CHECK(r.Push(in.data(), to_push) == to_push);
        }
        CHECK(r.Stats().underruns == 0U);
        CHECK(r.Stats().overflows == 0U);
        if (drift > 1.001)
        {
            CHECK(r.Stats().drc_ratio > 1.0005F);
        }
        else if (drift < 0.999)
        {
            CHECK(r.Stats().drc_ratio < 0.9995F);
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity, readability-function-size)
void TestResamplerTimeStretch()
{
    constexpr std::uint32_t kRate = 44100U;
    constexpr std::uint32_t kPeriod = 512U;
    constexpr double kPal = static_cast<double>(kPalRateNum) / static_cast<double>(kPalRateDen);
    std::vector<std::int16_t> in(std::size_t{2048U} * 2U);
    std::vector<std::int16_t> out(std::size_t{kPeriod} * 2U);
    for (const double speed : {2.0, 8.0, 32.0, 1.5})
    {
        AudioRingResampler r;
        r.Configure(kRate, kPeriod);
        std::uint64_t src = 0U;
        std::vector<double> captured;
        double t = 0.0;
        double next_tick = 0.0;
        double next_pull = static_cast<double>(kPeriod) / static_cast<double>(kRate);
        double remaining = 0.0;
        const double duration = 0.6;
        const double capture_from = 0.2;
        double pending_vblanks = 0.0;
        auto push_chunk = [&](std::uint32_t frames)
        {
            for (std::uint32_t i = 0U; i < frames; ++i)
            {
                const double v = 12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 *
                                                    (static_cast<double>(src + i) / 44100.0));
                in[static_cast<std::size_t>(i) * 2U] = static_cast<std::int16_t>(std::llround(v));
                in[(static_cast<std::size_t>(i) * 2U) + 1U] = in[static_cast<std::size_t>(i) * 2U];
            }
            src += frames;
            if (speed > 1U)
            {
                (void)r.PushTimeStretched(in.data(), frames, speed);
            }
            else
            {
                CHECK(r.Push(in.data(), frames) == frames);
            }
        };
        while (t < duration)
        {
            if (next_tick <= next_pull)
            {
                t = next_tick;
                pending_vblanks += speed;
                while (pending_vblanks >= 1.0)
                {
                    pending_vblanks -= 1.0;
                    remaining += 44100.0 / kPal;
                    const auto frames = static_cast<std::uint32_t>(remaining);
                    remaining -= static_cast<double>(frames);
                    push_chunk(frames);
                }
                next_tick += 1.0 / kPal;
            }
            else
            {
                t = next_pull;
                r.ReserveCallbackFrames(kPeriod);
                r.Pull(out.data(), kPeriod, false, 1.0F);
                if (t > capture_from)
                {
                    for (std::uint32_t i = 0U; i < kPeriod; ++i)
                    {
                        captured.push_back(
                            static_cast<double>(out[static_cast<std::size_t>(i) * 2U]));
                    }
                }
                next_pull += static_cast<double>(kPeriod) / static_cast<double>(kRate);
            }
        }
        const ResamplerStats st = r.Stats();
        CHECK(st.underruns == 0U);
        CHECK(st.overflows == 0U);
        CHECK(std::fabs(static_cast<double>(st.drc_ratio) - 1.0) <= 0.0005);
        const std::size_t n = std::min<std::size_t>(8192U, captured.size());
        CHECK(n >= 4096U);
        const std::size_t start = (captured.size() - n) / 2U;
        double a440 = 0.0;
        double b440 = 0.0;
        double a1760 = 0.0;
        double b1760 = 0.0;
        for (std::size_t i = 0U; i < n; ++i)
        {
            const double w440 = 2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / 44100.0;
            const double w1760 = 2.0 * std::numbers::pi * 1760.0 * static_cast<double>(i) / 44100.0;
            a440 += captured[start + i] * std::cos(w440);
            b440 += captured[start + i] * std::sin(w440);
            a1760 += captured[start + i] * std::cos(w1760);
            b1760 += captured[start + i] * std::sin(w1760);
        }
        const double amp440 = 2.0 * std::hypot(a440, b440) / static_cast<double>(n);
        const double amp1760 = 2.0 * std::hypot(a1760, b1760) / static_cast<double>(n);
        CHECK(amp440 > 6000.0);
        CHECK(amp1760 < 200.0);
    }

    // Mode changes between realtime, time-stretched, and pitch-shifted feeds stay click-free.
    AudioRingResampler r;
    r.Configure(kRate, kPeriod);
    std::uint64_t src = 0U;
    double t = 0.0;
    double next_tick = 0.0;
    double next_pull = static_cast<double>(kPeriod) / static_cast<double>(kRate);
    double remaining = 0.0;
    while (t < 4.0)
    {
        const bool stretch = t >= 1.0 && t < 2.0;
        const bool pitch = t >= 2.0 && t < 3.0;
        const unsigned speed = stretch || pitch ? 4U : 1U;
        if (next_tick <= next_pull)
        {
            t = next_tick;
            for (unsigned v = 0U; v < speed; ++v)
            {
                remaining += 44100.0 / kPal;
                const auto frames = static_cast<std::uint32_t>(remaining);
                remaining -= static_cast<double>(frames);
                for (std::uint32_t i = 0U; i < frames; ++i)
                {
                    const double sample =
                        12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 *
                                           (static_cast<double>(src + i) / 44100.0));
                    in[static_cast<std::size_t>(i) * 2U] =
                        static_cast<std::int16_t>(std::llround(sample));
                    in[(static_cast<std::size_t>(i) * 2U) + 1U] =
                        in[static_cast<std::size_t>(i) * 2U];
                }
                src += frames;
                if (stretch)
                {
                    (void)r.PushTimeStretched(in.data(), frames, speed);
                }
                else if (pitch)
                {
                    (void)r.PushDecimated(in.data(), frames, speed);
                }
                else
                {
                    CHECK(r.Push(in.data(), frames) == frames);
                }
            }
            next_tick += 1.0 / kPal;
        }
        else
        {
            t = next_pull;
            r.ReserveCallbackFrames(kPeriod);
            r.Pull(out.data(), kPeriod, false, 1.0F);
            next_pull += static_cast<double>(kPeriod) / static_cast<double>(kRate);
        }
    }
    CHECK(r.Stats().underruns == 0U);
    CHECK(r.Stats().overflows == 0U);
}

void TestResamplerFractionalPitchShift()
{
    constexpr std::uint32_t kRate = 48000U;
    constexpr std::uint32_t kPeriod = 512U;
    constexpr double kNtscHz = 59.826;
    AudioRingResampler r;
    r.Configure(kRate, kPeriod);
    std::array<std::int16_t, std::size_t{800U} * 2U> in{};
    std::array<std::int16_t, std::size_t{kPeriod} * 2U> out{};
    std::uint64_t src = 0U;
    double t = 0.0;
    double next_tick = 0.0;
    double next_pull = 0.0;
    double remaining = 0.0;
    double pending = 0.0;
    while (t < 3.0)
    {
        const double speed = t < 1.5 ? 1.55 : 2.75;
        if (next_tick <= next_pull)
        {
            t = next_tick;
            pending += speed;
            while (pending >= 1.0)
            {
                pending -= 1.0;
                remaining += 44100.0 / kNtscHz;
                const auto frames = static_cast<std::uint32_t>(remaining);
                remaining -= static_cast<double>(frames);
                for (std::uint32_t i = 0U; i < frames; ++i)
                {
                    const auto s = static_cast<std::int16_t>(
                        std::llround(12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 *
                                                        (static_cast<double>(src + i) / 44100.0))));
                    in[static_cast<std::size_t>(i) * 2U] = s;
                    in[(static_cast<std::size_t>(i) * 2U) + 1U] = s;
                }
                src += frames;
                (void)r.PushPitchShifted(in.data(), frames, speed);
            }
            next_tick += 1.0 / kNtscHz;
        }
        else
        {
            t = next_pull;
            r.ReserveCallbackFrames(kPeriod);
            r.Pull(out.data(), kPeriod, false, 1.0F);
            next_pull += static_cast<double>(kPeriod) / static_cast<double>(kRate);
        }
    }
    CHECK(r.Stats().underruns == 0U);
    CHECK(r.Stats().overflows == 0U);
}

} // namespace

namespace
{
struct RefReverbPreset
{
    const char* name;
    std::uint16_t base_reg;
    std::array<std::uint16_t, 32> regs;
};

constexpr RefReverbPreset kRefRoom = {
    "room",
    0xFB28U,
    {
        0x007DU, 0x005BU, 0x6D80U, 0x54B8U, 0xBED0U, 0x0000U, 0x0000U, 0xBA80U,
        0x5800U, 0x5300U, 0x04D6U, 0x0333U, 0x03F0U, 0x0227U, 0x0374U, 0x01EFU,
        0x0334U, 0x01B5U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x0000U, 0x01B4U, 0x0136U, 0x00B8U, 0x005CU, 0x8000U, 0x8000U,
    },
};

constexpr RefReverbPreset kRefHall = {
    "hall",
    0xD9E0U,
    {
        0x01A5U, 0x0139U, 0x6000U, 0x5000U, 0x4C00U, 0xB800U, 0xBC00U, 0xC000U,
        0x6000U, 0x5C00U, 0x15BAU, 0x11BBU, 0x14C2U, 0x10BDU, 0x11BCU, 0x0DC1U,
        0x11C0U, 0x0DC3U, 0x0DC0U, 0x09C1U, 0x0BC4U, 0x07C1U, 0x0A00U, 0x06CDU,
        0x09C2U, 0x05C1U, 0x05C0U, 0x041AU, 0x0274U, 0x013AU, 0x8000U, 0x8000U,
    },
};

// Tiny wrap region to force multiple cursor/tap wraps within a single block.
constexpr RefReverbPreset kRefTinyWrap = {
    "tiny-wrap",
    0xFFE0U,
    {
        0x0002U, 0x0003U, 0x6D80U, 0x54B8U, 0xBED0U, 0x4000U, 0xC000U, 0xBA80U,
        0x5800U, 0x5300U, 0x0004U, 0x0006U, 0x0002U, 0x0008U, 0x000CU, 0x000EU,
        0x0010U, 0x0012U, 0x0005U, 0x0007U, 0x0009U, 0x000BU, 0x000DU, 0x000FU,
        0x0014U, 0x0016U, 0x0018U, 0x001AU, 0x001CU, 0x001EU, 0x7FFFU, 0x8000U,
    },
};

// Overlapping tap preset (mLSAME == mLCOMB1, mLAPF1 == mRAPF1) with capture-area overlap (mBASE=0).
constexpr RefReverbPreset kRefOverlapCapture = {
    "overlap-capture",
    0x0000U,
    {
        0x0001U, 0x0002U, 0x7FFFU, 0x7FFFU, 0x8000U, 0x4000U, 0xC000U, 0x5555U,
        0x6000U, 0xA000U, 0x0001U, 0x0002U, 0x0001U, 0x0002U, 0x0004U, 0x0005U,
        0x0006U, 0x0007U, 0x0001U, 0x0002U, 0x0008U, 0x0009U, 0x000AU, 0x000BU,
        0x000CU, 0x000DU, 0x0020U, 0x0020U, 0x0040U, 0x0042U, 0x7FFFU, 0x7FFFU,
    },
};

struct ScalarReverbRef
{
    static constexpr std::array<std::int16_t, 20> kTaps = {
        -2,    4,     -20,  70,    -206, 532,  -1232, 2664, -5920, 20492,
        20492, -5920, 2664, -1232, 532,  -206, 70,    -20,  4,     -2,
    };

    std::array<std::uint8_t, kSPURamSize> ram{};
    std::array<std::array<std::array<std::int16_t, 64>, 2>, 2> input_half{};
    std::array<std::array<std::int16_t, 64>, 2> output_ring{};
    std::array<std::uint32_t, 2> output_ticks{};
    std::uint32_t base = 0U;
    std::int32_t span = 0;
    std::uint32_t cursor = 0U;
    std::uint32_t ticks = 0U;
    std::uint16_t capture_pos = 0U;
    std::array<std::uint16_t, 32> regs{};
    bool write_enabled = false;
    std::int16_t rev_vol_l = 0x4000;
    std::int16_t rev_vol_r = 0x4000;

    static std::int32_t Mul15(std::int32_t s, std::uint16_t r) noexcept
    {
        const auto coeff = static_cast<std::int32_t>(static_cast<std::int16_t>(r));
        const auto prod = static_cast<std::int32_t>(static_cast<std::uint32_t>(s) *
                                                    static_cast<std::uint32_t>(coeff));
        return prod >> 15U;
    }

    static std::int32_t NormOff(std::int32_t off, std::int32_t sp) noexcept
    {
        off %= sp;
        return off < 0 ? (off + sp) : off;
    }

    [[nodiscard]] std::int16_t ReadLe(std::uint32_t addr) const noexcept
    {
        std::int16_t v = 0;
        std::memcpy(&v, &ram[addr], sizeof(v));
        return v;
    }

    void WriteLe(std::uint32_t addr, std::int16_t v) noexcept
    {
        std::memcpy(&ram[addr], &v, sizeof(v));
    }

    [[nodiscard]] std::uint32_t Wrap(std::int32_t off) const noexcept
    {
        const std::int32_t rel =
            static_cast<std::int32_t>(cursor) - static_cast<std::int32_t>(base);
        const std::int32_t w = rel + NormOff(off, span);
        return base + static_cast<std::uint32_t>(w >= span ? (w - span) : w);
    }

    std::int16_t Network(int ch, std::int32_t input) noexcept
    {
        const auto c = static_cast<std::size_t>(ch);
        const auto rb = [&](std::size_t idx) { return static_cast<std::int32_t>(regs[idx]) << 3U; };
        const auto rd = [&](std::int32_t off)
        { return static_cast<std::int32_t>(ReadLe(Wrap(off))); };
        const auto wr = [&](std::int32_t off, std::int32_t val)
        {
            if (write_enabled)
            {
                WriteLe(Wrap(off), core::math::Clamp16(val));
            }
        };
        if (write_enabled)
        {
            const std::int32_t v_in = Mul15(input, regs[30U + c]);
            const std::int32_t ms = rb(10U + c);
            const std::int32_t sprev = rd(ms - 2);
            wr(ms, Mul15(v_in + Mul15(rd(rb(16U + c)), regs[7]) - sprev, regs[2]) + sprev);
            const std::int32_t md = rb(18U + c);
            const std::int32_t dprev = rd(md - 2);
            wr(md, Mul15(v_in + Mul15(rd(rb(24U + (c ^ 1U))), regs[7]) - dprev, regs[2]) + dprev);
        }
        std::int32_t comb = Mul15(rd(rb(12U + c)), regs[3]);
        comb += Mul15(rd(rb(14U + c)), regs[4]);
        comb += Mul15(rd(rb(20U + c)), regs[5]);
        comb += Mul15(rd(rb(22U + c)), regs[6]);
        const std::int32_t d_apf1 =
            (static_cast<std::int32_t>(regs[26U + c]) - static_cast<std::int32_t>(regs[0])) << 3U;
        const std::int32_t delayed1 = rd(d_apf1);
        const std::int32_t next1 = comb - Mul15(delayed1, regs[8]);
        wr(rb(26U + c), next1);
        const std::int32_t apf1 = Mul15(next1, regs[8]) + delayed1;
        const std::int32_t d_apf2 =
            (static_cast<std::int32_t>(regs[28U + c]) - static_cast<std::int32_t>(regs[1])) << 3U;
        const std::int32_t delayed2 = rd(d_apf2);
        const std::int32_t next2 = apf1 - Mul15(delayed2, regs[9]);
        wr(rb(28U + c), next2);
        return core::math::Clamp16(Mul15(next2, regs[9]) + delayed2);
    }

    [[nodiscard]] std::int32_t Downsample(int ch, std::uint32_t centre) const noexcept
    {
        const auto c = static_cast<std::size_t>(ch);
        const std::uint32_t first_slot = (centre - 19U) & 63U;
        const std::uint32_t tap_parity = first_slot & 1U;
        const std::uint32_t start = first_slot >> 1U;
        const std::uint32_t center_slot = (centre & 63U) >> 1U;
        const std::int16_t* s = &input_half[c][tap_parity][start];
        std::int32_t fir = 0;
        for (int i = 0; i < 10; ++i)
        {
            fir += static_cast<std::int32_t>(kTaps[static_cast<std::size_t>(i)]) *
                   (static_cast<std::int32_t>(s[i]) + static_cast<std::int32_t>(s[19 - i]));
        }
        const std::int64_t acc =
            (static_cast<std::int64_t>(input_half[c][tap_parity ^ 1U][center_slot]) << 15U) + fir;
        return core::math::Clamp16(static_cast<std::int32_t>(acc >> 16U));
    }

    [[nodiscard]] std::int32_t Upsample(int ch, bool on_out) const noexcept
    {
        const auto c = static_cast<std::size_t>(ch);
        const std::uint32_t t = output_ticks[c];
        if (on_out)
        {
            return output_ring[c][(t - 10U) & 31U];
        }
        const std::int16_t* s = &output_ring[c][(t - 20U) & 31U];
        std::int32_t acc = 0;
        for (int i = 0; i < 10; ++i)
        {
            acc += static_cast<std::int32_t>(kTaps[static_cast<std::size_t>(i)]) *
                   (static_cast<std::int32_t>(s[i]) + static_cast<std::int32_t>(s[19 - i]));
        }
        return core::math::Clamp16(acc >> 15U);
    }

    void Configure(const RefReverbPreset& preset, bool write_en) noexcept
    {
        regs = preset.regs;
        const std::uint32_t raw = (static_cast<std::uint32_t>(preset.base_reg) << 3U) &
                                  static_cast<std::uint32_t>(kSPURamSize - 1U);
        base = std::min<std::uint32_t>(raw, static_cast<std::uint32_t>(kSPURamSize - 2U)) & ~1U;
        span = static_cast<std::int32_t>(kSPURamSize - base);
        cursor = base;
        write_enabled = write_en;
    }

    void PullSamples(std::int16_t* out, int frames, const std::int16_t* cd_in) noexcept
    {
        for (int i = 0; i < frames; ++i)
        {
            const std::int16_t cd_l = cd_in[static_cast<std::size_t>(i) * 2U];
            const std::int16_t cd_r = cd_in[(static_cast<std::size_t>(i) * 2U) + 1U];
            const auto rl = static_cast<std::int16_t>(Mul15(cd_l, 0x7FFFU));
            const auto rr = static_cast<std::int16_t>(Mul15(cd_r, 0x7FFFU));
            const std::uint32_t n = ticks;
            const int ch = static_cast<int>(n & 1U);
            const std::uint32_t parity = n & 1U;
            const std::uint32_t half_idx = (n >> 1U) & 31U;
            input_half[0][parity][half_idx] = rl;
            input_half[0][parity][half_idx + 32U] = rl;
            input_half[1][parity][half_idx] = rr;
            input_half[1][parity][half_idx + 32U] = rr;
            const std::int32_t ds = Downsample(ch, n - 19U);
            const std::uint32_t slot = output_ticks[static_cast<std::size_t>(ch)]++;
            const std::uint32_t out_idx = slot & 31U;
            const std::int16_t rev_out = Network(ch, ds);
            output_ring[static_cast<std::size_t>(ch)][out_idx] = rev_out;
            output_ring[static_cast<std::size_t>(ch)][out_idx + 32U] = rev_out;
            if (ch == 1)
            {
                cursor += 2U;
                if (cursor >= kSPURamSize || cursor < base)
                {
                    cursor = base;
                }
            }
            const std::int32_t ro_l = Upsample(0, ch == 1);
            const std::int32_t ro_r = Upsample(1, ch == 0);
            out[static_cast<std::size_t>(i) * 2U] =
                core::math::Clamp16(Mul15(ro_l, static_cast<std::uint16_t>(rev_vol_l)));
            out[(static_cast<std::size_t>(i) * 2U) + 1U] =
                core::math::Clamp16(Mul15(ro_r, static_cast<std::uint16_t>(rev_vol_r)));
            WriteLe((0U * 0x400U) | capture_pos, cd_l);
            WriteLe((1U * 0x400U) | capture_pos, cd_r);
            WriteLe((2U * 0x400U) | capture_pos, 0);
            WriteLe((3U * 0x400U) | capture_pos, 0);
            capture_pos = static_cast<std::uint16_t>((capture_pos + 2U) & 0x3FFU);
            ++ticks;
        }
    }
};

struct CdStreamCtx
{
    const std::int16_t* data = nullptr;
    std::size_t pos = 0U;
    std::size_t total_frames = 0U;
};

CdStreamCtx s_cd_stream{};

std::size_t PullCdStream(std::int16_t* dst, std::size_t frames)
{
    const std::size_t avail = s_cd_stream.total_frames - s_cd_stream.pos;
    const std::size_t take = std::min(frames, avail);
    if (take > 0U)
    {
        std::memcpy(dst, s_cd_stream.data + (s_cd_stream.pos * 2U),
                    take * 2U * sizeof(std::int16_t));
        s_cd_stream.pos += take;
    }
    return take;
}

void FillPseudoRandomStereo(std::vector<std::int16_t>& pcm, std::uint32_t seed)
{
    std::uint32_t x = seed;
    for (std::int16_t& s : pcm)
    {
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        // Include full-scale extremes alongside quiet signals.
        s = static_cast<std::int16_t>(x & 0xFFFFU);
    }
}

void SeedReverbRam(SPU& spu, ScalarReverbRef& ref)
{
    std::uint32_t x = 0x9E3779B9U;
    for (std::uint32_t addr = ref.base; addr < kSPURamSize; ++addr)
    {
        x = (x * 1664525U) + 1013904223U;
        const auto byte = static_cast<std::uint8_t>(x >> 24U);
        ref.ram[addr] = byte;
        spu.Ram()[addr] = byte;
    }
}

void ConfigureReverbDiffPair(SPU& spu, ScalarReverbRef& ref, const RefReverbPreset& preset,
                             bool write_enabled, bool odd_start_tick)
{
    spu.Init();
    spu.WriteReg(0x180U, 0x0000U);
    spu.WriteReg(0x182U, 0x0000U);
    spu.WriteReg(kRegRevVolL, 0x4000U);
    spu.WriteReg(kRegRevVolR, 0x4000U);
    spu.WriteReg(0x1B0U, 0x7FFFU);
    spu.WriteReg(0x1B2U, 0x7FFFU);
    spu.WriteReg(kRegSPUCnt, 0xC005U);
    if (odd_start_tick)
    {
        std::array<std::int16_t, 2> one{};
        spu.PullSamples(one.data(), 1, nullptr);
        ref.ticks = 1U;
        ref.capture_pos = 2U;
    }
    for (std::size_t i = 0U; i < preset.regs.size(); ++i)
    {
        spu.WriteReg(kRegRevStart + static_cast<std::uint32_t>(i * 2U), preset.regs[i]);
    }
    spu.WriteReg(kRegRevBase, preset.base_reg);
    spu.WriteReg(kRegSPUCnt, write_enabled ? 0xC085U : 0xC005U);
    ref.Configure(preset, write_enabled);
    SeedReverbRam(spu, ref);
}

void VerifyReverbPresetDifferential(const RefReverbPreset& preset, bool write_enabled,
                                    bool odd_start_tick)
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    auto ref_owner = test_util::MakeOnHeap<ScalarReverbRef>();
    ScalarReverbRef& ref = *ref_owner;
    ConfigureReverbDiffPair(spu, ref, preset, write_enabled, odd_start_tick);

    constexpr std::array<int, 11> kBlockSizes = {1, 2, 3, 7, 15, 63, 64, 65, 255, 256, 513};
    std::size_t total_frames = 0U;
    for (int sz : kBlockSizes)
    {
        total_frames += static_cast<std::size_t>(sz);
    }
    std::vector<std::int16_t> cd_in(total_frames * 2U);
    FillPseudoRandomStereo(cd_in, 0xCAFEBABEU ^ (write_enabled ? 1U : 0U) ^
                                      (odd_start_tick ? 2U : 0U) ^ preset.base_reg);
    constexpr std::size_t kSilentFrames = std::size_t{256U} * 4U;
    cd_in.resize((total_frames + kSilentFrames) * 2U, 0);
    s_cd_stream = {.data = cd_in.data(), .pos = 0U, .total_frames = total_frames + kSilentFrames};

    std::vector<std::int16_t> opt_out(cd_in.size(), 0);
    std::vector<std::int16_t> ref_out(cd_in.size(), 0);
    std::size_t offset = 0U;
    for (int sz : kBlockSizes)
    {
        spu.PullSamples(opt_out.data() + (offset * 2U), sz, PullCdStream);
        ref.PullSamples(ref_out.data() + (offset * 2U), sz, cd_in.data() + (offset * 2U));
        offset += static_cast<std::size_t>(sz);
    }
    for (int b = 0; b < 4; ++b)
    {
        spu.PullSamples(opt_out.data() + (offset * 2U), 256, PullCdStream);
        ref.PullSamples(ref_out.data() + (offset * 2U), 256, cd_in.data() + (offset * 2U));
        offset += 256U;
    }
    int max_lsb_diff = 0;
    for (std::size_t i = 0U; i < opt_out.size(); ++i)
    {
        max_lsb_diff = std::max(
            max_lsb_diff, std::abs(static_cast<int>(opt_out[i]) - static_cast<int>(ref_out[i])));
    }
    if (max_lsb_diff != 0)
    {
        std::fprintf(stderr, "reverb diff preset=%s write=%d odd=%d max_lsb=%d\n", preset.name,
                     write_enabled ? 1 : 0, odd_start_tick ? 1 : 0, max_lsb_diff);
    }
    CHECK(max_lsb_diff == 0);
    CHECK(std::memcmp(spu.Ram() + ref.base, ref.ram.data() + ref.base, kSPURamSize - ref.base) ==
          0);
}

void VerifyReverbDormantInvalidation()
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    auto ref_owner = test_util::MakeOnHeap<ScalarReverbRef>();
    ScalarReverbRef& ref = *ref_owner;
    spu.Init();
    for (std::size_t i = 0U; i < kRefRoom.regs.size(); ++i)
    {
        spu.WriteReg(kRegRevStart + static_cast<std::uint32_t>(i * 2U), kRefRoom.regs[i]);
    }
    spu.WriteReg(kRegRevBase, kRefRoom.base_reg);
    spu.WriteReg(0x180U, 0x0000U);
    spu.WriteReg(0x182U, 0x0000U);
    spu.WriteReg(kRegRevVolL, 0x4000U);
    spu.WriteReg(kRegRevVolR, 0x4000U);
    spu.WriteReg(0x1B0U, 0x7FFFU);
    spu.WriteReg(0x1B2U, 0x7FFFU);
    spu.WriteReg(kRegSPUCnt, 0xC085U);
    ref.Configure(kRefRoom, true);
    std::array<std::int16_t, 512> opt_buf{};
    std::array<std::int16_t, 512> ref_buf{};
    std::array<std::int16_t, 512> zeros{};
    for (int i = 0; i < 4; ++i)
    {
        spu.PullSamples(opt_buf.data(), 256, nullptr);
        ref.PullSamples(ref_buf.data(), 256, zeros.data());
        CHECK(opt_buf == ref_buf);
    }
    const std::int16_t impulse = 12345;
    spu.MemWrite(ref.base + 0x100U, &impulse, sizeof(impulse));
    ref.WriteLe(ref.base + 0x100U, impulse);
    bool saw_nonzero = false;
    for (int i = 0; i < 16; ++i)
    {
        spu.PullSamples(opt_buf.data(), 256, nullptr);
        ref.PullSamples(ref_buf.data(), 256, zeros.data());
        CHECK(opt_buf == ref_buf);
        saw_nonzero |= std::ranges::any_of(opt_buf, [](std::int16_t s) { return s != 0; });
    }
    CHECK(saw_nonzero);
    spu.WriteReg(0x1A6U, static_cast<std::uint16_t>((ref.base + 0x200U) >> 3U));
    spu.WriteReg(0x1A8U, 0x4000U);
    ref.WriteLe(ref.base + 0x200U, 0x4000);
    spu.PullSamples(opt_buf.data(), 256, nullptr);
    ref.PullSamples(ref_buf.data(), 256, zeros.data());
    CHECK(opt_buf == ref_buf);
}

void TestSPUReverbDifferentialBitExact()
{
    const std::array<RefReverbPreset, 3> presets = {
        kRefRoom,
        kRefTinyWrap,
        kRefOverlapCapture,
    };
    for (const auto& preset : presets)
    {
        for (const bool write_enabled : {false, true})
        {
            for (const bool odd_start : {false, true})
            {
                VerifyReverbPresetDifferential(preset, write_enabled, odd_start);
            }
        }
    }
    VerifyReverbDormantInvalidation();
}

void CheckReverbSimdWindow(const std::array<std::int16_t, 20>& win,
                           std::span<const ReverbSimdKernel> kernels)
{
    const std::int32_t expected = ReverbFirDot20ForTest(win.data(), ReverbSimdKernel::Scalar);
    for (const ReverbSimdKernel kernel : kernels)
    {
        if (IsReverbSimdKernelSupported(kernel))
        {
            CHECK(ReverbFirDot20ForTest(win.data(), kernel) == expected);
        }
    }
}

void TestSPUReverbSimdKernelParity()
{
    const ReverbSimdKernel active = ActiveReverbSimdKernel();
    CHECK(IsReverbSimdKernelSupported(active));
    const std::array<ReverbSimdKernel, 5> kernels = {
        ReverbSimdKernel::Auto, ReverbSimdKernel::Scalar, ReverbSimdKernel::Sse2,
        ReverbSimdKernel::Avx2, ReverbSimdKernel::Neon,
    };
    std::array<std::int16_t, 20> win{};
    CheckReverbSimdWindow(win, kernels);
    win.fill(-32768);
    CheckReverbSimdWindow(win, kernels);
    win.fill(32767);
    CheckReverbSimdWindow(win, kernels);
    for (std::size_t i = 0U; i < win.size(); ++i)
    {
        win[i] = (i & 1U) == 0U ? std::int16_t{-32768} : std::int16_t{32767};
    }
    CheckReverbSimdWindow(win, kernels);
    for (std::size_t tap = 0U; tap < win.size(); ++tap)
    {
        win.fill(0);
        win[tap] = -32768;
        CheckReverbSimdWindow(win, kernels);
        win[tap] = 32767;
        CheckReverbSimdWindow(win, kernels);
    }
    std::uint32_t x = 0x51A7C3D9U;
    for (int iter = 0; iter < 256; ++iter)
    {
        for (std::int16_t& s : win)
        {
            x ^= x << 13U;
            x ^= x >> 17U;
            x ^= x << 5U;
            s = static_cast<std::int16_t>(x & 0xFFFFU);
        }
        CheckReverbSimdWindow(win, kernels);
    }
    const core::os::CPUFeatureSet saved = core::os::CPUFeatures();
    core::os::SetCPUFeatures({});
    CHECK(ActiveReverbSimdKernel() == ReverbSimdKernel::Scalar);

    // Verify 0-LSB Gaussian voice mix-add parity across Scalar, SSE2, and AVX2 kernels.
    auto render_voice_block =
        [&](const core::os::CPUFeatureSet& feats) -> std::array<std::int16_t, 512>
    {
        core::os::SetCPUFeatures(feats);
        auto spu_owner = test_util::MakeOnHeap<SPU>();
        SPU& spu = *spu_owner;
        spu.Init();
        spu.WriteReg(kRegMainVolL, 0x3FFFU);
        spu.WriteReg(kRegMainVolL + 2U, 0x3FFFU);
        spu.WriteReg(kRegSPUCnt, 0xC000U);
        const std::array<std::uint8_t, 16> adpcm = {0x10U, 0x02U, 0x7FU, 0x80U, 0x7FU, 0x80U,
                                                    0x5AU, 0xA5U, 0x3CU, 0xC3U, 0x7FU, 0x80U,
                                                    0x66U, 0x99U, 0x7FU, 0x80U};
        spu.MemWrite(0x1000U, adpcm.data(), adpcm.size());
        spu.WriteReg(0x00U, 0x3FFFU);
        spu.WriteReg(0x02U, 0x2AAAU);
        spu.WriteReg(0x04U, 0x1357U);
        spu.WriteReg(0x06U, 0x0200U);
        spu.WriteReg(0x08U, 0x00FFU);
        spu.WriteReg(0x0AU, 0x1FC0U);
        spu.WriteReg(kRegKeyOnLo, 0x0001U);
        std::array<std::int16_t, 512> out{};
        spu.PullSamples(out.data(), 256, nullptr);
        return out;
    };
    const auto scalar_out = render_voice_block({});
    if (saved.sse2)
    {
        core::os::CPUFeatureSet sse2_only{};
        sse2_only.sse2 = true;
        CHECK(render_voice_block(sse2_only) == scalar_out);
    }
    if (saved.avx2)
    {
        CHECK(render_voice_block(saved) == scalar_out);
    }

    core::os::SetCPUFeatures(saved);
    CHECK(ActiveReverbSimdKernel() == active);
}

void TestSPUReverbStudioHdMode()
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    CHECK(spu.GetReverbQuality() == ReverbQuality::Hardware);
    spu.SetReverbQuality(ReverbQuality::StudioHd);
    CHECK(spu.GetReverbQuality() == ReverbQuality::StudioHd);
    for (std::size_t i = 0U; i < kRefHall.regs.size(); ++i)
    {
        spu.WriteReg(kRegRevStart + static_cast<std::uint32_t>(i * 2U), kRefHall.regs[i]);
    }
    spu.WriteReg(kRegRevBase, kRefHall.base_reg);
    spu.WriteReg(0x180U, 0x0000U);
    spu.WriteReg(0x182U, 0x0000U);
    spu.WriteReg(kRegRevVolL, 0x7FFFU);
    spu.WriteReg(kRegRevVolR, 0x7FFFU);
    spu.WriteReg(0x1B0U, 0x7FFFU);
    spu.WriteReg(0x1B2U, 0x7FFFU);
    spu.WriteReg(kRegSPUCnt, 0xC085U);

    // Drive stereo impulse then silence; verify lush stereo tail exists and decays.
    std::vector<std::int16_t> cd(std::size_t{256U} * 2U, 16000);
    s_cd_stream = {.data = cd.data(), .pos = 0U, .total_frames = 256U};
    std::array<std::int16_t, 512> out{};
    spu.PullSamples(out.data(), 256, PullCdStream);
    int peak = 0;
    bool stereo_diff = false;
    for (int i = 0; i < 64; ++i)
    {
        spu.PullSamples(out.data(), 256, nullptr);
        for (std::size_t f = 0U; f < 256U; ++f)
        {
            const int l = out[f * 2U];
            const int r = out[(f * 2U) + 1U];
            peak = std::max({peak, std::abs(l), std::abs(r)});
            stereo_diff |= (l != r);
        }
    }
    CHECK(peak > 100);
    CHECK(stereo_diff);

    // With dry volume at zero, the first isolated echo exposes the wet pole.
    // Remove the known master DC blocker from the first two impulse samples.
    spu.SetReverbQuality(ReverbQuality::Hardware);
    spu.SetReverbQuality(ReverbQuality::StudioHd);
    spu.SetMixQuality(MixQuality::StudioFloat32);
    cd.assign(2U, 24000);
    s_cd_stream = {.data = cd.data(), .pos = 0U, .total_frames = 1U};
    std::array<float, 4096U> wet{};
    spu.PullSamplesFloat(wet.data(), 2048, PullCdStream);
    s_cd_stream = {};
    const auto echo = std::ranges::find_if(wet, [](float x) { return std::abs(x) > 1e-6F; });
    CHECK(echo < wet.end() - 2);
    if (echo >= wet.end() - 2)
    {
        return;
    }
    const double dc = std::exp(-2.0 * std::numbers::pi * detail::kDcBlockCutoffHz / kSPUSampleRate);
    const double pole = 2.0 + static_cast<double>(echo[2] / echo[0]) - dc;
    const double cutoff =
        std::atan((1.0 - pole) / (1.0 + pole)) * kSPUSampleRate / std::numbers::pi;
    CHECK(std::abs(cutoff - 240.0) < 1.0);
    std::printf("StudioHd wet cutoff %.2f Hz\n", cutoff);
    spu.SetMixQuality(MixQuality::Hardware16);

    // Switch back to Hardware cleanly.
    spu.SetReverbQuality(ReverbQuality::Hardware);
    CHECK(spu.GetReverbQuality() == ReverbQuality::Hardware);
}

void SetupVanillaTwoVoiceScene(SPU& spu)
{
    spu.Init();
    const auto blk0 = MakeAdpcmBlock(0x02U, 0x06U, 0x5AU);
    const auto blk1 = MakeAdpcmBlock(0x13U, 0x03U, 0x37U);
    spu.MemWrite(0x1000U, blk0.data(), 16U);
    spu.MemWrite(0x1010U, blk1.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1400U, 0x00FFU, 0x0000U);
    SetupBasicVoice(spu, 1U, 0x1000U, 0x0C80U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 0x0003U);
    spu.WriteReg(kRegSPUCnt, 0xC001U);
}

void TestSPUVanillaBitExactness()
{
    auto ref_owner = test_util::MakeOnHeap<SPU>();
    SPU& ref = *ref_owner;
    SetupVanillaTwoVoiceScene(ref);
    CHECK(ref.GetVoiceInterpolation() == VoiceInterpolation::Gaussian);
    CHECK(ref.GetMixQuality() == MixQuality::Hardware16);
    CHECK(ref.GetStereoWidth() == 1.0F);
    std::array<std::int16_t, 1024> ref_out{};
    ref.PullSamples(ref_out.data(), 512, nullptr);

    auto test_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *test_owner;
    SetupVanillaTwoVoiceScene(spu);
    spu.SetVoiceInterpolation(VoiceInterpolation::Sinc8);
    spu.SetMixQuality(MixQuality::StudioFloat32);
    spu.SetStereoWidth(1.5F);
    spu.SetVoiceInterpolation(VoiceInterpolation::Gaussian);
    spu.SetMixQuality(MixQuality::Hardware16);
    spu.SetStereoWidth(1.0F);
    std::array<std::int16_t, 1024> test_out{};
    spu.PullSamples(test_out.data(), 512, nullptr);
    CHECK(test_out == ref_out);

    std::vector<std::uint8_t> snap(SPU::SnapshotSize());
    spu.SetVoiceInterpolation(VoiceInterpolation::Sinc8);
    CHECK(spu.CaptureSnapshot(snap.data(), snap.size()));
    auto restored_owner = test_util::MakeOnHeap<SPU>();
    SPU& restored = *restored_owner;
    restored.Init();
    CHECK(restored.RestoreSnapshot(snap.data(), snap.size()));
    std::array<std::int16_t, 512> a{};
    std::array<std::int16_t, 512> b{};
    spu.SetVoiceInterpolation(VoiceInterpolation::Gaussian);
    restored.SetVoiceInterpolation(VoiceInterpolation::Gaussian);
    spu.PullSamples(a.data(), 256, nullptr);
    restored.PullSamples(b.data(), 256, nullptr);
    CHECK(a == b);
}

double MeasureSpuVoiceRms(VoiceInterpolation mode, double sine_freq_hz, std::uint16_t pitch)
{
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    spu.SetVoiceInterpolation(mode);
    spu.SetMixQuality(MixQuality::StudioFloat32);
    constexpr std::size_t kBlocks = 16U;
    std::array<std::uint8_t, kBlocks * 16U> ram_buf{};
    const double omega = (2.0 * std::numbers::pi * sine_freq_hz) / 44100.0;
    for (std::size_t b = 0U; b < kBlocks; ++b)
    {
        std::uint8_t* blk = &ram_buf[b * 16U];
        blk[0] = 0x00U;
        blk[1] = (b + 1U == kBlocks) ? 0x03U : 0x00U;
        if (b == 0U)
        {
            blk[1] |= 0x04U;
        }
        for (std::size_t i = 0U; i < 14U; ++i)
        {
            const std::size_t s0 = (b * 28U) + (i * 2U);
            const auto q0 = std::clamp(
                static_cast<int>(std::llround(6.0 * std::sin(omega * static_cast<double>(s0)))), -7,
                7);
            const auto q1 = std::clamp(static_cast<int>(std::llround(
                                           6.0 * std::sin(omega * static_cast<double>(s0 + 1U)))),
                                       -7, 7);
            blk[2U + i] = static_cast<std::uint8_t>((q0 & 0x0F) | ((q1 & 0x0F) << 4U));
        }
    }
    spu.MemWrite(0x2000U, ram_buf.data(), static_cast<std::uint32_t>(ram_buf.size()));
    SetupBasicVoice(spu, 0U, 0x2000U, pitch, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    spu.WriteReg(kRegSPUCnt, 0xC000U);
    std::array<float, 512> skip{};
    spu.PullSamplesFloat(skip.data(), 256, nullptr);
    std::array<float, 2048> out{};
    spu.PullSamplesFloat(out.data(), 1024, nullptr);
    double sum_sq = 0.0;
    for (std::size_t f = 0U; f < 1024U; ++f)
    {
        const auto v = static_cast<double>(out[f * 2U]);
        sum_sq += v * v;
    }
    return std::sqrt(sum_sq / 1024.0);
}

void TestSPUVoiceInterpolationFrequencyResponse()
{
    const double g_1k = MeasureSpuVoiceRms(VoiceInterpolation::Gaussian, 1000.0, 0x1600U);
    const double c_1k = MeasureSpuVoiceRms(VoiceInterpolation::CubicHermite, 1000.0, 0x1600U);
    const double s_1k = MeasureSpuVoiceRms(VoiceInterpolation::Sinc8, 1000.0, 0x1600U);
    const double g_15k = MeasureSpuVoiceRms(VoiceInterpolation::Gaussian, 12000.0, 0x1400U);
    const double c_15k = MeasureSpuVoiceRms(VoiceInterpolation::CubicHermite, 12000.0, 0x1400U);
    const double s_15k = MeasureSpuVoiceRms(VoiceInterpolation::Sinc8, 12000.0, 0x1400U);
    const auto to_db = [](double v, double ref)
    { return 20.0 * std::log10(std::max(v / ref, 1e-9)); };
    const double g_db = to_db(g_15k, g_1k);
    const double c_db = to_db(c_15k, c_1k);
    const double s_db = to_db(s_15k, s_1k);
    std::printf(
        "interpolation 12kHz response @1.25x (vs 1kHz): Gaussian=%.2f dB, CubicHermite=%.2f "
        "dB, Sinc8=%.2f dB\n",
        g_db, c_db, s_db);
    CHECK((g_1k > 0.01 && c_1k > 0.01 && s_1k > 0.01));
    CHECK(c_db > g_db + 1.0);
    CHECK(s_db > g_db + 1.0);
}

void CheckSoftLimiterAndDcBlocker()
{
    constexpr float kThr = 0.84139514F;
    std::array<float, 10> test_vals = {0.0F, 0.25F, -0.5F, kThr,  -kThr,
                                       1.0F, -1.0F, 2.0F,  10.0F, 24.0F};
    ApplySoftLimiterFloatForTest(test_vals.data(), test_vals.size(), ReverbSimdKernel::Auto);
    CHECK(test_vals[0] == 0.0F);
    CHECK(core::math::NearlyEqual(test_vals[1], 0.25F));
    CHECK(core::math::NearlyEqual(test_vals[2], -0.5F));
    CHECK(core::math::NearlyEqual(test_vals[3], kThr));
    CHECK(core::math::NearlyEqual(test_vals[4], -kThr));
    CHECK((test_vals[5] > kThr && test_vals[5] < 1.0F));
    CHECK((test_vals[6] < -kThr && test_vals[6] > -1.0F));
    CHECK((test_vals[7] > test_vals[5] && test_vals[7] < test_vals[8]));
    CHECK((test_vals[8] < test_vals[9] && test_vals[9] < 1.0F));

    constexpr std::size_t kDcFrames = 4096U;
    std::vector<float> dc_buf(kDcFrames * 2U, 0.5F);
    std::array<float, 2> x_prev{};
    std::array<float, 2> y_prev{};
    ApplyDcBlockerFloatForTest(dc_buf.data(), kDcFrames, x_prev, y_prev);
    const std::size_t last_frame = (kDcFrames - 1U) * 2U;
    CHECK(std::fabs(dc_buf[last_frame]) < 0.005F);
    CHECK(std::fabs(dc_buf[last_frame + 1U]) < 0.005F);
}

// Independent 4x Blackman-windowed reconstruction, including block boundaries.
double ReconstructedPeak(std::span<const float> stereo)
{
    constexpr int kHalf = 24;
    double peak = 0.0;
    for (int phase = 0; phase < 4; ++phase)
    {
        std::array<double, 2 * kHalf> taps{};
        for (int i = 1 - kHalf; i <= kHalf; ++i)
        {
            const double x = std::numbers::pi * (i - phase * 0.25);
            const double window = 0.42 + 0.5 * std::cos(x / kHalf) + 0.08 * std::cos(2 * x / kHalf);
            taps[static_cast<std::size_t>(i + kHalf - 1)] =
                x == 0.0 ? 1.0 : window * std::sin(x) / x;
        }
        for (std::size_t i = 0U; i + 2U * taps.size() <= stereo.size(); ++i)
        {
            double sample = 0.0;
            for (std::size_t j = 0U; j < taps.size(); ++j)
            {
                sample += stereo[i + 2U * j] * taps[j];
            }
            peak = std::max(peak, std::abs(sample));
        }
    }
    return peak;
}

void TestSPUStudioFloat32HeadroomAndDcBlocker()
{
    CheckSoftLimiterAndDcBlocker();
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.Init();
    spu.SetMixQuality(MixQuality::StudioFloat32);
    spu.SetVoiceInterpolation(VoiceInterpolation::Sinc8);
    spu.SetReverbQuality(ReverbQuality::StudioHd);
    for (std::size_t i = 0U; i < kRefHall.regs.size(); ++i)
    {
        spu.WriteReg(kRegRevStart + static_cast<std::uint32_t>(2U * i), kRefHall.regs[i]);
    }
    spu.WriteReg(kRegRevBase, kRefHall.base_reg);
    auto hot_blk = MakeAdpcmBlock(0x00U, 0x07U, 0x77U);
    std::fill(hot_blk.begin() + 9, hot_blk.end(), 0x99U);
    spu.MemWrite(0x1000U, hot_blk.data(), 16U);
    for (std::uint32_t v = 0U; v < 24U; ++v)
    {
        SetupBasicVoice(spu, v, 0x1000U, 0x1000U + static_cast<std::uint16_t>(v * 0x40U), 0x00FFU,
                        0x0000U);
        spu.WriteReg((v * kVoiceStride) + 0x0CU, 0x7FFFU);
    }
    spu.WriteReg(kRegKeyOnLo, 0xFFFFU);
    spu.WriteReg(0x18AU, 0x00FFU);
    spu.WriteReg(kRegEonLo, 0xFFFFU);
    spu.WriteReg(0x19AU, 0x00FFU);
    spu.WriteReg(kRegRevVolL, 0x3FFFU);
    spu.WriteReg(kRegRevVolR, 0x3FFFU);
    spu.WriteReg(kRegSPUCnt, 0xC080U);
    constexpr int kFrames = 12288;
    std::vector<float> hot_out(2U * kFrames);
    spu.PullSamplesFloat(hot_out.data(), kFrames, nullptr);
    float peak = 0.0F;
    bool all_finite = true;
    for (float sample : hot_out)
    {
        all_finite &= std::isfinite(sample);
        peak = std::max(peak, std::fabs(sample));
    }
    CHECK(all_finite);
    CHECK((peak > 0.80F && peak <= 0.891251F));
    const double dbtp = 20.0 * std::log10(ReconstructedPeak(hot_out));
    CHECK(dbtp <= -1.0);
    std::printf("24-voice Studio + hall peak %.5f, %.3f dBTP\n", static_cast<double>(peak), dbtp);

    // Quarter-rate signal offset by half a sample. Its PCM peak is below
    // the device knee, but the reconstructed peak exceeds full scale.
    std::array<float, 2048U> intersample{};
    for (std::size_t i = 0U; i < intersample.size(); i += 2U)
    {
        intersample[i] = (i & 4U) ? -0.8F : 0.8F;
        intersample[i + 1U] = intersample[i] * 0.5F;
    }
    CHECK(ReconstructedPeak(intersample) > 1.1);
    auto split = intersample;
    std::array<float, 192U> history{};
    MasterStudioOutput(intersample, history, 48000U);
    history = {};
    for (std::size_t offset = 0U; offset < split.size(); offset += 62U)
    {
        MasterStudioOutput(
            std::span(split).subspan(offset, std::min<std::size_t>(62U, split.size() - offset)),
            history, 48000U);
    }
    CHECK(split == intersample);
    CHECK(ReconstructedPeak(split) <= 0.891251);
    CHECK(split[1024U] > 0.5F);
    CHECK(split[1025U] == split[1024U] * 0.5F);
    history = {};
    split.fill(0.25F);
    MasterStudioOutput(split, history, 48000U);
    CHECK(std::ranges::all_of(std::span(split).first<128U>(), [](float x) { return x == 0.0F; }));
    CHECK(
        std::ranges::all_of(std::span(split).subspan<128U>(), [](float x) { return x == 0.25F; }));
}

void TestSPUStereoWidthMatrix()
{
    constexpr std::size_t kFrames = 17U; // odd count exercises scalar tail
    std::array<float, kFrames * 2U> orig{};
    for (std::size_t i = 0U; i < kFrames; ++i)
    {
        orig[i * 2U] = 0.4F + (0.01F * static_cast<float>(i));
        orig[(i * 2U) + 1U] = -0.2F + (0.005F * static_cast<float>(i));
    }

    // 0.0 -> mono (L == R)
    auto mono = orig;
    ApplyStereoWidthFloatForTest(mono.data(), kFrames, 0.0F, ReverbSimdKernel::Auto);
    for (std::size_t i = 0U; i < kFrames; ++i)
    {
        CHECK(core::math::NearlyEqual(mono[i * 2U], mono[(i * 2U) + 1U]));
    }

    // 1.0 -> bit-exact identity
    auto identity = orig;
    ApplyStereoWidthFloatForTest(identity.data(), kFrames, 1.0F, ReverbSimdKernel::Auto);
    CHECK(identity == orig);

    // 1.5 -> side energy scales by 1.5x
    auto wide = orig;
    ApplyStereoWidthFloatForTest(wide.data(), kFrames, 1.5F, ReverbSimdKernel::Auto);
    double side_orig = 0.0;
    double side_wide = 0.0;
    for (std::size_t i = 0U; i < kFrames; ++i)
    {
        const double so = 0.5 * (static_cast<double>(orig[i * 2U]) - orig[(i * 2U) + 1U]);
        const double sw = 0.5 * (static_cast<double>(wide[i * 2U]) - wide[(i * 2U) + 1U]);
        side_orig += so * so;
        side_wide += sw * sw;
    }
    const double ratio = std::sqrt(side_wide / side_orig);
    CHECK(core::math::NearlyEqual(ratio, 1.5, 1e-5));

    // Clamp check on Spu setters
    auto spu_owner = test_util::MakeOnHeap<SPU>();
    SPU& spu = *spu_owner;
    spu.SetStereoWidth(-1.0F);
    CHECK(spu.GetStereoWidth() == 0.0F);
    spu.SetStereoWidth(3.0F);
    CHECK(spu.GetStereoWidth() == 1.5F);
}

void TestSPUDspSimdKernelParity()
{
    constexpr std::array<ReverbSimdKernel, 4> kKernels = {
        ReverbSimdKernel::Scalar,
        ReverbSimdKernel::Sse2,
        ReverbSimdKernel::Avx2,
        ReverbSimdKernel::Neon,
    };
    const std::array<std::int16_t, 8> samples = {-12345, 4321, -777,  19876,
                                                 -25000, 1200, 31000, -4096};
    const std::array<float, 8> weights = {-0.02F, 0.07F,  -0.18F, 0.63F,
                                          0.63F,  -0.18F, 0.07F,  -0.02F};
    const float ref_sinc =
        Sinc8DotForTest(samples.data(), weights.data(), ReverbSimdKernel::Scalar);
    const float ref_cubic = CubicHermiteDotForTest(samples.data(), 0.37F, ReverbSimdKernel::Scalar);

    constexpr std::size_t kFrames = 13U;
    std::array<float, kFrames * 2U> base_stereo{};
    for (std::size_t i = 0U; i < base_stereo.size(); ++i)
    {
        base_stereo[i] = ((i & 1U) == 0U ? 1.0F : -0.7F) * (0.2F * static_cast<float>(i + 1U));
    }
    auto ref_width = base_stereo;
    ApplyStereoWidthFloatForTest(ref_width.data(), kFrames, 1.35F, ReverbSimdKernel::Scalar);
    auto ref_limit = base_stereo;
    ApplySoftLimiterFloatForTest(ref_limit.data(), ref_limit.size(), ReverbSimdKernel::Scalar);

    for (ReverbSimdKernel kernel : kKernels)
    {
        if (!IsReverbSimdKernelSupported(kernel))
        {
            continue;
        }
        CHECK(core::math::NearlyEqual(Sinc8DotForTest(samples.data(), weights.data(), kernel),
                                      ref_sinc, core::math::kEpsilon<float> * 100.0F));
        CHECK(core::math::NearlyEqual(CubicHermiteDotForTest(samples.data(), 0.37F, kernel),
                                      ref_cubic, core::math::kEpsilon<float> * 100.0F));
        auto got_width = base_stereo;
        ApplyStereoWidthFloatForTest(got_width.data(), kFrames, 1.35F, kernel);
        auto got_limit = base_stereo;
        ApplySoftLimiterFloatForTest(got_limit.data(), got_limit.size(), kernel);
        for (std::size_t i = 0U; i < base_stereo.size(); ++i)
        {
            CHECK(core::math::NearlyEqual(got_width[i], ref_width[i], core::math::kEpsilon<float>));
            CHECK(core::math::NearlyEqual(got_limit[i], ref_limit[i], core::math::kEpsilon<float>));
        }
    }
}

void TestResamplerPushFloatDirectPath()
{
    AudioRingResampler r;
    r.Configure(44100U, 512U);
    constexpr std::uint32_t kInFrames = 4096U;
    std::vector<float> in_pcm(static_cast<std::size_t>(kInFrames) * 2U, 0.0F);
    // Amplitude 0.4 LSB would round to exact 0 if passed through int16_t!
    constexpr float kSubLsbAmp = 0.4F / 32768.0F;
    for (std::uint32_t i = 0U; i < kInFrames; ++i)
    {
        const float v =
            kSubLsbAmp *
            std::sin((2.0F * std::numbers::pi_v<float> * 440.0F * static_cast<float>(i)) /
                     44100.0F);
        in_pcm[static_cast<std::size_t>(i) * 2U] = v;
        in_pcm[(static_cast<std::size_t>(i) * 2U) + 1U] = -v;
    }
    CHECK(r.PushFloat(in_pcm.data(), kInFrames) == kInFrames);
    std::vector<float> out_pcm(std::size_t{1024U} * 2U, 0.0F);
    r.PullFloat(out_pcm.data(), 1024U, false, 1.0F);
    float peak = 0.0F;
    for (float s : out_pcm)
    {
        peak = std::max(peak, std::fabs(s));
    }
    CHECK(peak > (0.2F / 32768.0F));
    CHECK(peak < (0.6F / 32768.0F));
}

void TestPitchShiftedAntiAliasing()
{
    auto measure_rms = [](double factor, double freq_hz) -> double
    {
        AudioRingResampler r;
        r.Configure(44100U, 512U);
        constexpr std::uint32_t kInFrames = 8192U;
        std::vector<std::int16_t> in(static_cast<std::size_t>(kInFrames) * 2U);
        for (std::uint32_t i = 0U; i < kInFrames; ++i)
        {
            const double s =
                16000.0 * std::sin((2.0 * std::numbers::pi * freq_hz * static_cast<double>(i)) /
                                   static_cast<double>(AudioRingResampler::kSourceRate));
            const auto sample = static_cast<std::int16_t>(std::llround(s));
            in[static_cast<std::size_t>(i) * 2U] = sample;
            in[(static_cast<std::size_t>(i) * 2U) + 1U] = sample;
        }
        for (std::uint32_t offset = 0U; offset < kInFrames; offset += 512U)
        {
            (void)r.PushPitchShifted(in.data() + (static_cast<std::size_t>(offset) * 2U), 512U,
                                     factor);
        }
        std::vector<std::int16_t> out(std::size_t{1024U} * 2U, 0);
        r.Pull(out.data(), 1024U, false, 1.0F);
        double energy = 0.0;
        constexpr std::size_t kSkip = 256U;
        for (std::size_t i = kSkip; i < 1024U; ++i)
        {
            const auto v = static_cast<double>(out[i * 2U]);
            energy += v * v;
        }
        return std::sqrt(energy / static_cast<double>(1024U - kSkip));
    };

    const double pass_2x = measure_rms(2.0, 500.0);
    const double stop_2x = measure_rms(2.0, 15000.0);
    CHECK(pass_2x > 8000.0);
    CHECK(stop_2x < pass_2x * 0.03); // >30 dB rejection above Nyquist/2

    const double pass_4x = measure_rms(4.0, 500.0);
    const double stop_4x = measure_rms(4.0, 10000.0);
    CHECK(pass_4x > 8000.0);
    CHECK(stop_4x < pass_4x * 0.03); // >30 dB rejection above Nyquist/4
}

void TestTimeStretchTransitionStability()
{
    AudioRingResampler r;
    r.Configure(44100U, 512U);
    constexpr std::uint32_t kVBlankFrames = 735U;
    std::vector<std::int16_t> in(static_cast<std::size_t>(kVBlankFrames) * 2U);
    std::vector<std::int16_t> out(std::size_t{512U} * 2U, 0);
    std::uint64_t sample_idx = 0U;
    auto fill_sine = [&]()
    {
        for (std::uint32_t i = 0U; i < kVBlankFrames; ++i)
        {
            const auto s = static_cast<std::int16_t>(std::llround(
                10000.0 *
                std::sin((2.0 * std::numbers::pi * 440.0 * static_cast<double>(sample_idx++)) /
                         44100.0)));
            in[static_cast<std::size_t>(i) * 2U] = s;
            in[(static_cast<std::size_t>(i) * 2U) + 1U] = s;
        }
    };
    // Prime ring to target fill at 1x.
    for (int f = 0; f < 4; ++f)
    {
        fill_sine();
        (void)r.Push(in.data(), kVBlankFrames);
    }
    double pull_acc = 0.0;
    auto drain_callbacks = [&](double frames_produced)
    {
        pull_acc += frames_produced;
        while (pull_acc >= 512.0)
        {
            r.ReserveCallbackFrames(512U);
            r.Pull(out.data(), 512U, false, 1.0F);
            pull_acc -= 512.0;
        }
    };
    // 1x -> 4x -> 1x transitions.
    for (int step = 0; step < 30; ++step)
    {
        fill_sine();
        (void)r.Push(in.data(), kVBlankFrames);
        drain_callbacks(static_cast<double>(kVBlankFrames));
    }
    for (int step = 0; step < 40; ++step)
    {
        for (int sub = 0; sub < 4; ++sub)
        {
            fill_sine();
            (void)r.PushTimeStretched(in.data(), kVBlankFrames, 4.0);
        }
        drain_callbacks(static_cast<double>(kVBlankFrames));
    }
    for (int step = 0; step < 30; ++step)
    {
        fill_sine();
        (void)r.Push(in.data(), kVBlankFrames);
        drain_callbacks(static_cast<double>(kVBlankFrames));
    }
    const ResamplerStats stats = r.Stats();
    CHECK(stats.overflows == 0U);
    CHECK(stats.underruns == 0U);
}

void TestXaThreadSafetyWithAsyncSPU()
{
    auto console = std::make_unique<Console>();
    console->Init();
    Console* prev = ActiveConsole();
    SetActiveConsole(console.get());
    std::array<std::uint8_t, 2352U> raw_sector{};
    raw_sector[18] = 0x04U; // audio submode bit
    raw_sector[19] = 0x01U; // stereo 37.8kHz
    std::array<std::int16_t, 735U * 2U> scratch{};
    for (int i = 0; i < 16; ++i)
    {
        psx::XaSetVolume(psx::XaVolume{0x4000, 0x4000});
        psx::XaPlay(raw_sector.data(), {});
        psx::XaSetMute((i & 1) != 0);
        (void)psx::XaPullSamples(scratch.data(), 256U);
    }
    psx::XaReset();
    psx::DrainSPUWorker();
    SetActiveConsole(prev);
}

void TestAudioRingResamplerSmoothRampAndWasmJitter()
{
    static_assert(AudioRingResampler::kFadeFrames >= 256U);
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    r.SetLatencyTargetMs(130);

    constexpr std::uint32_t kPushFrames = 737U;
    std::vector<std::int16_t> tone(std::size_t{kPushFrames} * 2U);
    std::vector<std::int16_t> out(512U * 2U);
    std::uint64_t sample_idx = 0U;
    const auto fill_tone = [&]()
    {
        for (std::uint32_t i = 0U; i < kPushFrames; ++i)
        {
            const double phase =
                2.0 * std::numbers::pi * 440.0 * static_cast<double>(sample_idx++) / 44100.0;
            const auto s = static_cast<std::int16_t>(std::sin(phase) * 16000.0);
            tone[std::size_t{i} * 2U] = s;
            tone[std::size_t{i} * 2U + 1U] = s;
        }
    };

    for (int i = 0; i < 10; ++i)
    {
        fill_tone();
        r.Push(tone.data(), kPushFrames);
    }
    for (int p = 0; p < 5; ++p)
    {
        r.Pull(out.data(), 512U, false, 1.0F);
    }
    CHECK(r.Stats().underruns == 0U);

    r.Pull(out.data(), 512U, true, 1.0F);
    const std::int16_t last_paused = out[(512U - 1U) * 2U];
    fill_tone();
    r.Push(tone.data(), kPushFrames);
    r.ArmSmoothRamp();
    r.Pull(out.data(), 512U, false, 1.0F);
    int max_step = std::abs(static_cast<int>(out[0]) - static_cast<int>(last_paused));
    for (std::uint32_t i = 1U; i < 512U; ++i)
    {
        const int step = std::abs(static_cast<int>(out[std::size_t{i} * 2U]) -
                                  static_cast<int>(out[std::size_t{i - 1U} * 2U]));
        max_step = std::max(max_step, step);
    }
    CHECK(max_step < 4000);
}

} // namespace

int RunAudioTest()
{
    TestSPUAdpcmGoldenAndFullBlock();
    TestSPUGaussAndPitchClamp();
    TestSPUAdsrCurve();
    TestSPUNoisePmonSweep();
    TestSPUReverbWrapAndSnapshot();
    TestSPUReverbFirNoQuietBias();
    TestSPUReverbDifferentialBitExact();
    TestSPUReverbSimdKernelParity();
    TestSPUReverbStudioHdMode();
    TestSPUVanillaBitExactness();
    TestSPUVoiceInterpolationFrequencyResponse();
    TestSPUStudioFloat32HeadroomAndDcBlocker();
    TestSPUStereoWidthMatrix();
    TestSPUDspSimdKernelParity();
    TestResamplerPushFloatDirectPath();
    TestSPUMusicSfxBusSeparation();
    TestImpactMusicDuck(MixQuality::Hardware16);
    TestImpactMusicDuck(MixQuality::StudioFloat32);
    TestXaPolyphaseSineSnr();
    TestAudioRingResamplerSteadyState();
    TestAudioRingResamplerTrimsOnSmallPulls();
    TestAudioRingResamplerFastForwardAtDisplayRates();
    TestAudioRingResamplerDeliveryTiming();
    TestAudioRingResamplerReservesWholeCallback();
    TestAudioRingResamplerRequestedRefill();
    TestAudioRingResamplerCountsRejectedFrames();
    TestAudioRingResamplerRecoveryFallback();
    TestAudioRingResamplerFlushDiscardsStaleAudio();
    TestAudioRingResamplerSmoothRampAndWasmJitter();
    TestResamplerSincQuality();
    TestResamplerSteadyStartupNoPitchGlide();
    TestResamplerFastForwardDecimator();
    TestResamplerLatencyTargetChanges();
    TestResamplerDrcDrift();
    TestResamplerTimeStretch();
    TestResamplerFractionalPitchShift();
    TestPitchShiftedAntiAliasing();
    TestTimeStretchTransitionStability();
    TestXaThreadSafetyWithAsyncSPU();
    return 0;
}

} // namespace psx::test
