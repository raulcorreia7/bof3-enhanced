#include "console/spu/spu_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>

#ifdef REVERB_ARCH_X86
  #include <immintrin.h>
#endif

namespace psx
{
using namespace detail;

namespace
{
constexpr double kSincCutoff = 0.88;
constexpr double kSincBeta = 5.0;
constexpr double kSincHalfSpan = 4.0;
constexpr double kSincEpsilon = 1e-9;
constexpr double kSincNormMin = 1e-12;
constexpr int kSincBesselMaxTerms = 64;
constexpr double kSincBesselEpsilon = 1e-16;
constexpr std::size_t kGaussHalfMask = 0xFFU;
constexpr std::size_t kGaussFullMask = 0x1FFU;
constexpr std::size_t kGaussHalfOffset = 0x100U;
constexpr std::array<int, 5> kAdpcmPos = {0, 60, 115, 98, 122};
constexpr std::array<int, 5> kAdpcmNeg = {0, 0, -52, -55, -60};

// psx-audio/src/spu/gauss.rs).
constexpr std::array<std::int16_t, kGaussRawSize> kGaussRaw = {
    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,
    -1,    -1,    -1,    0,     0,     0,     0,     0,     0,     0,     1,     1,     1,
    1,     2,     2,     2,     3,     3,     3,     4,     4,     5,     5,     6,     7,
    7,     8,     9,     9,     10,    11,    12,    13,    14,    15,    16,    17,    18,
    19,    21,    22,    24,    25,    27,    28,    30,    32,    33,    35,    37,    39,
    41,    44,    46,    48,    51,    53,    56,    58,    61,    64,    67,    70,    73,
    77,    80,    84,    87,    91,    95,    99,    103,   107,   111,   116,   120,   125,
    130,   135,   140,   145,   150,   156,   161,   167,   173,   179,   186,   192,   199,
    205,   212,   219,   227,   234,   242,   250,   257,   266,   274,   283,   291,   300,
    309,   319,   328,   338,   348,   358,   369,   379,   390,   401,   412,   424,   436,
    448,   460,   473,   485,   498,   512,   525,   539,   553,   567,   582,   597,   612,
    627,   643,   659,   675,   692,   708,   726,   743,   761,   779,   797,   816,   835,
    854,   874,   894,   914,   935,   956,   977,   999,   1020,  1043,  1066,  1089,  1112,
    1136,  1160,  1184,  1209,  1234,  1260,  1286,  1312,  1339,  1366,  1394,  1422,  1450,
    1479,  1508,  1537,  1567,  1598,  1628,  1660,  1691,  1723,  1756,  1789,  1822,  1856,
    1890,  1924,  1959,  1995,  2031,  2067,  2104,  2141,  2179,  2217,  2256,  2295,  2334,
    2374,  2415,  2456,  2497,  2539,  2582,  2624,  2668,  2712,  2756,  2801,  2846,  2892,
    2938,  2985,  3032,  3079,  3128,  3176,  3225,  3275,  3325,  3376,  3427,  3479,  3531,
    3584,  3637,  3691,  3745,  3799,  3855,  3910,  3967,  4023,  4081,  4138,  4197,  4255,
    4315,  4374,  4435,  4495,  4557,  4619,  4681,  4744,  4807,  4871,  4935,  5000,  5065,
    5131,  5197,  5264,  5332,  5399,  5468,  5536,  5606,  5676,  5746,  5817,  5888,  5959,
    6032,  6104,  6177,  6251,  6325,  6400,  6475,  6550,  6626,  6702,  6779,  6856,  6934,
    7012,  7091,  7170,  7249,  7329,  7409,  7490,  7571,  7653,  7735,  7817,  7900,  7983,
    8066,  8150,  8234,  8319,  8404,  8489,  8575,  8661,  8748,  8834,  8922,  9009,  9097,
    9185,  9273,  9362,  9451,  9541,  9630,  9720,  9811,  9901,  9992,  10083, 10174, 10266,
    10358, 10450, 10542, 10635, 10727, 10820, 10913, 11007, 11100, 11194, 11288, 11382, 11476,
    11571, 11665, 11760, 11855, 11950, 12045, 12140, 12236, 12331, 12427, 12522, 12618, 12714,
    12809, 12905, 13001, 13097, 13193, 13289, 13385, 13481, 13577, 13673, 13769, 13865, 13961,
    14056, 14152, 14248, 14343, 14439, 14534, 14630, 14725, 14820, 14915, 15010, 15104, 15199,
    15293, 15387, 15481, 15575, 15669, 15762, 15855, 15948, 16041, 16133, 16226, 16317, 16409,
    16500, 16592, 16682, 16773, 16863, 16953, 17042, 17131, 17220, 17308, 17396, 17484, 17571,
    17658, 17744, 17830, 17916, 18001, 18086, 18170, 18254, 18337, 18420, 18502, 18584, 18665,
    18746, 18826, 18905, 18985, 19063, 19141, 19219, 19295, 19372, 19447, 19522, 19597, 19671,
    19744, 19816, 19888, 19959, 20030, 20100, 20169, 20238, 20306, 20373, 20439, 20505, 20570,
    20634, 20698, 20760, 20822, 20884, 20944, 21004, 21063, 21121, 21178, 21235, 21290, 21345,
    21399, 21452, 21505, 21556, 21607, 21657, 21706, 21754, 21801, 21848, 21893, 21938, 21982,
    22025, 22066, 22107, 22148, 22187, 22225, 22262, 22299, 22334, 22369, 22402, 22435, 22467,
    22498, 22527, 22556, 22584, 22611, 22637, 22662, 22686, 22709, 22731, 22752, 22772, 22791,
    22809, 22826, 22842, 22857, 22872, 22885, 22897, 22908, 22918, 22927, 22935, 22942, 22948,
    22953, 22957, 22960, 22962, 22963,
};

consteval std::array<std::array<std::int16_t, kGaussTaps>, kGaussEntries> BuildGaussTable()
{
    std::array<std::array<std::int16_t, kGaussTaps>, kGaussEntries> table{};
    for (std::size_t frac = 0U; frac < kGaussEntries; ++frac)
    {
        table[frac][0] = kGaussRaw[kGaussHalfMask - frac];
        table[frac][1] = kGaussRaw[kGaussFullMask - frac];
        table[frac][2] = kGaussRaw[kGaussHalfOffset + frac];
        table[frac][kGaussLastTap] = kGaussRaw[frac];
    }
    return table;
}

alignas(64) constexpr auto kGauss = BuildGaussTable();

struct RateParams
{
    bool exponential = false;
    bool decrease = false;
    std::int32_t shift = 0;
    std::int32_t step = 0;
};

RateParams DecodeAdsrRate(AdsrPhase phase, std::uint16_t adsr1, std::uint16_t adsr2)
{
    constexpr int kShiftMask5 = 0x1F;
    constexpr int kShiftMask4 = 0x0F;
    constexpr int kStepMask2 = 3;
    constexpr int kIncBase = 7;
    constexpr int kDecBase = -8;
    constexpr int kAttackShiftPos = 10;
    constexpr int kAttackStepPos = 8;
    constexpr int kDecayShiftPos = 4;
    constexpr int kSustainStepPos = 6;
    constexpr int kSustainShiftPos = 8;
    constexpr int kReleaseExpBit = 0x20;
    const int a1 = static_cast<int>(adsr1);
    const int a2 = static_cast<int>(adsr2);
    switch (phase)
    {
    case AdsrPhase::Attack:
        return {.exponential = (adsr1 & kVolSweepBit) != 0U,
                .decrease = false,
                .shift = (a1 >> kAttackShiftPos) & kShiftMask5,
                .step = kIncBase - ((a1 >> kAttackStepPos) & kStepMask2)};
    case AdsrPhase::Decay:
        return {.exponential = true,
                .decrease = true,
                .shift = (a1 >> kDecayShiftPos) & kShiftMask4,
                .step = kDecBase};
    case AdsrPhase::Sustain:
    {
        const bool dec = (adsr2 & kVolExpBit) != 0U;
        const int bits = (a2 >> kSustainStepPos) & kStepMask2;
        return {.exponential = (adsr2 & kVolSweepBit) != 0U,
                .decrease = dec,
                .shift = (a2 >> kSustainShiftPos) & kShiftMask5,
                .step = dec ? (kDecBase + bits) : (kIncBase - bits)};
    }
    case AdsrPhase::Release:
    case AdsrPhase::Off:
        return {.exponential = (a2 & kReleaseExpBit) != 0,
                .decrease = true,
                .shift = a2 & kShiftMask5,
                .step = kDecBase};
    }
    return {};
}

std::pair<std::int64_t, std::int32_t> ComputeEnvelopeStep(const RateParams& rate,
                                                          std::int32_t level)
{
    const int wait_shift = core::Clamp(rate.shift - kRatePivot, 0, kMaxWaitShift);
    std::int64_t cycles = std::int64_t{1} << wait_shift;
    const int step_shift = std::max(kRatePivot - rate.shift, 0);
    std::int32_t step = rate.step * (1 << step_shift);
    if (rate.exponential && !rate.decrease && level > kExpAttackKnee)
    {
        cycles *= kExpSlowdown;
    }
    if (rate.exponential && rate.decrease)
    {
        step = (step * level) >> kFractionBits;
        if (level > 0 && step == 0)
        {
            step = rate.step < 0 ? -1 : 1;
        }
    }
    return {cycles, step};
}

inline std::int16_t InterpolateGaussPtr(const std::int16_t* h, std::uint32_t counter) noexcept
{
    const auto frac = static_cast<std::size_t>((counter >> kGaussIndexShift) & kGaussIndexMask);
    const auto& g = kGauss[frac];
    std::int32_t acc = (static_cast<std::int32_t>(g[0]) * h[0]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[1]) * h[1]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[2]) * h[2]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[kGaussLastTap]) * h[kGaussLastTap]) >> kFractionBits;
    return core::Clamp16(acc);
}

[[nodiscard]] double SincScalar(double x) noexcept
{
    if (std::fabs(x) < kSincEpsilon)
    {
        return 1.0;
    }
    const double px = std::numbers::pi * x;
    return std::sin(px) / px;
}

[[nodiscard]] double BesselI0Scalar(double x) noexcept
{
    const double y = (0.25 * x) * x;
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < kSincBesselMaxTerms; ++k)
    {
        term *= y / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < kSincBesselEpsilon * sum)
        {
            break;
        }
    }
    return sum;
}

struct alignas(kCacheLineAlign) Sinc8Table
{
    std::array<std::array<float, kSincTaps>, kSincTableEntries> phases{};
};

void FillSinc8Phase(std::array<float, kSincTaps>& out, double frac, double i0_beta) noexcept
{
    std::array<double, kSincTaps> raw{};
    double sum = 0.0;
    for (std::size_t k = 0U; k < kSincTaps; ++k)
    {
        const double x =
            (static_cast<double>(k) - static_cast<double>(kGaussHistoryPushedMax)) - frac;
        const double u = x / kSincHalfSpan;
        const double inner = std::max(0.0, 1.0 - (u * u));
        const double kaiser =
            (std::fabs(u) < 1.0) ? (BesselI0Scalar(kSincBeta * std::sqrt(inner)) / i0_beta) : 0.0;
        const double w = kSincCutoff * SincScalar(kSincCutoff * x) * kaiser;
        raw[k] = w;
        sum += w;
    }
    const double inv_sum = (std::fabs(sum) > kSincNormMin) ? (1.0 / sum) : 1.0;
    for (std::size_t k = 0U; k < kSincTaps; ++k)
    {
        out[k] = static_cast<float>(raw[k] * inv_sum);
    }
}

[[nodiscard]] const Sinc8Table& GetSinc8Table() noexcept
{
    static const Sinc8Table s_table = []() noexcept
    {
        Sinc8Table table{};
        const double i0_beta = BesselI0Scalar(kSincBeta);
        for (std::size_t p = 0U; p < kSincTableEntries; ++p)
        {
            const double frac = static_cast<double>(p) / static_cast<double>(kSincPhases);
            FillSinc8Phase(table.phases[p], frac, i0_beta);
        }
        return table;
    }();
    return s_table;
}

[[nodiscard]] inline float InterpolateSinc8Ptr(const std::int16_t* h, std::uint32_t counter,
                                               Sinc8DotFn dot_fn) noexcept
{
    const std::uint32_t frac12 = counter & ((1U << kPitchShift) - 1U);
    const auto phase = static_cast<std::size_t>(frac12 >> kGaussIndexShift);
    const auto& table = GetSinc8Table().phases;
    const std::uint32_t sub = frac12 & 0xFU;
    if (sub == 0U)
    {
        return dot_fn(h, table[phase].data());
    }
    const float alpha = static_cast<float>(sub) * (1.0F / 16.0F);
    const float v0 = dot_fn(h, table[phase].data());
    const float v1 = dot_fn(h, table[phase + 1U].data());
    return v0 + ((v1 - v0) * alpha);
}

[[nodiscard]] inline float InterpolateCubicHermitePtr(const std::int16_t* h, std::uint32_t counter,
                                                      CubicHermiteDotFn dot_fn) noexcept
{
    const float frac = static_cast<float>(counter & ((1U << kPitchShift) - 1U)) * kInvPitchFrac;
    return dot_fn(h, frac);
}

} // namespace

namespace detail
{
void WarmSpuVoiceTables() noexcept
{
    (void)GetSinc8Table();
}

void DecodeAdpcmBlockDirect(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                            std::int16_t* out) noexcept
{
    int shift = block[0] & kSpuNibbleMask;
    if (shift > kMaxAdpcmShift)
    {
        shift = kReservedAdpcmShift;
    }
    int filter = (block[0] >> kNibbleBits) & kSpuNibbleMask;
    if (filter > kMaxAdpcmFilter)
    {
        filter = 0;
    }
    if (filter == 0)
    {
        int p1 = prev1;
        int p2 = prev2;
        for (std::size_t i = 0U; i < kAdpcmDataBytes; ++i)
        {
            const std::uint8_t byte = block[2U + i];
            const auto lo = static_cast<std::uint16_t>(byte & kSpuNibbleMask);
            const auto s0 = static_cast<std::int16_t>(
                static_cast<int>(static_cast<std::int16_t>(lo << kAdpcmNibbleShift)) >> shift);
            out[i * 2U] = s0;
            p2 = p1;
            p1 = s0;

            const auto hi = static_cast<std::uint16_t>(byte >> kNibbleBits);
            const auto s1 = static_cast<std::int16_t>(
                static_cast<int>(static_cast<std::int16_t>(hi << kAdpcmNibbleShift)) >> shift);
            out[(i * 2U) + 1U] = s1;
            p2 = p1;
            p1 = s1;
        }
        prev1 = static_cast<std::int16_t>(p1);
        prev2 = static_cast<std::int16_t>(p2);
        return;
    }

    const int f0 = kAdpcmPos[static_cast<std::size_t>(filter)];
    const int f1 = kAdpcmNeg[static_cast<std::size_t>(filter)];
    int p1 = prev1;
    int p2 = prev2;

    for (std::size_t i = 0U; i < kAdpcmDataBytes; ++i)
    {
        const std::uint8_t byte = block[2U + i];
        const auto lo = static_cast<std::uint16_t>(byte & kSpuNibbleMask);
        const int scaled0 =
            static_cast<int>(static_cast<std::int16_t>(lo << kAdpcmNibbleShift)) >> shift;
        const int pred0 = ((p1 * f0) >> kAdpcmPredictorShift) + ((p2 * f1) >> kAdpcmPredictorShift);
        const std::int16_t s0 = core::Clamp16(scaled0 + pred0);
        out[i * 2U] = s0;
        p2 = p1;
        p1 = s0;

        const auto hi = static_cast<std::uint16_t>(byte >> kNibbleBits);
        const int scaled1 =
            static_cast<int>(static_cast<std::int16_t>(hi << kAdpcmNibbleShift)) >> shift;
        const int pred1 = ((p1 * f0) >> kAdpcmPredictorShift) + ((p2 * f1) >> kAdpcmPredictorShift);
        const std::int16_t s1 = core::Clamp16(scaled1 + pred1);
        out[(i * 2U) + 1U] = s1;
        p2 = p1;
        p1 = s1;
    }
    prev1 = static_cast<std::int16_t>(p1);
    prev2 = static_cast<std::int16_t>(p2);
}

void StepVolumeSweepSlow(VolumeSweep& sweep, std::uint16_t reg)
{
    constexpr int kShiftMask5 = 0x1F;
    constexpr int kStepMask2 = 3;
    constexpr int kIncBase = 7;
    constexpr int kDecBase = -8;
    const bool exp = (reg & kVolExpBit) != 0U;
    const bool dec = (reg & kVolDecBit) != 0U;
    const bool neg = (reg & kVolNegBit) != 0U;
    const int shift = (static_cast<int>(reg) >> 2) & kShiftMask5;
    const int bits = static_cast<int>(reg) & kStepMask2;
    const bool dec_step = dec != neg;
    const RateParams rate{
        .exponential = exp,
        .decrease = dec,
        .shift = shift,
        .step = dec_step ? (kDecBase + bits) : (kIncBase - bits),
    };
    const std::int32_t mag = core::memory::AbsInt(static_cast<std::int32_t>(sweep.current));
    const auto [cycles, signed_step] = ComputeEnvelopeStep(rate, mag);
    const std::int32_t lo = neg ? std::numeric_limits<std::int16_t>::min() : 0;
    const std::int32_t hi = neg ? 0 : kLevelMax;
    sweep.current =
        static_cast<std::int16_t>(core::Clamp<std::int32_t>(sweep.current + signed_step, lo, hi));
    sweep.wait = cycles;
}

std::int32_t StepSweepAndCurrent(VolumeSweep& sweep, std::uint16_t reg, bool fixed,
                                 std::int16_t fixed_val)
{
    if (fixed)
    {
        sweep.current = fixed_val;
        return fixed_val;
    }
    if (--sweep.wait <= 0)
    {
        StepVolumeSweepSlow(sweep, reg);
    }
    return sweep.current;
}

} // namespace detail

void SPU::DecodedBlockCache::Clear() noexcept
{
    for (DecodedBlock& block : m_blocks)
    {
        block.valid = false;
    }
}

void SPU::DecodedBlockCache::InvalidateRange(std::uint32_t offset, std::uint32_t size) noexcept
{
    if (size == 0U)
    {
        return;
    }
    if (size >= kBlockCount * kAdpcmBlockBytes)
    {
        Clear();
        return;
    }
    constexpr std::uint32_t kAddrBlockMask = kRamMask >> kBlockAddrShift;
    const std::uint32_t first = (offset & kRamMask) >> kBlockAddrShift;
    const std::uint32_t last = ((offset + size - 1U) & kRamMask) >> kBlockAddrShift;
    std::uint32_t cur = first;
    for (;;)
    {
        m_blocks[cur & kBlockMask].valid = false;
        if (cur == last)
        {
            break;
        }
        cur = (cur + 1U) & kAddrBlockMask;
    }
}

void SPU::DecodedBlockCache::Decode(std::uint32_t addr, const std::uint8_t* raw,
                                    std::int16_t& prev1, std::int16_t& prev2,
                                    std::int16_t* out) noexcept
{
    std::uint64_t raw0 = 0U;
    std::uint64_t raw1 = 0U;
    std::memcpy(&raw0, raw, sizeof(raw0));
    std::memcpy(&raw1, raw + sizeof(raw0), sizeof(raw1));
    const int filter = (raw[0] >> kNibbleBits) & kSpuNibbleMask;
    const bool uses_history = filter >= 1 && filter <= kMaxAdpcmFilter;
    const std::uint32_t prev_key =
        uses_history
            ? (static_cast<std::uint32_t>(static_cast<std::uint16_t>(prev1)) |
               (static_cast<std::uint32_t>(static_cast<std::uint16_t>(prev2)) << kHalfwordBits))
            : 0U;
    DecodedBlock& cached = m_blocks[(addr >> kBlockAddrShift) & kBlockMask];
    if (cached.valid && cached.raw0 == raw0 && cached.raw1 == raw1 && cached.prev_key == prev_key)
        [[likely]]
    {
        core::memory::MemoryCopy(out, cached.samples.data(),
                                 kAdpcmBlockSamples * sizeof(std::int16_t));
        prev1 = cached.out_prev1;
        prev2 = cached.out_prev2;
        return;
    }
    DecodeAdpcmBlockDirect(raw, prev1, prev2, cached.samples.data());
    cached.raw0 = raw0;
    cached.raw1 = raw1;
    cached.prev_key = prev_key;
    cached.out_prev1 = prev1;
    cached.out_prev2 = prev2;
    cached.valid = true;
    core::memory::MemoryCopy(out, cached.samples.data(), kAdpcmBlockSamples * sizeof(std::int16_t));
}

void SPU::KeyOnVoice(std::size_t voice)
{
    const std::size_t base = voice * kVoiceRegStride;
    SPUVoice& v = m_voices[voice];
    v.cur_addr = (static_cast<std::uint32_t>(m_regs[base + kVoiceAddr]) << kAddrShift) & kRamMask;
    v.repeat_addr =
        (static_cast<std::uint32_t>(m_regs[base + kVoiceLoopAddr]) << kAddrShift) & kRamMask;
    v.loop_addr_written = false;
    v.adpcm_prev1 = 0;
    v.adpcm_prev2 = 0;
    v.history = {};
    for (std::size_t k = 0U; k < kVoiceWindowPrefix; ++k)
    {
        m_voice_window[voice][k] = 0;
    }
    v.counter = 0U;
    v.pushed = 0U;
    v.ended = false;

    v.env_level = 0;
    v.env_phase = AdsrPhase::Attack;
    const RateParams rate =
        DecodeAdsrRate(AdsrPhase::Attack, m_regs[base + kVoiceAdsr1], m_regs[base + kVoiceAdsr2]);
    v.env_wait = ComputeEnvelopeStep(rate, 0).first;
    SetRegRaw(base + kVoiceEnvX, 0U);

    const std::size_t endx_idx = (voice < 16U) ? kRegEndxLo : kRegEndxHi;
    const auto endx_bit = static_cast<std::uint16_t>(1U << ((voice < 16U) ? voice : (voice - 16U)));
    SetRegRaw(endx_idx, static_cast<std::uint16_t>(m_regs[endx_idx] & ~endx_bit));

    const std::uint32_t bit = 1U << voice;
    if ((m_next_keyon_music_mask & bit) != 0U)
    {
        m_music_voice_mask |= bit;
        m_next_keyon_music_mask &= ~bit;
    }
    else
    {
        m_music_voice_mask &= ~bit;
    }

    m_active_mask |= bit;
    DecodeBlock(voice);
}

void SPU::KeyOffVoice(std::size_t voice)
{
    SPUVoice& v = m_voices[voice];
    if (v.env_phase != AdsrPhase::Off && v.env_phase != AdsrPhase::Release)
    {
        v.env_phase = AdsrPhase::Release;
        const std::size_t base = voice * kVoiceRegStride;
        const RateParams rate = DecodeAdsrRate(AdsrPhase::Release, m_regs[base + kVoiceAdsr1],
                                               m_regs[base + kVoiceAdsr2]);
        v.env_wait = ComputeEnvelopeStep(rate, v.env_level).first;
    }
}

void SPU::WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value)
{
    SPUVoice& v = m_voices[voice];
    if (field == kVoiceVolL && (value & kVolSweepBit) == 0U)
    {
        v.vol_l.current = FixedVolume(value);
    }
    else if (field == kVoiceVolR && (value & kVolSweepBit) == 0U)
    {
        v.vol_r.current = FixedVolume(value);
    }
    else if (field == kVoiceEnvX)
    {
        v.env_level = core::Clamp<std::int32_t>(static_cast<std::int16_t>(value), 0, kLevelMax);
        SetRegRaw(idx, static_cast<std::uint16_t>(v.env_level));
    }
    else if (field == kVoiceLoopAddr)
    {
        v.repeat_addr = (static_cast<std::uint32_t>(value) << kAddrShift) & kRamMask;
        v.loop_addr_written = true;
    }
}

void SPU::ApplyVoiceMask(std::size_t base_v, std::size_t count, std::uint16_t value, bool key_on)
{
    for (std::size_t i = 0U; i < count; ++i)
    {
        if ((value & (1U << i)) != 0U)
        {
            if (key_on)
            {
                KeyOnVoice(base_v + i);
            }
            else
            {
                KeyOffVoice(base_v + i);
            }
        }
    }
}

void SPU::DecodeBlock(std::size_t voice)
{
    SPUVoice& v = m_voices[voice];
    std::array<std::uint8_t, kAdpcmBlockBytes> wrap_raw{};
    const std::uint8_t* raw = nullptr;
    if (v.cur_addr <= kSPURamSize - kAdpcmBlockBytes) [[likely]]
    {
        raw = &m_ram[v.cur_addr];
    }
    else
    {
        for (std::size_t i = 0U; i < kAdpcmBlockBytes; ++i)
        {
            wrap_raw[i] = m_ram[(v.cur_addr + i) & kRamMask];
        }
        raw = wrap_raw.data();
    }
    v.block_flags = raw[1];
    if ((v.block_flags & kFlagLoopStart) != 0U && !v.loop_addr_written)
    {
        v.repeat_addr = v.cur_addr;
    }
    m_block_cache->Decode(v.cur_addr, raw, v.adpcm_prev1, v.adpcm_prev2,
                          m_voice_window[voice].data() + kVoiceWindowPrefix);
    v.pushed = 0U;
}

void SPU::NextBlock(std::size_t voice)
{
    SPUVoice& v = m_voices[voice];
    if ((v.block_flags & kFlagEnd) != 0U)
    {
        const std::size_t endx_idx = (voice < 16U) ? kRegEndxLo : kRegEndxHi;
        const auto endx_bit =
            static_cast<std::uint16_t>(1U << ((voice < 16U) ? voice : (voice - 16U)));
        SetRegRaw(endx_idx, static_cast<std::uint16_t>(m_regs[endx_idx] | endx_bit));

        if ((v.block_flags & kFlagRepeat) != 0U)
        {
            v.cur_addr = v.repeat_addr;
        }
        else
        {
            v.env_level = 0;
            v.env_phase = AdsrPhase::Off;
            v.ended = true;
            m_active_mask &= ~(1U << voice);
            SetRegRaw((voice * kVoiceRegStride) + kVoiceEnvX, 0U);
            return;
        }
    }
    else
    {
        v.cur_addr = (v.cur_addr + static_cast<std::uint32_t>(kAdpcmBlockBytes)) & kRamMask;
    }
    auto& w = m_voice_window[voice];
    for (std::size_t k = 0U; k < kVoiceWindowPrefix; ++k)
    {
        w[k] = w[kAdpcmBlockSamples + k];
    }
    DecodeBlock(voice);
}

void SPU::RebuildVoiceWindow(std::size_t voice) noexcept
{
    const SPUVoice& v = m_voices[voice];
    auto& w = m_voice_window[voice];
    w.fill(0);
    core::memory::MemoryCopy(w.data() + kVoiceWindowPrefix, v.samples.data(),
                             kAdpcmBlockSamples * sizeof(std::int16_t));
    if (v.pushed == 0U)
    {
        w[kVoiceWindowGaussOffset + 0U] = v.history[1];
        w[kVoiceWindowGaussOffset + 1U] = v.history[2];
        w[kVoiceWindowGaussOffset + 2U] = v.history[kGaussLastTap];
    }
    else if (v.pushed == 1U)
    {
        w[kVoiceWindowGaussOffset + 0U] = v.history[0];
        w[kVoiceWindowGaussOffset + 1U] = v.history[1];
        w[kVoiceWindowGaussOffset + 2U] = v.history[2];
    }
    else if (v.pushed == 2U)
    {
        w[kVoiceWindowGaussOffset + 1U] = v.history[0];
        w[kVoiceWindowGaussOffset + 2U] = v.history[1];
    }
    else if (v.pushed == kGaussHistoryPushedMax)
    {
        w[kVoiceWindowGaussOffset + 2U] = v.history[0];
    }
}

void SPU::StepEnvelopeSlow(std::size_t voice)
{
    SPUVoice& v = m_voices[voice];
    const std::size_t base = voice * kVoiceRegStride;
    const std::uint16_t adsr1 = m_regs[base + kVoiceAdsr1];
    const std::uint16_t adsr2 = m_regs[base + kVoiceAdsr2];
    const AdsrPhase old_phase = v.env_phase;
    const std::int32_t old_level = v.env_level;
    const RateParams rate = DecodeAdsrRate(old_phase, adsr1, adsr2);
    const auto [_, step] = ComputeEnvelopeStep(rate, old_level);
    v.env_level = core::Clamp<std::int32_t>(old_level + step, 0, kLevelMax);

    if (old_phase == AdsrPhase::Attack && v.env_level >= kLevelMax)
    {
        v.env_phase = AdsrPhase::Decay;
    }
    else if (old_phase == AdsrPhase::Decay)
    {
        const std::int32_t sustain_lvl =
            std::min<std::int32_t>(((adsr1 & kSpuNibbleMask) + 1) * kSustainLevelUnit, kLevelMax);
        if (v.env_level <= sustain_lvl)
        {
            v.env_phase = AdsrPhase::Sustain;
        }
    }
    else if (old_phase == AdsrPhase::Release && v.env_level == 0)
    {
        v.env_phase = AdsrPhase::Off;
        m_active_mask &= ~(1U << voice);
    }

    if (v.env_phase != AdsrPhase::Off)
    {
        const RateParams next_rate =
            (v.env_phase == old_phase) ? rate : DecodeAdsrRate(v.env_phase, adsr1, adsr2);
        v.env_wait = ComputeEnvelopeStep(next_rate, v.env_level).first;
    }
    if (v.env_level != old_level)
    {
        SetRegRaw(base + kVoiceEnvX, static_cast<std::uint16_t>(v.env_level));
    }
}

void SPU::AdvanceNoiseSilent(int block)
{
    const std::uint16_t cnt = m_regs[kRegSPUCnt];
    const auto step =
        static_cast<std::int32_t>(kNoiseStepBias + ((cnt >> kNoiseStepShift) & kNoiseStepMask));
    const std::int32_t total = step * block;
    if (m_noise_timer >= total) [[likely]]
    {
        m_noise_timer -= total;
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        (void)StepNoise();
    }
}

std::int16_t SPU::StepNoise()
{
    const std::uint16_t cnt = m_regs[kRegSPUCnt];
    const auto step =
        static_cast<std::int32_t>(kNoiseStepBias + ((cnt >> kNoiseStepShift) & kNoiseStepMask));
    const unsigned shift = (cnt >> kNoiseFreqShift) & kNoiseShiftMask;
    m_noise_timer -= step;
    if (m_noise_timer < 0)
    {
        const auto u = static_cast<std::uint16_t>(m_noise_level);
        constexpr unsigned kTapA = 15U;
        constexpr unsigned kTapB = 12U;
        constexpr unsigned kTapC = 11U;
        constexpr unsigned kTapD = 10U;
        const auto parity = static_cast<std::uint16_t>(
            ((u >> kTapA) ^ (u >> kTapB) ^ (u >> kTapC) ^ (u >> kTapD) ^ 1U) & 1U);
        m_noise_level = static_cast<std::int16_t>((u << 1U) | parity);
        const auto period = static_cast<std::int32_t>(kNoiseTimerBase >> shift);
        m_noise_timer += period;
        if (m_noise_timer < 0)
        {
            m_noise_timer += period;
        }
    }
    return m_noise_level;
}

void SPU::WriteCapture(std::uint32_t idx, std::int16_t value)
{
    const std::uint32_t addr = (idx * kCaptureStride) | m_capture_pos;
    if (addr >= m_reverb_zero_base)
    {
        m_reverb_zero_base = static_cast<std::uint32_t>(kSPURamSize);
        m_reverb_ram_scanned = false;
    }
    WriteRamLe16(m_ram.data(), addr, value);
}

void FillTrailingZeroes(std::int16_t* buf, int from, int block) noexcept
{
    if (buf != nullptr && from < block)
    {
        std::fill(buf + from, buf + block, std::int16_t{0});
    }
}

void RecordVoiceExtras(std::size_t voice, int i, std::int16_t sample, bool record_prev,
                       std::int16_t* prev_buf, std::int16_t* cap_v1, std::int16_t* cap_v3) noexcept
{
    if (record_prev)
    {
        prev_buf[i] = sample;
    }
    if (voice == 1U)
    {
        cap_v1[i] = sample;
    }
    else if (voice == kVoiceCapture3)
    {
        cap_v3[i] = sample;
    }
}

void AccumulateVoiceSample(std::int32_t* dry_l, std::int32_t* dry_r, std::int32_t* rev_l,
                           std::int32_t* rev_r, int i, std::int16_t s, std::int32_t vol_l_cur,
                           std::int32_t vol_r_cur, std::int32_t bus_gain, bool reverb_send) noexcept
{
    std::int32_t vl = (static_cast<std::int32_t>(s) * vol_l_cur) >> kFractionBits;
    std::int32_t vr = (static_cast<std::int32_t>(s) * vol_r_cur) >> kFractionBits;
    if (bus_gain != kMixGainUnityQ8)
    {
        vl = (vl * bus_gain) >> kMixGainShiftQ8;
        vr = (vr * bus_gain) >> kMixGainShiftQ8;
    }
    dry_l[i] += vl;
    dry_r[i] += vr;
    if (reverb_send)
    {
        rev_l[i] += vl;
        rev_r[i] += vr;
    }
}

SPU::VoiceBlockParams SPU::BuildVoiceBlockParams(std::size_t voice) const noexcept
{
    const std::size_t base = voice * kVoiceRegStride;
    const std::uint16_t reg_vl = m_regs[base + kVoiceVolL];
    const std::uint16_t reg_vr = m_regs[base + kVoiceVolR];
    const std::uint32_t pitch = m_regs[base + kVoicePitch];
    const bool fixed_vl = (reg_vl & kVolSweepBit) == 0U;
    const bool fixed_vr = (reg_vr & kVolSweepBit) == 0U;
    return VoiceBlockParams{
        .reg_vl = reg_vl,
        .reg_vr = reg_vr,
        .pitch = pitch,
        .clamped_pitch = std::min(pitch, kPitchMax),
        .fixed_vl = fixed_vl,
        .fixed_vr = fixed_vr,
        .fixed_vl_val = fixed_vl ? FixedVolume(reg_vl) : std::int16_t{0},
        .fixed_vr_val = fixed_vr ? FixedVolume(reg_vr) : std::int16_t{0},
        .bus_gain = ((m_music_voice_mask & (1U << voice)) != 0U) ? m_music_gain_q8 : m_sfx_gain_q8,
    };
}

namespace
{
[[nodiscard]] inline std::uint32_t ModulatedPitch(std::uint32_t raw_pitch,
                                                  std::int16_t prev) noexcept
{
    const std::int32_t factor = static_cast<std::int32_t>(prev) + kPmonBias;
    const std::int32_t signed_pitch = static_cast<std::int16_t>(raw_pitch);
    const auto wrapped =
        static_cast<std::uint32_t>((signed_pitch * factor) >> kFractionBits) & kU16Mask;
    return wrapped >= kPitchMax ? kPitchMax : wrapped;
}

template <bool ReverbSend>
inline void AccumSimpleVoiceSample(std::int32_t* dl, std::int32_t* dr, std::int32_t* rl,
                                   std::int32_t* rr, int k, std::int16_t raw, std::int32_t env,
                                   std::int32_t vl_cur, std::int32_t vr_cur) noexcept
{
    const auto s = static_cast<std::int32_t>(
        static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * env) >> kFractionBits));
    const std::int32_t vl = (s * vl_cur) >> kFractionBits;
    const std::int32_t vr = (s * vr_cur) >> kFractionBits;
    dl[k] += vl;
    dr[k] += vr;
    if constexpr (ReverbSend)
    {
        rl[k] += vl;
        rr[k] += vr;
    }
}

#ifdef REVERB_ARCH_X86
template <bool ReverbSend>
REVERB_TARGET_SSE2 inline void
Accum4VoiceSamplesSse2(std::int32_t* dl, std::int32_t* dr, std::int32_t* rl, std::int32_t* rr,
                       int k, __m128i raw4_i16, __m128i v_env, __m128i v_vl, __m128i v_vr) noexcept
{
    const __m128i ep_lo = _mm_mullo_epi16(raw4_i16, v_env);
    const __m128i ep_hi = _mm_mulhi_epi16(raw4_i16, v_env);
    const __m128i s32 = _mm_srai_epi32(_mm_unpacklo_epi16(ep_lo, ep_hi), kFractionBits);
    const __m128i s16 = _mm_packs_epi32(s32, _mm_setzero_si128());
    const __m128i vl32 = _mm_srai_epi32(
        _mm_unpacklo_epi16(_mm_mullo_epi16(s16, v_vl), _mm_mulhi_epi16(s16, v_vl)), kFractionBits);
    const __m128i vr32 = _mm_srai_epi32(
        _mm_unpacklo_epi16(_mm_mullo_epi16(s16, v_vr), _mm_mulhi_epi16(s16, v_vr)), kFractionBits);
    _mm_storeu_si128(
        reinterpret_cast<__m128i*>(dl + k),
        _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dl + k)), vl32));
    _mm_storeu_si128(
        reinterpret_cast<__m128i*>(dr + k),
        _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dr + k)), vr32));
    if constexpr (ReverbSend)
    {
        _mm_storeu_si128(
            reinterpret_cast<__m128i*>(rl + k),
            _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(rl + k)), vl32));
        _mm_storeu_si128(
            reinterpret_cast<__m128i*>(rr + k),
            _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(rr + k)), vr32));
    }
}

template <bool ReverbSend>
REVERB_TARGET_SSE2 void RenderSimpleVoiceGaussSse2(const std::int16_t* gwin, std::uint32_t& counter,
                                                   std::uint32_t step, int count, std::int32_t env,
                                                   std::int32_t vl_cur, std::int32_t vr_cur,
                                                   std::int32_t* dl, std::int32_t* dr,
                                                   std::int32_t* rl, std::int32_t* rr) noexcept
{
    const __m128i ones = _mm_set1_epi16(1);
    const __m128i v_env = _mm_set1_epi16(static_cast<std::int16_t>(env));
    const __m128i v_vl = _mm_set1_epi16(static_cast<std::int16_t>(vl_cur));
    const __m128i v_vr = _mm_set1_epi16(static_cast<std::int16_t>(vr_cur));
    int k = 0;
    for (; k + 4 <= count; k += 4)
    {
        const std::uint32_t c0 = counter;
        const std::uint32_t c1 = c0 + step;
        const std::uint32_t c2 = c1 + step;
        const std::uint32_t c3 = c2 + step;
        counter = c3 + step;

        const __m128i s01 = _mm_unpacklo_epi64(
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c0 >> kPitchShift))),
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c1 >> kPitchShift))));
        const __m128i g01 =
            _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c0 >> kGaussIndexShift) & kGaussIndexMask].data())),
                               _mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c1 >> kGaussIndexShift) & kGaussIndexMask].data())));
        const __m128i p01 = _mm_or_si128(_mm_slli_epi16(_mm_mulhi_epi16(g01, s01), 1),
                                         _mm_srli_epi16(_mm_mullo_epi16(g01, s01), 15));

        const __m128i s23 = _mm_unpacklo_epi64(
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c2 >> kPitchShift))),
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c3 >> kPitchShift))));
        const __m128i g23 =
            _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c2 >> kGaussIndexShift) & kGaussIndexMask].data())),
                               _mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c3 >> kGaussIndexShift) & kGaussIndexMask].data())));
        const __m128i p23 = _mm_or_si128(_mm_slli_epi16(_mm_mulhi_epi16(g23, s23), 1),
                                         _mm_srli_epi16(_mm_mullo_epi16(g23, s23), 15));

        // Sum each 4-tap group in exact 32-bit integers without 16-bit overflow.
        const __m128i m01 = _mm_madd_epi16(p01, ones);
        const __m128i m23 = _mm_madd_epi16(p23, ones);
        const __m128i even = _mm_castps_si128(
            _mm_shuffle_ps(_mm_castsi128_ps(m01), _mm_castsi128_ps(m23), _MM_SHUFFLE(2, 0, 2, 0)));
        const __m128i odd = _mm_castps_si128(
            _mm_shuffle_ps(_mm_castsi128_ps(m01), _mm_castsi128_ps(m23), _MM_SHUFFLE(3, 1, 3, 1)));
        const __m128i acc = _mm_add_epi32(even, odd);
        Accum4VoiceSamplesSse2<ReverbSend>(
            dl, dr, rl, rr, k, _mm_packs_epi32(acc, _mm_setzero_si128()), v_env, v_vl, v_vr);
    }
    for (; k < count; ++k)
    {
        const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
        AccumSimpleVoiceSample<ReverbSend>(
            dl, dr, rl, rr, k, InterpolateGaussPtr(gwin + idx, counter), env, vl_cur, vr_cur);
        counter += step;
    }
}

template <bool ReverbSend>
REVERB_TARGET_AVX2 void RenderSimpleVoiceGaussAvx2(const std::int16_t* gwin, std::uint32_t& counter,
                                                   std::uint32_t step, int count, std::int32_t env,
                                                   std::int32_t vl_cur, std::int32_t vr_cur,
                                                   std::int32_t* dl, std::int32_t* dr,
                                                   std::int32_t* rl, std::int32_t* rr) noexcept
{
    const __m256i ones = _mm256_set1_epi16(1);
    const __m128i v_env = _mm_set1_epi16(static_cast<std::int16_t>(env));
    const __m128i v_vl = _mm_set1_epi16(static_cast<std::int16_t>(vl_cur));
    const __m128i v_vr = _mm_set1_epi16(static_cast<std::int16_t>(vr_cur));
    int k = 0;
    for (; k + 4 <= count; k += 4)
    {
        const std::uint32_t c0 = counter;
        const std::uint32_t c1 = c0 + step;
        const std::uint32_t c2 = c1 + step;
        const std::uint32_t c3 = c2 + step;
        counter = c3 + step;

        const __m128i s01 = _mm_unpacklo_epi64(
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c0 >> kPitchShift))),
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c1 >> kPitchShift))));
        const __m128i s23 = _mm_unpacklo_epi64(
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c2 >> kPitchShift))),
            _mm_loadl_epi64(reinterpret_cast<const __m128i*>(gwin + (c3 >> kPitchShift))));
        const __m256i s = _mm256_inserti128_si256(_mm256_castsi128_si256(s01), s23, 1);

        const __m128i g01 =
            _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c0 >> kGaussIndexShift) & kGaussIndexMask].data())),
                               _mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c1 >> kGaussIndexShift) & kGaussIndexMask].data())));
        const __m128i g23 =
            _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c2 >> kGaussIndexShift) & kGaussIndexMask].data())),
                               _mm_loadl_epi64(reinterpret_cast<const __m128i*>(
                                   kGauss[(c3 >> kGaussIndexShift) & kGaussIndexMask].data())));
        const __m256i g = _mm256_inserti128_si256(_mm256_castsi128_si256(g01), g23, 1);

        const __m256i p = _mm256_or_si256(_mm256_slli_epi16(_mm256_mulhi_epi16(g, s), 1),
                                          _mm256_srli_epi16(_mm256_mullo_epi16(g, s), 15));
        const __m256i pairs = _mm256_madd_epi16(p, ones);
        const __m256i sum32 = _mm256_hadd_epi32(pairs, pairs);
        const __m128i lo = _mm256_castsi256_si128(sum32);
        const __m128i hi = _mm256_extracti128_si256(sum32, 1);
        const __m128i acc4 = _mm_unpacklo_epi64(lo, hi);
        Accum4VoiceSamplesSse2<ReverbSend>(
            dl, dr, rl, rr, k, _mm_packs_epi32(acc4, _mm_setzero_si128()), v_env, v_vl, v_vr);
    }
    for (; k < count; ++k)
    {
        const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
        AccumSimpleVoiceSample<ReverbSend>(
            dl, dr, rl, rr, k, InterpolateGaussPtr(gwin + idx, counter), env, vl_cur, vr_cur);
        counter += step;
    }
}
#endif
} // namespace

template <bool ReverbSend>
void SPU::RenderSimpleVoiceChunk(std::size_t voice, int start, int count, const VoiceBlockCtx& ctx,
                                 std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step)
{
    SPUVoice& v = m_voices[voice];
    const std::int16_t* const win = m_voice_window[voice].data();
    const std::int32_t env = v.env_level;
    std::uint32_t counter = v.counter;
    std::int32_t* const dl = ctx.dry_l + start;
    std::int32_t* const dr = ctx.dry_r + start;
    std::int32_t* const rl = ctx.rev_l + start;
    std::int32_t* const rr = ctx.rev_r + start;
    if (m_voice_interpolation == VoiceInterpolation::Gaussian) [[likely]]
    {
        const std::int16_t* const gwin = win + kVoiceWindowGaussOffset;
#ifdef REVERB_ARCH_X86
        const ReverbSimdKernel kernel = ActiveReverbSimdKernel();
        if (kernel == ReverbSimdKernel::Avx2)
        {
            RenderSimpleVoiceGaussAvx2<ReverbSend>(gwin, counter, step, count, env, vl_cur, vr_cur,
                                                   dl, dr, rl, rr);
            v.counter = counter;
            return;
        }
        if (kernel == ReverbSimdKernel::Sse2)
        {
            RenderSimpleVoiceGaussSse2<ReverbSend>(gwin, counter, step, count, env, vl_cur, vr_cur,
                                                   dl, dr, rl, rr);
            v.counter = counter;
            return;
        }
#endif
        for (int k = 0; k < count; ++k)
        {
            const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
            AccumSimpleVoiceSample<ReverbSend>(
                dl, dr, rl, rr, k, InterpolateGaussPtr(gwin + idx, counter), env, vl_cur, vr_cur);
            counter += step;
        }
        v.counter = counter;
        return;
    }
    const ReverbSimdKernel kernel = ActiveReverbSimdKernel();
    if (m_voice_interpolation == VoiceInterpolation::Sinc8)
    {
        const Sinc8DotFn sinc_fn = GetSpuSimdOps(kernel).sinc8_dot;
        for (int k = 0; k < count; ++k)
        {
            const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
            const float raw_f = InterpolateSinc8Ptr(win + idx, counter, sinc_fn);
            AccumSimpleVoiceSample<ReverbSend>(dl, dr, rl, rr, k, FloatToS16(raw_f), env, vl_cur,
                                               vr_cur);
            counter += step;
        }
    }
    else
    {
        const CubicHermiteDotFn cubic_fn = GetSpuSimdOps(kernel).cubic_hermite_dot;
        const std::int16_t* const gwin = win + kVoiceWindowGaussOffset;
        for (int k = 0; k < count; ++k)
        {
            const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
            const float raw_f = InterpolateCubicHermitePtr(gwin + idx, counter, cubic_fn);
            AccumSimpleVoiceSample<ReverbSend>(dl, dr, rl, rr, k, FloatToS16(raw_f), env, vl_cur,
                                               vr_cur);
            counter += step;
        }
    }
    v.counter = counter;
}

namespace
{
int ComputeEnvRunLimit(std::int64_t env_wait, int rem, bool env_stuck) noexcept
{
    if (env_stuck)
    {
        return rem;
    }
    if (env_wait <= 1)
    {
        return 1;
    }
    return static_cast<int>(std::min<std::int64_t>(env_wait, rem));
}

void AdvanceStationaryWait(std::int64_t& env_wait, int rendered, std::int64_t stuck_cycles) noexcept
{
    if (rendered <= 0)
    {
        return;
    }
    if (env_wait > rendered)
    {
        env_wait -= rendered;
        return;
    }
    const std::int64_t left = (static_cast<std::int64_t>(rendered) - env_wait) % stuck_cycles;
    env_wait = (left == 0) ? stuck_cycles : (stuck_cycles - left);
}
}

bool SPU::AdvanceToReadyBlock(std::size_t voice)
{
    SPUVoice& v = m_voices[voice];
    while (v.counter >= kBlockCounterLimit)
    {
        v.counter -= kBlockCounterLimit;
        NextBlock(voice);
        if (v.ended)
        {
            return false;
        }
    }
    return true;
}

std::int64_t SPU::StationarySustainCycles(std::size_t voice) const noexcept
{
    const SPUVoice& v = m_voices[voice];
    if (v.env_phase != AdsrPhase::Sustain)
    {
        return 0;
    }
    const std::size_t base = voice * kVoiceRegStride;
    const RateParams sr =
        DecodeAdsrRate(AdsrPhase::Sustain, m_regs[base + kVoiceAdsr1], m_regs[base + kVoiceAdsr2]);
    const bool at_bound =
        (sr.decrease && v.env_level == 0) || (!sr.decrease && v.env_level == kLevelMax);
    return at_bound ? ComputeEnvelopeStep(sr, v.env_level).first : 0;
}

void SPU::EmitSimpleVoiceRun(std::size_t voice, int start, int run, const VoiceBlockCtx& ctx,
                             std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step)
{
    SPUVoice& v = m_voices[voice];
    if (v.env_level == 0 || (vl_cur == 0 && vr_cur == 0))
    {
        v.counter += step * static_cast<std::uint32_t>(run);
        return;
    }
    if (ctx.reverb_send)
    {
        RenderSimpleVoiceChunk<true>(voice, start, run, ctx, vl_cur, vr_cur, step);
        return;
    }
    RenderSimpleVoiceChunk<false>(voice, start, run, ctx, vl_cur, vr_cur, step);
}

bool SPU::StepSimpleVoiceEnvelope(std::size_t voice, int run, std::int64_t& stuck_cycles)
{
    if (stuck_cycles > 0)
    {
        return true;
    }
    SPUVoice& v = m_voices[voice];
    v.env_wait -= run;
    if (v.env_wait > 0)
    {
        return true;
    }
    StepEnvelopeSlow(voice);
    if (v.env_phase == AdsrPhase::Off)
    {
        return false;
    }
    stuck_cycles = StationarySustainCycles(voice);
    return true;
}

template <typename Ctx>
void SPU::RenderSimpleVoiceBlockImpl(std::size_t voice, int block, const Ctx& ctx,
                                     const VoiceBlockParams& p)
{
    SPUVoice& v = m_voices[voice];
    v.vol_l.current = p.fixed_vl_val;
    v.vol_r.current = p.fixed_vr_val;
    const std::uint32_t step = p.clamped_pitch;
    std::int64_t stuck_cycles = StationarySustainCycles(voice);

    int i = 0;
    while (i < block && AdvanceToReadyBlock(voice))
    {
        const int rem = block - i;
        const int until_block =
            (step == 0U) ? rem
                         : (static_cast<int>((kBlockCounterLimit - 1U - v.counter) / step) + 1);
        const int run =
            std::min({rem, until_block, ComputeEnvRunLimit(v.env_wait, rem, stuck_cycles > 0)});
        const std::uint32_t last_counter = v.counter + (static_cast<std::uint32_t>(run - 1) * step);
        v.pushed = static_cast<std::uint8_t>((last_counter >> kPitchShift) + 1U);
        if constexpr (std::is_same_v<Ctx, VoiceBlockCtx>)
        {
            EmitSimpleVoiceRun(voice, i, run, ctx, p.fixed_vl_val, p.fixed_vr_val, step);
        }
        else
        {
            EmitSimpleVoiceRunFloat(voice, i, run, ctx, p.fixed_vl_val, p.fixed_vr_val, p.bus_gain,
                                    step);
        }
        if (!StepSimpleVoiceEnvelope(voice, run, stuck_cycles))
        {
            return;
        }
        i += run;
    }

    if (stuck_cycles > 0)
    {
        AdvanceStationaryWait(v.env_wait, i, stuck_cycles);
    }
}

void SPU::RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                 const VoiceBlockParams& p)
{
    RenderSimpleVoiceBlockImpl(voice, block, ctx, p);
}

template <bool SimpleVoice>
bool SPU::RenderVoiceFrame(std::size_t voice, int i, const VoiceBlockCtx& ctx,
                           const VoiceBlockParams& p)
{
    SPUVoice& v = m_voices[voice];
    while (v.counter >= kBlockCounterLimit)
    {
        v.counter -= kBlockCounterLimit;
        NextBlock(voice);
        if (v.ended)
        {
            return false;
        }
    }
    const auto idx = static_cast<std::size_t>(v.counter >> kPitchShift);
    v.pushed = static_cast<std::uint8_t>(idx + 1U);
    std::int16_t raw = 0;
    if (!SimpleVoice && ctx.use_noise)
    {
        raw = ctx.noise_buf[i];
    }
    else if (m_voice_interpolation == VoiceInterpolation::Gaussian)
    {
        raw = InterpolateGaussPtr(m_voice_window[voice].data() + kVoiceWindowGaussOffset + idx,
                                  v.counter);
    }
    else
    {
        raw = FloatToS16(SampleVoiceFloat(voice, idx, v.counter, ActiveReverbSimdKernel()));
    }
    const auto s =
        static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * v.env_level) >> kFractionBits);
    if constexpr (!SimpleVoice)
    {
        RecordVoiceExtras(voice, i, s, ctx.record_prev, ctx.prev_voice_buf, ctx.cap_v1, ctx.cap_v3);
    }
    if (--v.env_wait <= 0)
    {
        StepEnvelopeSlow(voice);
    }
    const std::uint32_t step = (!SimpleVoice && ctx.use_pmon)
                                   ? ModulatedPitch(p.pitch, ctx.prev_voice_buf[i])
                                   : p.clamped_pitch;
    v.counter += step;
    const std::int32_t vl_cur = StepSweepAndCurrent(v.vol_l, p.reg_vl, p.fixed_vl, p.fixed_vl_val);
    const std::int32_t vr_cur = StepSweepAndCurrent(v.vol_r, p.reg_vr, p.fixed_vr, p.fixed_vr_val);
    AccumulateVoiceSample(ctx.dry_l, ctx.dry_r, ctx.rev_l, ctx.rev_r, i, s, vl_cur, vr_cur,
                          p.bus_gain, ctx.reverb_send);
    return v.env_phase != AdsrPhase::Off;
}

template <bool SimpleVoice>
void SPU::RenderVoiceBlockImpl(std::size_t voice, int block, const VoiceBlockCtx& ctx)
{
    const SPUVoice& v = m_voices[voice];
    std::int16_t* const zero_buf = (!SimpleVoice && ctx.record_prev) ? ctx.prev_voice_buf : nullptr;
    if (v.env_phase == AdsrPhase::Off || v.ended)
    {
        FillTrailingZeroes(zero_buf, 0, block);
        return;
    }
    const VoiceBlockParams p = BuildVoiceBlockParams(voice);
    const bool fast_simple =
        SimpleVoice && p.fixed_vl && p.fixed_vr && p.bus_gain == kMixGainUnityQ8;
    if (fast_simple)
    {
        RenderSimpleVoiceBlock(voice, block, ctx, p);
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        if (!RenderVoiceFrame<SimpleVoice>(voice, i, ctx, p))
        {
            FillTrailingZeroes(zero_buf, v.ended ? i : (i + 1), block);
            return;
        }
    }
}

float SPU::SampleVoiceFloat(std::size_t voice, std::size_t idx, std::uint32_t counter,
                            ReverbSimdKernel kernel) const noexcept
{
    const std::int16_t* const win = m_voice_window[voice].data();
    switch (m_voice_interpolation)
    {
    case VoiceInterpolation::Sinc8:
        return InterpolateSinc8Ptr(win + idx, counter, GetSpuSimdOps(kernel).sinc8_dot);
    case VoiceInterpolation::CubicHermite:
        return InterpolateCubicHermitePtr(win + kVoiceWindowGaussOffset + idx, counter,
                                          GetSpuSimdOps(kernel).cubic_hermite_dot);
    case VoiceInterpolation::Gaussian:
    default:
        return static_cast<float>(
            InterpolateGaussPtr(win + kVoiceWindowGaussOffset + idx, counter));
    }
}

template <VoiceInterpolation Interp, bool ReverbSend>
void SPU::RenderSimpleVoiceChunkFloat(std::size_t voice, int start, int count,
                                      const VoiceBlockCtxFloat& ctx, std::int32_t vl_cur,
                                      std::int32_t vr_cur, int bus_gain,
                                      std::uint32_t step) noexcept
{
    SPUVoice& v = m_voices[voice];
    const std::int16_t* const win = m_voice_window[voice].data();
    const float bus_f =
        (bus_gain == kMixGainUnityQ8) ? 1.0F : (static_cast<float>(bus_gain) * kInvQ8F);
    const float env_f = static_cast<float>(v.env_level) * kInvInt16F * bus_f;
    const float scale_l = env_f * static_cast<float>(vl_cur) * kInvInt16F * kInvInt16F;
    const float scale_r = env_f * static_cast<float>(vr_cur) * kInvInt16F * kInvInt16F;
    std::uint32_t counter = v.counter;
    float* const dl = ctx.dry_l + start;
    float* const dr = ctx.dry_r + start;
    float* const rl = ctx.rev_l + start;
    float* const rr = ctx.rev_r + start;
    Sinc8DotFn sinc_fn = nullptr;
    CubicHermiteDotFn cubic_fn = nullptr;
    if constexpr (Interp == VoiceInterpolation::Sinc8)
    {
        sinc_fn = GetSpuSimdOps(ActiveReverbSimdKernel()).sinc8_dot;
    }
    else if constexpr (Interp == VoiceInterpolation::CubicHermite)
    {
        cubic_fn = GetSpuSimdOps(ActiveReverbSimdKernel()).cubic_hermite_dot;
    }
    for (int k = 0; k < count; ++k)
    {
        const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
        float raw = 0.0F;
        if constexpr (Interp == VoiceInterpolation::Sinc8)
        {
            raw = InterpolateSinc8Ptr(win + idx, counter, sinc_fn);
        }
        else if constexpr (Interp == VoiceInterpolation::CubicHermite)
        {
            raw =
                InterpolateCubicHermitePtr(win + kVoiceWindowGaussOffset + idx, counter, cubic_fn);
        }
        else
        {
            raw = static_cast<float>(
                InterpolateGaussPtr(win + kVoiceWindowGaussOffset + idx, counter));
        }
        const float vl = raw * scale_l;
        const float vr = raw * scale_r;
        dl[k] += vl;
        dr[k] += vr;
        if constexpr (ReverbSend)
        {
            rl[k] += vl;
            rr[k] += vr;
        }
        counter += step;
    }
    v.counter = counter;
}

void SPU::EmitSimpleVoiceRunFloat(std::size_t voice, int start, int run,
                                  const VoiceBlockCtxFloat& ctx, std::int32_t vl_cur,
                                  std::int32_t vr_cur, int bus_gain, std::uint32_t step) noexcept
{
    SPUVoice& v = m_voices[voice];
    if (v.env_level == 0 || bus_gain == 0 || (vl_cur == 0 && vr_cur == 0))
    {
        v.counter += step * static_cast<std::uint32_t>(run);
        return;
    }
    using ChunkFn = void (SPU::*)(std::size_t, int, int, const VoiceBlockCtxFloat&, std::int32_t,
                                  std::int32_t, int, std::uint32_t) noexcept;
    static constexpr std::array<std::array<ChunkFn, 2>, 3> kDispatch = {{
        {{&SPU::RenderSimpleVoiceChunkFloat<VoiceInterpolation::Gaussian, false>,
          &SPU::RenderSimpleVoiceChunkFloat<VoiceInterpolation::Gaussian, true>}},
        {{&SPU::RenderSimpleVoiceChunkFloat<VoiceInterpolation::CubicHermite, false>,
          &SPU::RenderSimpleVoiceChunkFloat<VoiceInterpolation::CubicHermite, true>}},
        {{&SPU::RenderSimpleVoiceChunkFloat<VoiceInterpolation::Sinc8, false>,
          &SPU::RenderSimpleVoiceChunkFloat<VoiceInterpolation::Sinc8, true>}},
    }};
    const auto interp_idx = static_cast<std::size_t>(m_voice_interpolation);
    const std::size_t rev_idx = ctx.reverb_send ? 1U : 0U;
    (this->*kDispatch[interp_idx][rev_idx])(voice, start, run, ctx, vl_cur, vr_cur, bus_gain, step);
}

void SPU::RenderSimpleVoiceBlockFloat(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx,
                                      const VoiceBlockParams& p)
{
    RenderSimpleVoiceBlockImpl(voice, block, ctx, p);
}

template <bool SimpleVoice>
bool SPU::RenderVoiceFrameFloat(std::size_t voice, int i, const VoiceBlockCtxFloat& ctx,
                                const VoiceBlockParams& p, ReverbSimdKernel kernel)
{
    SPUVoice& v = m_voices[voice];
    while (v.counter >= kBlockCounterLimit)
    {
        v.counter -= kBlockCounterLimit;
        NextBlock(voice);
        if (v.ended)
        {
            return false;
        }
    }
    const auto idx = static_cast<std::size_t>(v.counter >> kPitchShift);
    v.pushed = static_cast<std::uint8_t>(idx + 1U);
    const float raw = (!SimpleVoice && ctx.use_noise)
                          ? static_cast<float>(ctx.noise_buf[i])
                          : SampleVoiceFloat(voice, idx, v.counter, kernel);
    const float env_f = static_cast<float>(v.env_level) * kInvInt16F;
    const float s_f = raw * env_f;
    if constexpr (!SimpleVoice)
    {
        RecordVoiceExtras(voice, i, FloatToS16(s_f), ctx.record_prev, ctx.prev_voice_buf,
                          ctx.cap_v1, ctx.cap_v3);
    }
    if (--v.env_wait <= 0)
    {
        StepEnvelopeSlow(voice);
    }
    const std::uint32_t step = (!SimpleVoice && ctx.use_pmon)
                                   ? ModulatedPitch(p.pitch, ctx.prev_voice_buf[i])
                                   : p.clamped_pitch;
    v.counter += step;
    const std::int32_t vl_cur = StepSweepAndCurrent(v.vol_l, p.reg_vl, p.fixed_vl, p.fixed_vl_val);
    const std::int32_t vr_cur = StepSweepAndCurrent(v.vol_r, p.reg_vr, p.fixed_vr, p.fixed_vr_val);
    const float bus_f =
        (p.bus_gain == kMixGainUnityQ8) ? 1.0F : (static_cast<float>(p.bus_gain) * kInvQ8F);
    const float vl = (s_f * kInvInt16F) * (static_cast<float>(vl_cur) * kInvInt16F) * bus_f;
    const float vr = (s_f * kInvInt16F) * (static_cast<float>(vr_cur) * kInvInt16F) * bus_f;
    ctx.dry_l[i] += vl;
    ctx.dry_r[i] += vr;
    ctx.rev_l[i] += ctx.reverb_send ? vl : 0.0F;
    ctx.rev_r[i] += ctx.reverb_send ? vr : 0.0F;
    return v.env_phase != AdsrPhase::Off;
}

template <bool SimpleVoice>
void SPU::RenderVoiceBlockFloatImpl(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx)
{
    const SPUVoice& v = m_voices[voice];
    std::int16_t* const zero_buf = (!SimpleVoice && ctx.record_prev) ? ctx.prev_voice_buf : nullptr;
    if (v.env_phase == AdsrPhase::Off || v.ended)
    {
        FillTrailingZeroes(zero_buf, 0, block);
        return;
    }
    const VoiceBlockParams p = BuildVoiceBlockParams(voice);
    if (SimpleVoice && p.fixed_vl && p.fixed_vr)
    {
        RenderSimpleVoiceBlockFloat(voice, block, ctx, p);
        return;
    }
    const ReverbSimdKernel kernel = ActiveReverbSimdKernel();
    for (int i = 0; i < block; ++i)
    {
        if (!RenderVoiceFrameFloat<SimpleVoice>(voice, i, ctx, p, kernel))
        {
            FillTrailingZeroes(zero_buf, v.ended ? i : (i + 1), block);
            return;
        }
    }
}

void SPU::RenderVoiceBlockFloat(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx)
{
    if (!ctx.use_noise && !ctx.use_pmon && !ctx.record_prev && voice != 1U &&
        voice != kVoiceCapture3)
    {
        RenderVoiceBlockFloatImpl<true>(voice, block, ctx);
    }
    else
    {
        RenderVoiceBlockFloatImpl<false>(voice, block, ctx);
    }
}

void SPU::RenderVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx)
{
    if (!ctx.use_noise && !ctx.use_pmon && !ctx.record_prev && voice != 1U &&
        voice != kVoiceCapture3)
    {
        RenderVoiceBlockImpl<true>(voice, block, ctx);
    }
    else
    {
        RenderVoiceBlockImpl<false>(voice, block, ctx);
    }
}

void DecodeAdpcmBlock(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                      std::array<std::int16_t, kAdpcmBlockSamples>& out) noexcept
{
    DecodeAdpcmBlockDirect(block, prev1, prev2, out.data());
}

} // namespace psx
