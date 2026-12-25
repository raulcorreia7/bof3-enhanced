#include "console/spu/spu.h"

#include "console/bus/arena.h"
#include "console/bus/console.h"
#include "console/cdrom/disc.h"
#include "console/psyq/_backend.h"
#include "console/spu/audio.h"

#include "base/math/bits.h"
#include "base/math/endian.h"
#include "base/math/math.h"
#include "base/memory/memory.h"
#include "base/os/cpu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <type_traits>
#include <utility>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  #define REVERB_ARCH_X86 1
  #include <immintrin.h>
  #if defined(__GNUC__) || defined(__clang__)
    #define REVERB_TARGET_SSE2 __attribute__((target("sse2")))
    #define REVERB_TARGET_AVX2 __attribute__((target("avx2")))
  #else
    #define REVERB_TARGET_SSE2
    #define REVERB_TARGET_AVX2
  #endif
#elif defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
  #define REVERB_ARCH_ARM 1
  #include <arm_neon.h>
  #define REVERB_TARGET_SSE2
  #define REVERB_TARGET_AVX2
#else
  #define REVERB_TARGET_SSE2
  #define REVERB_TARGET_AVX2
#endif

namespace psx
{
namespace
{
constexpr std::uint32_t kRamMask = static_cast<std::uint32_t>(kSPURamSize - 1U);
constexpr std::uint32_t kDmaBlockBytes = 64U;
static_assert(kSectorSize % kDmaBlockBytes == 0U);
constexpr std::size_t kVoiceWindowPrefix = 7U;
constexpr std::size_t kVoiceWindowGaussOffset = kVoiceWindowPrefix - 3U;
constexpr std::size_t kExpectedVoiceWindowPrefix = 7U;
constexpr std::size_t kExpectedVoiceWindowGaussOffset = 4U;
constexpr std::size_t kExpectedVoiceWindowSize = 40U;
constexpr std::size_t kGaussHistoryPushedMax = 3U;
constexpr std::size_t kSincTaps = 8U;
constexpr std::size_t kSincPhases = 256U;
constexpr std::size_t kSincTableEntries = kSincPhases + 1U;
constexpr std::size_t kCubicTaps = 4U;
constexpr std::size_t kCacheLineAlign = 64U;
[[maybe_unused]] constexpr std::size_t kSseFloatLanes = 4U;
[[maybe_unused]] constexpr std::size_t kAvxFloatLanes = 8U;
constexpr double kSincCutoff = 0.88;
constexpr double kSincBeta = 5.0;
constexpr double kSincHalfSpan = 4.0;
constexpr double kSincEpsilon = 1e-9;
constexpr double kSincNormMin = 1e-12;
constexpr int kSincBesselMaxTerms = 64;
constexpr double kSincBesselEpsilon = 1e-16;
constexpr float kInvPitchFrac = 1.0F / 4096.0F;
constexpr float kInvInt16F = 1.0F / 32768.0F;
constexpr float kInt16ScaleF = 32768.0F;
constexpr float kInvQ8F = 1.0F / 256.0F;
constexpr float kHalfF = 0.5F;
constexpr float kCubicTwoF = 2.0F;
constexpr float kCubicThreeF = 3.0F;
constexpr float kCubicFourF = 4.0F;
constexpr float kCubicFiveF = 5.0F;
constexpr float kStereoWidthMin = 0.0F;
constexpr float kStereoWidthMax = 1.5F;
constexpr float kDcBlockCutoffHz = 12.0F;
// -1.5 dBFS = 10^(-1.5/20) = 0.84139514F linear threshold.
constexpr float kLimiterThreshold = 0.84139514F;
constexpr float kLimiterHeadroom = 1.0F - kLimiterThreshold;
constexpr float kLimiterThrMin = 0.84F;
constexpr float kLimiterThrMax = 0.85F;
static_assert(kVoiceWindowPrefix == kExpectedVoiceWindowPrefix);
static_assert(kVoiceWindowGaussOffset == kExpectedVoiceWindowGaussOffset);
static_assert(kVoiceWindowPrefix + kAdpcmBlockSamples <= kExpectedVoiceWindowSize);
static_assert(static_cast<std::uint8_t>(VoiceInterpolation::Gaussian) == 0U);
static_assert(static_cast<std::uint8_t>(VoiceInterpolation::CubicHermite) == 1U);
static_assert(static_cast<std::uint8_t>(VoiceInterpolation::Sinc8) == 2U);
static_assert(static_cast<std::uint8_t>(MixQuality::Hardware16) == 0U);
static_assert(static_cast<std::uint8_t>(MixQuality::StudioFloat32) == 1U);
static_assert(kLimiterThreshold > kLimiterThrMin && kLimiterThreshold < kLimiterThrMax);
constexpr std::uint32_t kBlockCounterLimit = static_cast<std::uint32_t>(kAdpcmBlockSamples) << 12U;
constexpr std::size_t kAdpcmDataBytes = 14U;
constexpr std::size_t kGaussEntries = 256U;
constexpr std::size_t kGaussRawSize = 512U;
constexpr std::size_t kGaussTaps = 4U;
constexpr std::size_t kGaussLastTap = 3U;
constexpr std::size_t kGaussHalfMask = 0xFFU;
constexpr std::size_t kGaussFullMask = 0x1FFU;
constexpr std::size_t kGaussHalfOffset = 0x100U;
constexpr std::size_t kVoiceCapture3 = 3U;
constexpr std::uint32_t kCaptureSlotV3 = 3U;
constexpr std::uint32_t kU16Mask = 0xFFFFU;
constexpr std::size_t kLoVoiceCount = 16U;
constexpr std::size_t kHiVoiceCount = 8U;
constexpr unsigned kHalfwordBits = 16U;
constexpr std::size_t kBlockMaxFrames = 256U;
constexpr std::size_t kVoiceRegStride = 8U;
constexpr std::size_t kVoiceRegBytes = 16U;
constexpr std::size_t kVoiceTableEnd = kSPUNumVoices * kVoiceRegBytes;

constexpr std::uint32_t kAddrShift = 3U;
constexpr std::uint32_t kPitchShift = 12U;
constexpr std::uint32_t kPitchMax = 0x4000U;
constexpr std::uint32_t kGaussIndexShift = 4U;
constexpr std::uint32_t kGaussIndexMask = 0xFFU;
constexpr std::uint32_t kFractionBits = 15U;
constexpr std::int32_t kLevelMax = 0x7FFF;
constexpr std::int32_t kExpAttackKnee = 0x6000;
constexpr std::int32_t kSustainLevelUnit = 0x800;
constexpr std::int32_t kRatePivot = 11;
constexpr std::int32_t kMaxWaitShift = 40;
constexpr std::int64_t kExpSlowdown = 4;
constexpr std::int32_t kPmonBias = 0x8000;

constexpr std::uint8_t kFlagEnd = 0x01U;
constexpr std::uint8_t kFlagRepeat = 0x02U;
constexpr std::uint8_t kFlagLoopStart = 0x04U;
constexpr int kMaxAdpcmShift = 12;
constexpr int kReservedAdpcmShift = 9;
constexpr int kMaxAdpcmFilter = 4;
constexpr int kAdpcmPredictorShift = 6;
constexpr unsigned kAdpcmNibbleShift = 12U;
constexpr unsigned kNibbleBits = 4U;
constexpr std::uint8_t kSpuNibbleMask = 0x0FU;

// Register halfword indices (byte offset >> 1).
constexpr std::size_t kRegMainVolL = 0x180U >> 1U;
constexpr std::size_t kRegMainVolR = 0x182U >> 1U;
constexpr std::size_t kRegRevVolL = 0x184U >> 1U;
constexpr std::size_t kRegRevVolR = 0x186U >> 1U;
constexpr std::size_t kRegKeyOnLo = 0x188U >> 1U;
constexpr std::size_t kRegKeyOnHi = 0x18AU >> 1U;
constexpr std::size_t kRegKeyOffLo = 0x18CU >> 1U;
constexpr std::size_t kRegKeyOffHi = 0x18EU >> 1U;
constexpr std::size_t kRegPmonLo = 0x190U >> 1U;
constexpr std::size_t kRegPmonHi = 0x192U >> 1U;
constexpr std::size_t kRegNonLo = 0x194U >> 1U;
constexpr std::size_t kRegNonHi = 0x196U >> 1U;
constexpr std::size_t kRegEonLo = 0x198U >> 1U;
constexpr std::size_t kRegEonHi = 0x19AU >> 1U;
constexpr std::size_t kRegEndxLo = 0x19CU >> 1U;
constexpr std::size_t kRegEndxHi = 0x19EU >> 1U;
constexpr std::size_t kRegRevBase = 0x1A2U >> 1U;
constexpr std::size_t kRegTransAddr = 0x1A6U >> 1U;
constexpr std::size_t kRegTransFifo = 0x1A8U >> 1U;
constexpr std::size_t kRegSPUCnt = 0x1AAU >> 1U;
constexpr std::size_t kRegSPUStat = 0x1AEU >> 1U;
constexpr std::size_t kRegCdVolL = 0x1B0U >> 1U;
constexpr std::size_t kRegCdVolR = 0x1B2U >> 1U;
constexpr std::size_t kRegMainVolCurL = 0x1B8U >> 1U;
constexpr std::size_t kRegMainVolCurR = 0x1BAU >> 1U;
constexpr std::size_t kRegRevBaseIdx = 0x1C0U >> 1U;

// Voice register offsets within a 16-byte voice slot (in halfwords).
constexpr std::size_t kVoiceVolL = 0U;
constexpr std::size_t kVoiceVolR = 1U;
constexpr std::size_t kVoicePitch = 2U;
constexpr std::size_t kVoiceAddr = 3U;
constexpr std::size_t kVoiceAdsr1 = 4U;
constexpr std::size_t kVoiceAdsr2 = 5U;
constexpr std::size_t kVoiceEnvX = 6U;
constexpr std::size_t kVoiceLoopAddr = 7U;

// SPUCNT / SPUSTAT bit masks.
constexpr std::uint16_t kCntCdEnable = 1U << 0U;
constexpr std::uint16_t kCntCdReverb = 1U << 2U;
constexpr std::uint16_t kCntRevMasterEnable = 1U << 7U;
constexpr std::uint16_t kCntMuteSPU = 1U << 14U;
constexpr std::uint16_t kCntSPUEnable = 1U << 15U;
constexpr std::uint16_t kStatModeMask = 0x003FU;
constexpr std::uint16_t kStatCaptureHalf = 1U << 11U;
constexpr std::uint16_t kBootMainVol = 0x3FFFU;
constexpr std::uint16_t kBootCdVol = 0x7FFFU;
constexpr std::uint16_t kVolSweepBit = 0x8000U;
constexpr std::uint16_t kVolExpBit = 0x4000U;
constexpr std::uint16_t kVolDecBit = 0x2000U;
constexpr std::uint16_t kVolNegBit = 0x1000U;
constexpr std::uint16_t kVolFixedMask = 0x7FFFU;

// Reverb register indices relative to 0x1C0.
constexpr std::size_t kRevDApf1 = 0U;
constexpr std::size_t kRevDApf2 = 1U;
constexpr std::size_t kRevVIir = 2U;
constexpr std::size_t kRevVComb1 = 3U;
constexpr std::size_t kRevVComb2 = 4U;
constexpr std::size_t kRevVComb3 = 5U;
constexpr std::size_t kRevVComb4 = 6U;
constexpr std::size_t kRevVWall = 7U;
constexpr std::size_t kRevVApf1 = 8U;
constexpr std::size_t kRevVApf2 = 9U;
constexpr std::size_t kRevMLSame = 10U;
constexpr std::size_t kRevMRSame = 11U;
constexpr std::size_t kRevMLComb1 = 12U;
constexpr std::size_t kRevMRComb1 = 13U;
constexpr std::size_t kRevMLComb2 = 14U;
constexpr std::size_t kRevMRComb2 = 15U;
constexpr std::size_t kRevDLSame = 16U;
constexpr std::size_t kRevDRSame = 17U;
constexpr std::size_t kRevMLDiff = 18U;
constexpr std::size_t kRevMRDiff = 19U;
constexpr std::size_t kRevMLComb3 = 20U;
constexpr std::size_t kRevMRComb3 = 21U;
constexpr std::size_t kRevMLComb4 = 22U;
constexpr std::size_t kRevMRComb4 = 23U;
constexpr std::size_t kRevDLDiff = 24U;
constexpr std::size_t kRevDRDiff = 25U;
constexpr std::size_t kRevMLApf1 = 26U;
constexpr std::size_t kRevMRApf1 = 27U;
constexpr std::size_t kRevMLApf2 = 28U;
constexpr std::size_t kRevMRApf2 = 29U;
constexpr std::size_t kRevVLIn = 30U;
constexpr std::size_t kRevVRIn = 31U;

constexpr std::uint32_t kCaptureStride = 0x400U;
constexpr std::uint32_t kCaptureSlotCount = 4U;
constexpr std::uint32_t kCaptureAreaEnd = kCaptureStride * kCaptureSlotCount;
constexpr std::uint16_t kCaptureMask = 0x3FFU;
constexpr std::uint16_t kCaptureHalfBit = 0x200U;
constexpr std::uint32_t kReverbInSize = 64U;
constexpr std::uint32_t kReverbInMask = kReverbInSize - 1U;
constexpr std::uint32_t kReverbHalfSize = 32U;
constexpr std::uint32_t kReverbHalfMask = kReverbHalfSize - 1U;
constexpr std::uint32_t kReverbOutSize = 32U;
constexpr std::uint32_t kReverbOutMask = kReverbOutSize - 1U;
constexpr std::uint32_t kReverbDownDelay = 19U;
constexpr std::uint32_t kReverbUpDelay = 10U;
constexpr int kReverbUpTaps = 20;
constexpr std::uint8_t kReverbScanDelayBlocks = 8U;
constexpr std::uint32_t kNoiseTimerBase = 0x20000U;
constexpr std::int32_t kMixGainUnityQ8 = 256;
constexpr unsigned kMixGainShiftQ8 = 8U;
constexpr std::uint16_t kNoiseStepBias = 4U;
constexpr unsigned kNoiseStepShift = 8U;
constexpr unsigned kNoiseFreqShift = 10U;
constexpr std::uint16_t kNoiseStepMask = 3U;
constexpr std::uint16_t kNoiseShiftMask = 15U;

constexpr std::array<int, 5> kAdpcmPos = {0, 60, 115, 98, 122};
constexpr std::array<int, 5> kAdpcmNeg = {0, 0, -52, -55, -60};
alignas(64) constexpr std::array<std::int16_t, kReverbUpTaps> kReverbFirTaps20 = {
    -2,    4,     -20,  70,    -206, 532,  -1232, 2664, -5920, 20492,
    20492, -5920, 2664, -1232, 532,  -206, 70,    -20,  4,     -2,
};

// Exact 512-entry psx-spx Gaussian interpolation table (verified against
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

void WriteRamLe16(std::uint8_t* ram, std::uint32_t addr, std::int16_t value) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        core::memory::MemoryCopy(&ram[addr], &value, sizeof(value));
    }
    else
    {
        core::WriteLe16(&ram[addr], static_cast<std::uint16_t>(value));
    }
}

[[nodiscard]] inline std::int32_t LoadRamLeS16Ptr(const std::uint8_t* ptr) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        std::int16_t val = 0;
        std::memcpy(&val, ptr, sizeof(val));
        return val;
    }
    else
    {
        return static_cast<std::int16_t>(core::ReadLe16(ptr));
    }
}

inline void StoreRamLeS16Ptr(std::uint8_t* ptr, std::int32_t value) noexcept
{
    const std::int16_t clamped = core::Clamp16(value);
    if constexpr (std::endian::native == std::endian::little)
    {
        std::memcpy(ptr, &clamped, sizeof(clamped));
    }
    else
    {
        core::WriteLe16(ptr, static_cast<std::uint16_t>(clamped));
    }
}

[[nodiscard]] inline std::int32_t ReverbFirDot20Scalar(const std::int16_t* samples) noexcept
{
    constexpr int kReverbHalfTaps = kReverbUpTaps / 2;
    std::int32_t acc = 0;
    for (int i = 0; i < kReverbHalfTaps; ++i)
    {
        acc += static_cast<std::int32_t>(kReverbFirTaps20[static_cast<std::size_t>(i)]) *
               (static_cast<std::int32_t>(samples[i]) +
                static_cast<std::int32_t>(samples[kReverbUpTaps - 1 - i]));
    }
    return acc;
}

[[nodiscard]] inline std::int32_t Mul15Coeff(std::int32_t sample, std::int32_t coeff) noexcept
{
    const auto prod = static_cast<std::int32_t>(static_cast<std::uint32_t>(sample) *
                                                static_cast<std::uint32_t>(coeff));
    return prod >> kFractionBits;
}

std::int16_t FixedVolume(std::uint16_t reg)
{
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(reg & kVolFixedMask) << 1U);
}

std::int32_t Mul15(std::int32_t sample, std::uint16_t reg)
{
    const auto coeff = static_cast<std::int32_t>(static_cast<std::int16_t>(reg));
    const auto prod = static_cast<std::int32_t>(static_cast<std::uint32_t>(sample) *
                                                static_cast<std::uint32_t>(coeff));
    return prod >> kFractionBits;
}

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

inline float FlushDenormalF(float value) noexcept
{
    constexpr std::uint32_t kExpMask = 0x7F800000U;
    return (std::bit_cast<std::uint32_t>(value) & kExpMask) == 0U ? 0.0F : value;
}

[[nodiscard]] inline float DcBlockCoeff() noexcept
{
    static const auto s_dc_coeff = static_cast<float>(
        std::exp((-2.0 * std::numbers::pi * static_cast<double>(kDcBlockCutoffHz)) /
                 static_cast<double>(kSPUSampleRate)));
    return s_dc_coeff;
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

[[nodiscard]] inline std::array<float, kCubicTaps> CubicHermiteWeights(float t) noexcept
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return {
        kHalfF * (-t + (kCubicTwoF * t2) - t3),
        kHalfF * (kCubicTwoF - (kCubicFiveF * t2) + (kCubicThreeF * t3)),
        kHalfF * (t + (kCubicFourF * t2) - (kCubicThreeF * t3)),
        kHalfF * (-t2 + t3),
    };
}

[[nodiscard]] inline float Sinc8DotScalar(const std::int16_t* samples,
                                          const float* weights) noexcept
{
    float acc = 0.0F;
    for (std::size_t k = 0U; k < kSincTaps; ++k)
    {
        acc += static_cast<float>(samples[k]) * weights[k];
    }
    return acc;
}

[[nodiscard]] inline float CubicHermiteDotScalar(const std::int16_t* samples, float frac) noexcept
{
    const auto w = CubicHermiteWeights(frac);
    return (static_cast<float>(samples[0]) * w[0]) + (static_cast<float>(samples[1]) * w[1]) +
           (static_cast<float>(samples[2]) * w[2]) +
           (static_cast<float>(samples[kGaussLastTap]) * w[kGaussLastTap]);
}

inline void ApplyStereoWidthScalar(float* stereo, std::size_t frames, float width) noexcept
{
    if (width == 1.0F)
    {
        return;
    }
    const float side_scale = kHalfF * width;
    for (std::size_t i = 0U; i < frames; ++i)
    {
        const float l = stereo[i * 2U];
        const float r = stereo[(i * 2U) + 1U];
        const float mid = kHalfF * (l + r);
        const float side = side_scale * (l - r);
        stereo[i * 2U] = mid + side;
        stereo[(i * 2U) + 1U] = mid - side;
    }
}

[[nodiscard]] inline float SoftLimitOneScalar(float x) noexcept
{
    const float ax = std::fabs(x);
    if (ax <= kLimiterThreshold)
    {
        return x;
    }
    const float excess = ax - kLimiterThreshold;
    const float limited =
        kLimiterThreshold + ((kLimiterHeadroom * excess) / (kLimiterHeadroom + excess));
    return std::copysign(limited, x);
}

inline void ApplySoftLimiterScalar(float* samples, std::size_t count) noexcept
{
    for (std::size_t i = 0U; i < count; ++i)
    {
        samples[i] = SoftLimitOneScalar(samples[i]);
    }
}

inline void ApplyDcBlockerScalar(float* stereo, std::size_t frames, std::array<float, 2>& x_prev,
                                 std::array<float, 2>& y_prev) noexcept
{
    const float r = DcBlockCoeff();
    float xl = x_prev[0];
    float xr = x_prev[1];
    float yl = y_prev[0];
    float yr = y_prev[1];
    for (std::size_t i = 0U; i < frames; ++i)
    {
        const float in_l = stereo[i * 2U];
        const float in_r = stereo[(i * 2U) + 1U];
        yl = FlushDenormalF((in_l - xl) + (r * yl));
        yr = FlushDenormalF((in_r - xr) + (r * yr));
        xl = in_l;
        xr = in_r;
        stereo[i * 2U] = yl;
        stereo[(i * 2U) + 1U] = yr;
    }
    x_prev[0] = xl;
    x_prev[1] = xr;
    y_prev[0] = yl;
    y_prev[1] = yr;
}

using ReverbFirDot20Fn = std::int32_t (*)(const std::int16_t*) noexcept;
using Sinc8DotFn = float (*)(const std::int16_t*, const float*) noexcept;
using CubicHermiteDotFn = float (*)(const std::int16_t*, float) noexcept;
using StereoWidthFn = void (*)(float*, std::size_t, float) noexcept;
using SoftLimiterFn = void (*)(float*, std::size_t) noexcept;

struct SpuSimdOps
{
    ReverbFirDot20Fn fir_dot20 = &ReverbFirDot20Scalar;
    Sinc8DotFn sinc8_dot = &Sinc8DotScalar;
    CubicHermiteDotFn cubic_hermite_dot = &CubicHermiteDotScalar;
    StereoWidthFn stereo_width = &ApplyStereoWidthScalar;
    SoftLimiterFn soft_limiter = &ApplySoftLimiterScalar;
};

inline constexpr SpuSimdOps kScalarSimdOps{};

#if defined(REVERB_ARCH_X86)
inline constexpr bool kHasX86Simd = true;
inline constexpr bool kHasArmSimd = false;

[[nodiscard]] REVERB_TARGET_SSE2 inline std::int32_t
ReverbFirDot20Sse2(const std::int16_t* samples) noexcept
{
    constexpr std::size_t kVecHalf = 8U;
    constexpr std::size_t kVecTail = 16U;
    constexpr int kShuffleHiLo = _MM_SHUFFLE(1, 0, 3, 2);
    constexpr int kShufflePairs = _MM_SHUFFLE(2, 3, 0, 1);
    const __m128i s0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples));
    const __m128i s1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples + kVecHalf));
    const __m128i s2 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(samples + kVecTail));
    const __m128i t0 = _mm_load_si128(reinterpret_cast<const __m128i*>(kReverbFirTaps20.data()));
    const __m128i t1 =
        _mm_load_si128(reinterpret_cast<const __m128i*>(kReverbFirTaps20.data() + kVecHalf));
    const __m128i t2 =
        _mm_loadl_epi64(reinterpret_cast<const __m128i*>(kReverbFirTaps20.data() + kVecTail));
    __m128i acc = _mm_add_epi32(_mm_madd_epi16(s0, t0), _mm_madd_epi16(s1, t1));
    acc = _mm_add_epi32(acc, _mm_madd_epi16(s2, t2));
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, kShuffleHiLo));
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, kShufflePairs));
    return _mm_cvtsi128_si32(acc);
}

[[nodiscard]] REVERB_TARGET_AVX2 inline std::int32_t
ReverbFirDot20Avx2(const std::int16_t* samples) noexcept
{
    constexpr std::size_t kVecTail = 16U;
    constexpr int kShuffleHiLo = _MM_SHUFFLE(1, 0, 3, 2);
    constexpr int kShufflePairs = _MM_SHUFFLE(2, 3, 0, 1);
    const __m256i s01 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(samples));
    const __m256i t01 =
        _mm256_load_si256(reinterpret_cast<const __m256i*>(kReverbFirTaps20.data()));
    const __m256i prod = _mm256_madd_epi16(s01, t01);
    __m128i acc = _mm_add_epi32(_mm256_castsi256_si128(prod), _mm256_extracti128_si256(prod, 1));
    const __m128i s2 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(samples + kVecTail));
    const __m128i t2 =
        _mm_loadl_epi64(reinterpret_cast<const __m128i*>(kReverbFirTaps20.data() + kVecTail));
    acc = _mm_add_epi32(acc, _mm_madd_epi16(s2, t2));
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, kShuffleHiLo));
    acc = _mm_add_epi32(acc, _mm_shuffle_epi32(acc, kShufflePairs));
    return _mm_cvtsi128_si32(acc);
}

[[nodiscard]] REVERB_TARGET_SSE2 inline float Sinc8DotSse2(const std::int16_t* samples,
                                                           const float* weights) noexcept
{
    const __m128i s16 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples));
    const __m128i sign = _mm_srai_epi16(s16, 15);
    const __m128 sf0 = _mm_cvtepi32_ps(_mm_unpacklo_epi16(s16, sign));
    const __m128 sf1 = _mm_cvtepi32_ps(_mm_unpackhi_epi16(s16, sign));
    const __m128 w0 = _mm_loadu_ps(weights);
    const __m128 w1 = _mm_loadu_ps(weights + 4U);
    __m128 acc = _mm_add_ps(_mm_mul_ps(sf0, w0), _mm_mul_ps(sf1, w1));
    acc = _mm_add_ps(acc, _mm_movehl_ps(acc, acc));
    acc = _mm_add_ss(acc, _mm_shuffle_ps(acc, acc, 1));
    return _mm_cvtss_f32(acc);
}

[[nodiscard]] REVERB_TARGET_AVX2 inline float Sinc8DotAvx2(const std::int16_t* samples,
                                                           const float* weights) noexcept
{
    const __m128i s16 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples));
    const __m256 sf = _mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(s16));
    const __m256 w = _mm256_loadu_ps(weights);
    const __m256 prod = _mm256_mul_ps(sf, w);
    __m128 acc = _mm_add_ps(_mm256_castps256_ps128(prod), _mm256_extractf128_ps(prod, 1));
    acc = _mm_add_ps(acc, _mm_movehl_ps(acc, acc));
    acc = _mm_add_ss(acc, _mm_shuffle_ps(acc, acc, 1));
    return _mm_cvtss_f32(acc);
}

[[nodiscard]] REVERB_TARGET_SSE2 inline float CubicHermiteDotSse2(const std::int16_t* samples,
                                                                  float frac) noexcept
{
    const auto w = CubicHermiteWeights(frac);
    const __m128i s16 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(samples));
    const __m128i sign = _mm_srai_epi16(s16, 15);
    const __m128 sf = _mm_cvtepi32_ps(_mm_unpacklo_epi16(s16, sign));
    __m128 acc = _mm_mul_ps(sf, _mm_loadu_ps(w.data()));
    acc = _mm_add_ps(acc, _mm_movehl_ps(acc, acc));
    acc = _mm_add_ss(acc, _mm_shuffle_ps(acc, acc, 1));
    return _mm_cvtss_f32(acc);
}

[[nodiscard]] REVERB_TARGET_AVX2 inline float CubicHermiteDotAvx2(const std::int16_t* samples,
                                                                  float frac) noexcept
{
    const auto w = CubicHermiteWeights(frac);
    const __m128i s16 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(samples));
    const __m128i sign = _mm_srai_epi16(s16, 15);
    const __m128 sf = _mm_cvtepi32_ps(_mm_unpacklo_epi16(s16, sign));
    __m128 acc = _mm_mul_ps(sf, _mm_loadu_ps(w.data()));
    acc = _mm_add_ps(acc, _mm_movehl_ps(acc, acc));
    acc = _mm_add_ss(acc, _mm_shuffle_ps(acc, acc, 1));
    return _mm_cvtss_f32(acc);
}

REVERB_TARGET_SSE2 inline void ApplyStereoWidthSse2(float* stereo, std::size_t frames,
                                                    float width) noexcept
{
    if (width == 1.0F)
    {
        return;
    }
    const __m128 half = _mm_set1_ps(kHalfF);
    const __m128 side_k = _mm_set1_ps(kHalfF * width);
    std::size_t i = 0U;
    for (; i + 2U <= frames; i += 2U)
    {
        const __m128 v = _mm_loadu_ps(stereo + (i * 2U)); // [L0, R0, L1, R1]
        const __m128 swapped = _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
        const __m128 mid = _mm_mul_ps(half, _mm_add_ps(v, swapped));
        const __m128 diff = _mm_sub_ps(v, swapped);
        const __m128 side = _mm_mul_ps(side_k, diff);
        _mm_storeu_ps(stereo + (i * 2U), _mm_add_ps(mid, side));
    }
    if (i < frames)
    {
        ApplyStereoWidthScalar(stereo + (i * 2U), frames - i, width);
    }
}

REVERB_TARGET_AVX2 inline void ApplyStereoWidthAvx2(float* stereo, std::size_t frames,
                                                    float width) noexcept
{
    if (width == 1.0F)
    {
        return;
    }
    const __m256 half = _mm256_set1_ps(kHalfF);
    const __m256 side_k = _mm256_set1_ps(kHalfF * width);
    std::size_t i = 0U;
    for (; i + kSseFloatLanes <= frames; i += kSseFloatLanes)
    {
        const __m256 v = _mm256_loadu_ps(stereo + (i * 2U));
        const __m256 swapped = _mm256_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
        const __m256 mid = _mm256_mul_ps(half, _mm256_add_ps(v, swapped));
        const __m256 side = _mm256_mul_ps(side_k, _mm256_sub_ps(v, swapped));
        _mm256_storeu_ps(stereo + (i * 2U), _mm256_add_ps(mid, side));
    }
    if (i < frames)
    {
        ApplyStereoWidthSse2(stereo + (i * 2U), frames - i, width);
    }
}

  #define BOF3_APPLY_SOFT_LIMITER_SIMD(VecT, Lanes, Prefix, TailFn)                                \
      const VecT sign_mask = Prefix##_set1_ps(-0.0F);                                              \
      const VecT thr = Prefix##_set1_ps(kLimiterThreshold);                                        \
      const VecT head = Prefix##_set1_ps(kLimiterHeadroom);                                        \
      const VecT zero = Prefix##_setzero_ps();                                                     \
      std::size_t i = 0U;                                                                          \
      for (; i + (Lanes) <= count; i += (Lanes))                                                   \
      {                                                                                            \
          const VecT x = Prefix##_loadu_ps(samples + i);                                           \
          const VecT ax = Prefix##_andnot_ps(sign_mask, x);                                        \
          const VecT excess = Prefix##_max_ps(zero, Prefix##_sub_ps(ax, thr));                     \
          const VecT comp =                                                                        \
              Prefix##_div_ps(Prefix##_mul_ps(head, excess), Prefix##_add_ps(head, excess));       \
          const VecT mag = Prefix##_min_ps(ax, thr);                                               \
          const VecT limited =                                                                     \
              Prefix##_or_ps(Prefix##_add_ps(mag, comp), Prefix##_and_ps(x, sign_mask));           \
          Prefix##_storeu_ps(samples + i, limited);                                                \
      }                                                                                            \
      if (i < count)                                                                               \
      {                                                                                            \
          TailFn(samples + i, count - i);                                                          \
      }

REVERB_TARGET_SSE2 inline void ApplySoftLimiterSse2(float* samples, std::size_t count) noexcept {
    BOF3_APPLY_SOFT_LIMITER_SIMD(__m128, kSseFloatLanes, _mm, ApplySoftLimiterScalar)}

REVERB_TARGET_AVX2 inline void ApplySoftLimiterAvx2(float* samples, std::size_t count) noexcept
{
    BOF3_APPLY_SOFT_LIMITER_SIMD(__m256, kAvxFloatLanes, _mm256, ApplySoftLimiterSse2)
}

  #undef BOF3_APPLY_SOFT_LIMITER_SIMD

inline constexpr SpuSimdOps kSse2SimdOps{
    .fir_dot20 = &ReverbFirDot20Sse2,
    .sinc8_dot = &Sinc8DotSse2,
    .cubic_hermite_dot = &CubicHermiteDotSse2,
    .stereo_width = &ApplyStereoWidthSse2,
    .soft_limiter = &ApplySoftLimiterSse2,
};
inline constexpr SpuSimdOps kAvx2SimdOps{
    .fir_dot20 = &ReverbFirDot20Avx2,
    .sinc8_dot = &Sinc8DotAvx2,
    .cubic_hermite_dot = &CubicHermiteDotAvx2,
    .stereo_width = &ApplyStereoWidthAvx2,
    .soft_limiter = &ApplySoftLimiterAvx2,
};
inline constexpr SpuSimdOps kNeonSimdOps = kScalarSimdOps;
#elif defined(REVERB_ARCH_ARM)
inline constexpr bool kHasX86Simd = false;
inline constexpr bool kHasArmSimd = true;

[[nodiscard]] inline std::int32_t ReverbFirDot20Neon(const std::int16_t* samples) noexcept
{
    constexpr std::size_t kVecHalf = 8U;
    constexpr std::size_t kVecTail = 16U;
    const int16x8_t s0 = vld1q_s16(samples);
    const int16x8_t s1 = vld1q_s16(samples + kVecHalf);
    const int16x4_t s2 = vld1_s16(samples + kVecTail);
    const int16x8_t t0 = vld1q_s16(kReverbFirTaps20.data());
    const int16x8_t t1 = vld1q_s16(kReverbFirTaps20.data() + kVecHalf);
    const int16x4_t t2 = vld1_s16(kReverbFirTaps20.data() + kVecTail);
    int32x4_t acc = vmull_s16(vget_low_s16(s0), vget_low_s16(t0));
    acc = vmlal_s16(acc, vget_high_s16(s0), vget_high_s16(t0));
    acc = vmlal_s16(acc, vget_low_s16(s1), vget_low_s16(t1));
    acc = vmlal_s16(acc, vget_high_s16(s1), vget_high_s16(t1));
    acc = vmlal_s16(acc, s2, t2);
  #if defined(__aarch64__) || defined(_M_ARM64)
    return vaddvq_s32(acc);
  #else
    const int32x2_t pair = vadd_s32(vget_low_s32(acc), vget_high_s32(acc));
    return vget_lane_s32(vpadd_s32(pair, pair), 0);
  #endif
}

[[nodiscard]] inline float Sinc8DotNeon(const std::int16_t* samples, const float* weights) noexcept
{
    const int16x8_t s16 = vld1q_s16(samples);
    const float32x4_t sf0 = vcvtq_f32_s32(vmovl_s16(vget_low_s16(s16)));
    const float32x4_t sf1 = vcvtq_f32_s32(vmovl_s16(vget_high_s16(s16)));
    const float32x4_t w0 = vld1q_f32(weights);
    const float32x4_t w1 = vld1q_f32(weights + 4U);
    const float32x4_t acc = vmlaq_f32(vmulq_f32(sf0, w0), sf1, w1);
  #if defined(__aarch64__) || defined(_M_ARM64)
    return vaddvq_f32(acc);
  #else
    const float32x2_t pair = vadd_f32(vget_low_f32(acc), vget_high_f32(acc));
    return vget_lane_f32(vpadd_f32(pair, pair), 0);
  #endif
}

[[nodiscard]] inline float CubicHermiteDotNeon(const std::int16_t* samples, float frac) noexcept
{
    const auto w = CubicHermiteWeights(frac);
    const int16x4_t s16 = vld1_s16(samples);
    const float32x4_t sf = vcvtq_f32_s32(vmovl_s16(s16));
    const float32x4_t acc = vmulq_f32(sf, vld1q_f32(w.data()));
  #if defined(__aarch64__) || defined(_M_ARM64)
    return vaddvq_f32(acc);
  #else
    const float32x2_t pair = vadd_f32(vget_low_f32(acc), vget_high_f32(acc));
    return vget_lane_f32(vpadd_f32(pair, pair), 0);
  #endif
}

inline void ApplyStereoWidthNeon(float* stereo, std::size_t frames, float width) noexcept
{
    if (width == 1.0F)
    {
        return;
    }
    const float32x4_t half = vdupq_n_f32(kHalfF);
    const float32x4_t side_k = vdupq_n_f32(kHalfF * width);
    std::size_t i = 0U;
    for (; i + 2U <= frames; i += 2U)
    {
        const float32x4_t v = vld1q_f32(stereo + (i * 2U));
        const float32x4_t swapped = vrev64q_f32(v);
        const float32x4_t mid = vmulq_f32(half, vaddq_f32(v, swapped));
        const float32x4_t side = vmulq_f32(side_k, vsubq_f32(v, swapped));
        vst1q_f32(stereo + (i * 2U), vaddq_f32(mid, side));
    }
    if (i < frames)
    {
        ApplyStereoWidthScalar(stereo + (i * 2U), frames - i, width);
    }
}

inline void ApplySoftLimiterNeon(float* samples, std::size_t count) noexcept
{
    const float32x4_t thr = vdupq_n_f32(kLimiterThreshold);
    const float32x4_t head = vdupq_n_f32(kLimiterHeadroom);
    const float32x4_t zero = vdupq_n_f32(0.0F);
    const uint32x4_t sign_mask = vdupq_n_u32(0x80000000U);
    std::size_t i = 0U;
    for (; i + 4U <= count; i += 4U)
    {
        const float32x4_t x = vld1q_f32(samples + i);
        const float32x4_t ax = vabsq_f32(x);
        const float32x4_t excess = vmaxq_f32(zero, vsubq_f32(ax, thr));
        const float32x4_t denom = vaddq_f32(head, excess);
        const float32x4_t numer = vmulq_f32(head, excess);
  #if defined(__aarch64__) || defined(_M_ARM64)
        const float32x4_t comp = vdivq_f32(numer, denom);
  #else
        float32x4_t inv = vrecpeq_f32(denom);
        inv = vmulq_f32(vrecpsq_f32(denom, inv), inv);
        inv = vmulq_f32(vrecpsq_f32(denom, inv), inv);
        const float32x4_t comp = vmulq_f32(numer, inv);
  #endif
        const float32x4_t mag = vaddq_f32(vminq_f32(ax, thr), comp);
        const float32x4_t limited = vreinterpretq_f32_u32(
            vbslq_u32(sign_mask, vreinterpretq_u32_f32(x), vreinterpretq_u32_f32(mag)));
        vst1q_f32(samples + i, limited);
    }
    if (i < count)
    {
        ApplySoftLimiterScalar(samples + i, count - i);
    }
}

inline constexpr SpuSimdOps kSse2SimdOps = kScalarSimdOps;
inline constexpr SpuSimdOps kAvx2SimdOps = kScalarSimdOps;
inline constexpr SpuSimdOps kNeonSimdOps{
    .fir_dot20 = &ReverbFirDot20Neon,
    .sinc8_dot = &Sinc8DotNeon,
    .cubic_hermite_dot = &CubicHermiteDotNeon,
    .stereo_width = &ApplyStereoWidthNeon,
    .soft_limiter = &ApplySoftLimiterNeon,
};
#else
inline constexpr bool kHasX86Simd = false;
inline constexpr bool kHasArmSimd = false;
inline constexpr SpuSimdOps kSse2SimdOps = kScalarSimdOps;
inline constexpr SpuSimdOps kAvx2SimdOps = kScalarSimdOps;
inline constexpr SpuSimdOps kNeonSimdOps = kScalarSimdOps;
#endif

[[nodiscard]] inline ReverbSimdKernel SelectReverbSimdKernel() noexcept
{
    const core::CPUFeatureSet& cpu = core::CPUFeatures();
    if constexpr (kHasX86Simd)
    {
        if (cpu.avx2)
        {
            return ReverbSimdKernel::Avx2;
        }
        if (cpu.sse2)
        {
            return ReverbSimdKernel::Sse2;
        }
    }
    if constexpr (kHasArmSimd)
    {
        if (cpu.neon)
        {
            return ReverbSimdKernel::Neon;
        }
    }
    (void)cpu;
    return ReverbSimdKernel::Scalar;
}

[[nodiscard]] inline const SpuSimdOps& GetSpuSimdOps(ReverbSimdKernel kernel) noexcept
{
    switch (kernel)
    {
    case ReverbSimdKernel::Avx2:
        return kAvx2SimdOps;
    case ReverbSimdKernel::Sse2:
        return kSse2SimdOps;
    case ReverbSimdKernel::Neon:
        return kNeonSimdOps;
    case ReverbSimdKernel::Scalar:
    case ReverbSimdKernel::Auto:
    default:
        return kScalarSimdOps;
    }
}

[[nodiscard]] inline ReverbFirDot20Fn GetReverbFirKernel(ReverbSimdKernel kernel) noexcept
{
    return GetSpuSimdOps(kernel).fir_dot20;
}

[[nodiscard]] inline std::int32_t ReverbFirDot20(const std::int16_t* samples) noexcept
{
    return GetSpuSimdOps(ActiveReverbSimdKernel()).fir_dot20(samples);
}

[[nodiscard]] inline Sinc8DotFn GetSinc8DotKernel(ReverbSimdKernel kernel) noexcept
{
    return GetSpuSimdOps(kernel).sinc8_dot;
}

[[nodiscard]] inline CubicHermiteDotFn GetCubicHermiteDotKernel(ReverbSimdKernel kernel) noexcept
{
    return GetSpuSimdOps(kernel).cubic_hermite_dot;
}

[[nodiscard]] inline StereoWidthFn GetStereoWidthKernel(ReverbSimdKernel kernel) noexcept
{
    return GetSpuSimdOps(kernel).stereo_width;
}

[[nodiscard]] inline SoftLimiterFn GetSoftLimiterKernel(ReverbSimdKernel kernel) noexcept
{
    return GetSpuSimdOps(kernel).soft_limiter;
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

[[nodiscard]] inline std::int16_t FloatToS16(float value) noexcept
{
    const float clamped = core::Clamp(value, -32768.0F, 32767.0F);
    return static_cast<std::int16_t>(core::RoundAwayFromZero(clamped));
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

struct alignas(kCacheLineAlign) DecodedBlock
{
    std::uint64_t raw0 = 0U;
    std::uint64_t raw1 = 0U;
    std::uint32_t prev_key = 0U;
    std::int16_t out_prev1 = 0;
    std::int16_t out_prev2 = 0;
    std::array<std::int16_t, kAdpcmBlockSamples> samples{};
    bool valid = false;
};

class DecodedBlockCache
{
public:
    static constexpr std::size_t kBlockCount = 256U;
    static constexpr std::size_t kBlockMask = kBlockCount - 1U;

    void Clear() noexcept
    {
        for (DecodedBlock& block : m_blocks)
        {
            block.valid = false;
        }
    }

    void InvalidateRange(std::uint32_t offset, std::uint32_t size) noexcept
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

    void Decode(std::uint32_t addr, const std::uint8_t* raw, std::int16_t& prev1,
                std::int16_t& prev2, std::int16_t* out) noexcept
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
        if (cached.valid && cached.raw0 == raw0 && cached.raw1 == raw1 &&
            cached.prev_key == prev_key) [[likely]]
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
        core::memory::MemoryCopy(out, cached.samples.data(),
                                 kAdpcmBlockSamples * sizeof(std::int16_t));
    }

private:
    static constexpr unsigned kBlockAddrShift = 4U;
    std::array<DecodedBlock, kBlockCount> m_blocks{};
};

DecodedBlockCache& ThreadBlockCache() noexcept
{
    thread_local DecodedBlockCache s_cache;
    return s_cache;
}

struct SPUReverbSnapshot
{
    std::uint32_t cursor = 0U;
    std::array<std::array<std::int32_t, 2>, kReverbInSize> input_ring{};
    std::array<std::array<std::int16_t, kReverbOutSize>, 2> output_ring{};
    std::array<std::uint32_t, 2> output_ticks{};
};

constexpr std::size_t kSnapshotVoiceMaskCount = 3U;

struct SPUSnapshotPod
{
    std::array<SPUVoice, kSPUNumVoices> voices{};
    VolumeSweep main_vol_l{};
    VolumeSweep main_vol_r{};
    std::uint32_t active_mask = 0U;
    std::uint32_t music_voice_mask = 0U;
    std::uint32_t next_keyon_music_mask = 0U;
    std::uint32_t transfer_addr = 0U;
    std::uint32_t ticks = 0U;
    std::int32_t noise_timer = 0;
    SPUReverbSnapshot reverb{};
    std::uint16_t capture_pos = 0U;
    std::int16_t noise_level = 1;
    std::array<std::uint16_t, kSPURegHalfwords> regs{};
    std::array<std::uint8_t, kSPURamSize> ram{};
};

SPUWriteObserver s_write_observer = nullptr;
void* s_write_observer_user = nullptr;
std::atomic<SPUDrainFn> s_spu_drain_fn{nullptr};

}

struct SPU::StudioHdReverbState
{
    static constexpr std::size_t kCombCount = 4U;
    static constexpr std::size_t kAllpassCount = 2U;
    static constexpr std::size_t kStereoSpread = 23U;
    static constexpr std::array<std::size_t, kCombCount> kCombLensL = {1557U, 1617U, 1491U, 1422U};
    static constexpr std::array<std::size_t, kCombCount> kCombLensR = {
        kCombLensL[0] + kStereoSpread,
        kCombLensL[1] + kStereoSpread,
        kCombLensL[2] + kStereoSpread,
        kCombLensL[3] + kStereoSpread,
    };
    static constexpr std::array<std::size_t, kAllpassCount> kApfLensL = {556U, 441U};
    static constexpr std::array<std::size_t, kAllpassCount> kApfLensR = {
        kApfLensL[0] + kStereoSpread,
        kApfLensL[1] + kStereoSpread,
    };
    static constexpr std::size_t kMaxCombLen = 1700U;
    static constexpr std::size_t kMaxApfLen = 640U;
    static constexpr float kAllpassGain = 0.5F;
    static constexpr float kInputScale = 0.015F;
    static constexpr float kOutputScale = 0.25F;
    static constexpr float kInvInt16 = 1.0F / 32768.0F;
    static constexpr float kInt16Scale = 32768.0F;
    static constexpr float kFeedbackBase = 0.55F;
    static constexpr float kFeedbackRange = 0.37F;
    static constexpr float kDampBase = 0.12F;
    static constexpr float kDampRange = 0.43F;

    std::array<std::array<std::array<float, kMaxCombLen>, kCombCount>, 2> comb_buf{};
    std::array<std::array<float, kCombCount>, 2> comb_lp{};
    std::array<std::array<std::size_t, kCombCount>, 2> comb_pos{};
    std::array<std::array<std::array<float, kMaxApfLen>, kAllpassCount>, 2> apf_buf{};
    std::array<std::array<std::size_t, kAllpassCount>, 2> apf_pos{};

    void Reset() noexcept
    {
        comb_buf = {};
        comb_lp = {};
        comb_pos = {};
        apf_buf = {};
        apf_pos = {};
    }

    static float FlushDenormal(float value) noexcept
    {
        constexpr std::uint32_t kExpMask = 0x7F800000U;
        return (std::bit_cast<std::uint32_t>(value) & kExpMask) == 0U ? 0.0F : value;
    }

    float StepChannel(std::size_t ch, float input, float feedback, float damp) noexcept
    {
        const auto& comb_lens = (ch == 0U) ? kCombLensL : kCombLensR;
        const auto& apf_lens = (ch == 0U) ? kApfLensL : kApfLensR;
        const float damp_inv = 1.0F - damp;
        auto& c_buf = comb_buf[ch];
        auto& c_lp = comb_lp[ch];
        auto& c_pos = comb_pos[ch];
        float acc = 0.0F;
        for (std::size_t i = 0U; i < kCombCount; ++i)
        {
            const std::size_t len = comb_lens[i];
            std::size_t pos = c_pos[i];
            const float delayed = c_buf[i][pos];
            const float lp = FlushDenormal((delayed * damp_inv) + (c_lp[i] * damp));
            c_lp[i] = lp;
            c_buf[i][pos] = FlushDenormal(input + (lp * feedback));
            c_pos[i] = (++pos >= len) ? 0U : pos;
            acc += delayed;
        }
        auto& a_buf = apf_buf[ch];
        auto& a_pos = apf_pos[ch];
        for (std::size_t i = 0U; i < kAllpassCount; ++i)
        {
            const std::size_t len = apf_lens[i];
            std::size_t pos = a_pos[i];
            const float buf_out = a_buf[i][pos];
            a_buf[i][pos] = FlushDenormal(acc + (buf_out * kAllpassGain));
            acc = buf_out - (acc * kAllpassGain);
            a_pos[i] = (++pos >= len) ? 0U : pos;
        }
        return acc;
    }
};

SPU::SPU() = default;
SPU::~SPU() = default;

void SPU::Init()
{
    if (m_initialized)
    {
        return;
    }
    Reset(false);
    SetRegRaw(kRegSPUCnt, kCntSPUEnable | kCntMuteSPU | kCntCdEnable);
    SetRegRaw(kRegMainVolL, kBootMainVol);
    SetRegRaw(kRegMainVolR, kBootMainVol);
    SetRegRaw(kRegCdVolL, kBootCdVol);
    SetRegRaw(kRegCdVolR, kBootCdVol);
    m_main_vol_l.current = FixedVolume(kBootMainVol);
    m_main_vol_r.current = FixedVolume(kBootMainVol);
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
    (void)GetSinc8Table();
    (void)DcBlockCoeff();
    m_initialized = true;
}

void SPU::Reset(bool hot)
{
    if (!hot)
    {
        m_ram.fill(0U);
        ThreadBlockCache().Clear();
        ResetReverbCaches(0U, kReverbInSize, true, true);
    }
    else
    {
        ResetReverbCaches(static_cast<std::uint32_t>(kSPURamSize), kReverbInSize, true, false);
    }
    m_voices = {};
    m_voice_window = {};
    m_regs.fill(0U);
    m_active_mask = 0U;
    m_transfer_addr = 0U;
    m_ticks = 0U;
    m_capture_pos = 0U;
    m_noise_level = 1;
    m_noise_timer = 0;
    m_main_vol_l = {};
    m_main_vol_r = {};
    m_reverb = {};
    m_music_voice_mask = 0U;
    m_next_keyon_music_mask = 0U;
    m_dc_x_prev = {};
    m_dc_y_prev = {};
    m_initialized = true;
    SyncExternalRegs();
}

void SPU::BindExternalRegs(std::uint16_t* regs)
{
    m_external_regs = regs;
    SyncExternalRegs();
}

void SPU::SetRegRaw(std::size_t index, std::uint16_t value)
{
    m_regs[index] = value;
    if (m_external_regs != nullptr)
    {
        m_external_regs[index] = value;
    }
}

void SPU::SyncExternalRegs() const
{
    if (m_external_regs != nullptr)
    {
        core::memory::MemoryCopy(m_external_regs, m_regs.data(), kSPURegBytes);
    }
}

void SPU::SetTransferAddr(std::uint32_t addr)
{
    m_transfer_addr = addr & kRamMask;
}

void SPU::InvalidateReverbZero(std::uint32_t offset, std::uint32_t size) noexcept
{
    if (size == 0U || m_reverb_zero_base >= kSPURamSize)
    {
        return;
    }
    const std::uint32_t pos = offset & kRamMask;
    const std::uint32_t end = pos + size;
    if (end > m_reverb_zero_base || end > kSPURamSize)
    {
        m_reverb_zero_base = static_cast<std::uint32_t>(kSPURamSize);
        m_reverb_ram_scanned = false;
    }
}

void SPU::FifoWrite(std::uint16_t word)
{
    constexpr std::uint16_t kSpuByteMask = 0xFFU;
    constexpr unsigned kSpuByteShift = 8U;
    InvalidateReverbZero(m_transfer_addr, 2U);
    ThreadBlockCache().InvalidateRange(m_transfer_addr, 2U);
    m_ram[m_transfer_addr] = static_cast<std::uint8_t>(word & kSpuByteMask);
    m_ram[(m_transfer_addr + 1U) & kRamMask] =
        static_cast<std::uint8_t>((word >> kSpuByteShift) & kSpuByteMask);
    m_transfer_addr = (m_transfer_addr + 2U) & kRamMask;
}

void SPU::MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const
{
    auto* out = static_cast<std::uint8_t*>(dst);
    std::uint32_t pos = offset & kRamMask;
    std::uint32_t remaining = size;
    while (remaining > 0U)
    {
        const std::uint32_t chunk =
            std::min<std::uint32_t>(remaining, static_cast<std::uint32_t>(kSPURamSize) - pos);
        core::memory::MemoryCopy(out, &m_ram[pos], chunk);
        out += chunk;
        pos = (pos + chunk) & kRamMask;
        remaining -= chunk;
    }
}

void SPU::MemWrite(std::uint32_t offset, const void* src, std::uint32_t size)
{
    InvalidateReverbZero(offset, size);
    ThreadBlockCache().InvalidateRange(offset, size);
    const auto* in = static_cast<const std::uint8_t*>(src);
    std::uint32_t pos = offset & kRamMask;
    std::uint32_t remaining = size;
    while (remaining > 0U)
    {
        const std::uint32_t chunk =
            std::min<std::uint32_t>(remaining, static_cast<std::uint32_t>(kSPURamSize) - pos);
        core::memory::MemoryCopy(&m_ram[pos], in, chunk);
        in += chunk;
        pos = (pos + chunk) & kRamMask;
        remaining -= chunk;
    }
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
    v.key_off_pending = false;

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

void SPU::WriteControlReg(std::size_t idx, std::uint16_t value)
{
    switch (idx)
    {
    case kRegMainVolL:
        if ((value & kVolSweepBit) == 0U)
        {
            m_main_vol_l.current = FixedVolume(value);
            SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
        }
        break;
    case kRegMainVolR:
        if ((value & kVolSweepBit) == 0U)
        {
            m_main_vol_r.current = FixedVolume(value);
            SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
        }
        break;
    case kRegKeyOnLo:
        ApplyVoiceMask(0U, kLoVoiceCount, value, true);
        break;
    case kRegKeyOnHi:
        ApplyVoiceMask(kLoVoiceCount, kHiVoiceCount, value, true);
        break;
    case kRegKeyOffLo:
        ApplyVoiceMask(0U, kLoVoiceCount, value, false);
        break;
    case kRegKeyOffHi:
        ApplyVoiceMask(kLoVoiceCount, kHiVoiceCount, value, false);
        break;
    case kRegTransAddr:
        SetTransferAddr(static_cast<std::uint32_t>(value) << kAddrShift);
        break;
    case kRegRevBase:
        m_reverb.cursor = ReverbBase();
        if (m_reverb.cursor < m_reverb_zero_base)
        {
            m_reverb_ram_scanned = false;
        }
        break;
    case kRegTransFifo:
        FifoWrite(value);
        break;
    default:
        break;
    }
}

void SPU::WriteReg(std::uint32_t reg_offset, std::uint16_t value)
{
    if (reg_offset >= kSPURegBytes || (reg_offset & 1U) != 0U)
    {
        return;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == kRegSPUStat || idx == kRegEndxLo || idx == kRegEndxHi)
    {
        return;
    }
    SetRegRaw(idx, value);
    if (reg_offset < kVoiceTableEnd)
    {
        WriteVoiceReg(reg_offset / kVoiceRegBytes, idx % kVoiceRegStride, idx, value);
        return;
    }
    WriteControlReg(idx, value);
}

std::uint16_t SPU::ReadReg(std::uint32_t reg_offset) const
{
    if ((reg_offset & 1U) != 0U)
    {
        return 0U;
    }
    constexpr std::uint32_t kVoiceCurVolBase = 0x200U;
    constexpr std::uint32_t kVoiceCurVolEnd = kVoiceCurVolBase + (kSPUNumVoices * 4U);
    if (reg_offset >= kVoiceCurVolBase && reg_offset < kVoiceCurVolEnd)
    {
        const std::size_t voice = (reg_offset - kVoiceCurVolBase) >> 2U;
        const std::int16_t cur =
            (reg_offset & 2U) == 0U ? m_voices[voice].vol_l.current : m_voices[voice].vol_r.current;
        return static_cast<std::uint16_t>(cur);
    }
    if (reg_offset >= kSPURegBytes)
    {
        return 0U;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == kRegTransAddr)
    {
        return static_cast<std::uint16_t>((m_transfer_addr >> kAddrShift) & kU16Mask);
    }
    if (idx == kRegSPUStat)
    {
        return static_cast<std::uint16_t>((m_regs[kRegSPUCnt] & kStatModeMask) |
                                          (m_regs[kRegSPUStat] & kStatCaptureHalf));
    }
    return m_regs[idx];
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
    ThreadBlockCache().Decode(v.cur_addr, raw, v.adpcm_prev1, v.adpcm_prev2,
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

std::int32_t RegBytes(std::uint16_t reg_val) noexcept
{
    return static_cast<std::int32_t>(reg_val) << kAddrShift;
}

constexpr std::size_t kReverbCombCount = 4U;
constexpr std::size_t kReverbComb3Idx = 3U;

struct SPU::ReverbBlockParams
{
    std::uint32_t base = 0U;
    std::int32_t span = 0;
    bool write_enabled = false;
    std::int32_t v_wall = 0;
    std::int32_t v_iir = 0;
    std::int32_t v_comb1 = 0;
    std::int32_t v_comb2 = 0;
    std::int32_t v_comb3 = 0;
    std::int32_t v_comb4 = 0;
    std::int32_t v_apf1 = 0;
    std::int32_t v_apf2 = 0;
    std::array<std::int32_t, 2> v_in{};
    std::array<std::int32_t, 2> m_same{};
    std::array<std::int32_t, 2> m_same_prev{};
    std::array<std::int32_t, 2> d_same{};
    std::array<std::int32_t, 2> m_diff{};
    std::array<std::int32_t, 2> m_diff_prev{};
    std::array<std::int32_t, 2> d_diff_other{};
    std::array<std::array<std::int32_t, kReverbCombCount>, 2> m_comb{};
    std::array<std::int32_t, 2> m_apf1{};
    std::array<std::int32_t, 2> d_apf1{};
    std::array<std::int32_t, 2> m_apf2{};
    std::array<std::int32_t, 2> d_apf2{};
};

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

std::uint32_t SPU::ReverbBase() const
{
    constexpr auto kLastPair = static_cast<std::uint32_t>(kSPURamSize - 2U);
    const std::uint32_t raw =
        (static_cast<std::uint32_t>(m_regs[kRegRevBase]) << kAddrShift) & kRamMask;
    return std::min(raw, kLastPair) & ~1U;
}

namespace
{
std::int32_t NormReverbOffset(std::int32_t off, std::int32_t span) noexcept
{
    off %= span;
    return off < 0 ? (off + span) : off;
}
}

static_assert(kRevMRSame == kRevMLSame + 1U);
static_assert(kRevDRSame == kRevDLSame + 1U);
static_assert(kRevMRDiff == kRevMLDiff + 1U);
static_assert(kRevDRDiff == kRevDLDiff + 1U);
static_assert(kRevMRApf1 == kRevMLApf1 + 1U);
static_assert(kRevMRApf2 == kRevMLApf2 + 1U);
static_assert(kRevVRIn == kRevVLIn + 1U);
static_assert(kRevMRComb1 == kRevMLComb1 + 1U);
static_assert(kRevMRComb2 == kRevMLComb2 + 1U);
static_assert(kRevMRComb3 == kRevMLComb3 + 1U);
static_assert(kRevMRComb4 == kRevMLComb4 + 1U);

SPU::ReverbBlockParams SPU::BuildReverbBlockParams() const noexcept
{
    const std::uint16_t* const r = &m_regs[kRegRevBaseIdx];
    const std::uint32_t base = ReverbBase();
    const auto span = static_cast<std::int32_t>(kSPURamSize - base);
    const auto s16 = [](std::uint16_t reg) noexcept -> std::int32_t
    { return static_cast<std::int16_t>(reg); };
    ReverbBlockParams rp{
        .base = base,
        .span = span,
        .write_enabled = (m_regs[kRegSPUCnt] & kCntRevMasterEnable) != 0U,
        .v_wall = s16(r[kRevVWall]),
        .v_iir = s16(r[kRevVIir]),
        .v_comb1 = s16(r[kRevVComb1]),
        .v_comb2 = s16(r[kRevVComb2]),
        .v_comb3 = s16(r[kRevVComb3]),
        .v_comb4 = s16(r[kRevVComb4]),
        .v_apf1 = s16(r[kRevVApf1]),
        .v_apf2 = s16(r[kRevVApf2]),
    };
    const auto d_apf1 = static_cast<std::int32_t>(r[kRevDApf1]);
    const auto d_apf2 = static_cast<std::int32_t>(r[kRevDApf2]);
    for (std::size_t c = 0U; c < 2U; ++c)
    {
        const std::int32_t ms = RegBytes(r[kRevMLSame + c]);
        const std::int32_t md = RegBytes(r[kRevMLDiff + c]);
        rp.v_in[c] = s16(r[kRevVLIn + c]);
        rp.m_same[c] = NormReverbOffset(ms, span);
        rp.m_same_prev[c] = NormReverbOffset(ms - 2, span);
        rp.d_same[c] = NormReverbOffset(RegBytes(r[kRevDLSame + c]), span);
        rp.m_diff[c] = NormReverbOffset(md, span);
        rp.m_diff_prev[c] = NormReverbOffset(md - 2, span);
        rp.d_diff_other[c] = NormReverbOffset(RegBytes(r[kRevDLDiff + (c ^ 1U)]), span);
        rp.m_comb[c][0] = NormReverbOffset(RegBytes(r[kRevMLComb1 + c]), span);
        rp.m_comb[c][1] = NormReverbOffset(RegBytes(r[kRevMLComb2 + c]), span);
        rp.m_comb[c][2] = NormReverbOffset(RegBytes(r[kRevMLComb3 + c]), span);
        rp.m_comb[c][kReverbComb3Idx] = NormReverbOffset(RegBytes(r[kRevMLComb4 + c]), span);
        rp.m_apf1[c] = NormReverbOffset(RegBytes(r[kRevMLApf1 + c]), span);
        rp.d_apf1[c] = NormReverbOffset(
            (static_cast<std::int32_t>(r[kRevMLApf1 + c]) - d_apf1) << kAddrShift, span);
        rp.m_apf2[c] = NormReverbOffset(RegBytes(r[kRevMLApf2 + c]), span);
        rp.d_apf2[c] = NormReverbOffset(
            (static_cast<std::int32_t>(r[kRevMLApf2 + c]) - d_apf2) << kAddrShift, span);
    }
    return rp;
}

namespace
{
struct ReverbChannelPtrs
{
    std::uint8_t* m_same = nullptr;
    std::uint8_t* m_same_prev = nullptr;
    const std::uint8_t* d_same = nullptr;
    std::uint8_t* m_diff = nullptr;
    std::uint8_t* m_diff_prev = nullptr;
    const std::uint8_t* d_diff_other = nullptr;
    std::array<const std::uint8_t*, kReverbCombCount> m_comb{};
    const std::uint8_t* d_apf1 = nullptr;
    std::uint8_t* m_apf1 = nullptr;
    const std::uint8_t* d_apf2 = nullptr;
    std::uint8_t* m_apf2 = nullptr;
};

struct ReverbGains
{
    std::int32_t v_wall = 0;
    std::int32_t v_iir = 0;
    std::int32_t v_comb1 = 0;
    std::int32_t v_comb2 = 0;
    std::int32_t v_comb3 = 0;
    std::int32_t v_comb4 = 0;
    std::int32_t v_apf1 = 0;
    std::int32_t v_apf2 = 0;
    std::int32_t v_in = 0;
};

[[nodiscard]] inline std::uint8_t* WrapReverbTap(std::uint8_t* ram_base, std::int32_t rel,
                                                 std::int32_t off, std::int32_t span,
                                                 std::uint32_t& safe_pairs) noexcept
{
    std::int32_t w = rel + off;
    if (w >= span)
    {
        w -= span;
    }
    const auto avail = static_cast<std::uint32_t>(span - w) >> 1U;
    safe_pairs = std::min(safe_pairs, avail);
    return ram_base + static_cast<std::uint32_t>(w);
}

template <bool WriteEnabled>
[[nodiscard]] inline std::int16_t
StepReverbNetworkPtrs(const ReverbChannelPtrs& p, const ReverbGains& g, std::int32_t ds,
                      std::size_t off, std::int32_t& wrote_or) noexcept
{
    if constexpr (WriteEnabled)
    {
        const std::int32_t v_in = Mul15Coeff(ds, g.v_in);
        const std::int32_t sprev = LoadRamLeS16Ptr(p.m_same_prev + off);
        const std::int16_t ms = core::Clamp16(
            Mul15Coeff(v_in + Mul15Coeff(LoadRamLeS16Ptr(p.d_same + off), g.v_wall) - sprev,
                       g.v_iir) +
            sprev);
        StoreRamLeS16Ptr(p.m_same + off, ms);
        const std::int32_t dprev = LoadRamLeS16Ptr(p.m_diff_prev + off);
        const std::int16_t md = core::Clamp16(
            Mul15Coeff(v_in + Mul15Coeff(LoadRamLeS16Ptr(p.d_diff_other + off), g.v_wall) - dprev,
                       g.v_iir) +
            dprev);
        StoreRamLeS16Ptr(p.m_diff + off, md);
        wrote_or |= static_cast<std::int32_t>(ms) | static_cast<std::int32_t>(md);
    }
    std::int32_t comb = Mul15Coeff(LoadRamLeS16Ptr(p.m_comb[0] + off), g.v_comb1);
    comb += Mul15Coeff(LoadRamLeS16Ptr(p.m_comb[1] + off), g.v_comb2);
    comb += Mul15Coeff(LoadRamLeS16Ptr(p.m_comb[2] + off), g.v_comb3);
    comb += Mul15Coeff(LoadRamLeS16Ptr(p.m_comb[kReverbComb3Idx] + off), g.v_comb4);
    const std::int32_t delayed1 = LoadRamLeS16Ptr(p.d_apf1 + off);
    const std::int32_t next1 = comb - Mul15Coeff(delayed1, g.v_apf1);
    if constexpr (WriteEnabled)
    {
        const std::int16_t a1w = core::Clamp16(next1);
        StoreRamLeS16Ptr(p.m_apf1 + off, a1w);
        wrote_or |= static_cast<std::int32_t>(a1w);
    }
    const std::int32_t apf1 = Mul15Coeff(next1, g.v_apf1) + delayed1;
    const std::int32_t delayed2 = LoadRamLeS16Ptr(p.d_apf2 + off);
    const std::int32_t next2 = apf1 - Mul15Coeff(delayed2, g.v_apf2);
    if constexpr (WriteEnabled)
    {
        const std::int16_t a2w = core::Clamp16(next2);
        StoreRamLeS16Ptr(p.m_apf2 + off, a2w);
        wrote_or |= static_cast<std::int32_t>(a2w);
    }
    return core::Clamp16(Mul15Coeff(next2, g.v_apf2) + delayed2);
}

[[nodiscard]] inline bool IsBufferAllZeroS16(const std::int16_t* data, std::size_t count) noexcept
{
    std::uint32_t acc = 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        acc |= static_cast<std::uint16_t>(data[i]);
    }
    return acc == 0U;
}

[[nodiscard]] bool IsRamRangeAllZero(const std::uint8_t* data, std::size_t size) noexcept
{
    std::size_t offset = 0U;
    std::uint64_t acc = 0U;
    while (offset + sizeof(std::uint64_t) <= size)
    {
        std::uint64_t word = 0U;
        std::memcpy(&word, data + offset, sizeof(word));
        acc |= word;
        offset += sizeof(std::uint64_t);
    }
    while (offset < size)
    {
        acc |= data[offset];
        ++offset;
    }
    return acc == 0U;
}

[[nodiscard]] inline bool AreOutputRingsZero(const SPUReverbState& rev) noexcept
{
    return IsBufferAllZeroS16(rev.output_ring[0].data(), kReverbOutSize) &&
           IsBufferAllZeroS16(rev.output_ring[1].data(), kReverbOutSize);
}

template <auto FirFn>
[[nodiscard]] inline std::int32_t
DownsampleFromHalf(const std::array<std::array<std::int16_t, kReverbInSize>, 2>& halves,
                   std::uint32_t centre, std::uint32_t tap_parity) noexcept
{
    const std::uint32_t first_slot = (centre - kReverbDownDelay) & kReverbInMask;
    const std::uint32_t start = first_slot >> 1U;
    const std::uint32_t center_slot = (centre & kReverbInMask) >> 1U;
    const std::int32_t fir_acc = FirFn(&halves[tap_parity][start]);
    const std::int64_t acc =
        (static_cast<std::int64_t>(halves[tap_parity ^ 1U][center_slot]) << kFractionBits) +
        static_cast<std::int64_t>(fir_acc);
    return core::Clamp16(static_cast<std::int32_t>(acc >> (kFractionBits + 1U)));
}

template <auto FirFn>
[[nodiscard]] inline std::int32_t UpsampleFromRing(const std::int16_t* ring, std::uint32_t t,
                                                   bool on_output_frame) noexcept
{
    if (on_output_frame)
    {
        return ring[(t - kReverbUpDelay) & kReverbOutMask];
    }
    const std::uint32_t start = (t - static_cast<std::uint32_t>(kReverbUpTaps)) & kReverbOutMask;
    return core::Clamp16(FirFn(ring + start) >> kFractionBits);
}

inline void WriteInputHalfMirror(std::array<std::array<std::int16_t, kReverbInSize>, 2>& halves,
                                 std::uint32_t parity, std::uint32_t half_idx,
                                 std::int16_t sample) noexcept
{
    halves[parity][half_idx] = sample;
    halves[parity][half_idx + kReverbHalfSize] = sample;
}

inline void WriteOutputRingMirror(std::int16_t* ring, std::uint32_t out_idx,
                                  std::int16_t value) noexcept
{
    ring[out_idx] = value;
    ring[out_idx + kReverbOutSize] = value;
}

template <bool WriteEnabled>
void FillReverbChannelPtrs(std::uint8_t* ram_base, std::int32_t rel, std::int32_t span,
                           std::size_t c, ReverbChannelPtrs& p, const auto& rp,
                           std::uint32_t& safe_pairs) noexcept
{
    if constexpr (WriteEnabled)
    {
        p.m_same = WrapReverbTap(ram_base, rel, rp.m_same[c], span, safe_pairs);
        p.m_same_prev = WrapReverbTap(ram_base, rel, rp.m_same_prev[c], span, safe_pairs);
        p.d_same = WrapReverbTap(ram_base, rel, rp.d_same[c], span, safe_pairs);
        p.m_diff = WrapReverbTap(ram_base, rel, rp.m_diff[c], span, safe_pairs);
        p.m_diff_prev = WrapReverbTap(ram_base, rel, rp.m_diff_prev[c], span, safe_pairs);
        p.d_diff_other = WrapReverbTap(ram_base, rel, rp.d_diff_other[c], span, safe_pairs);
    }
    for (std::size_t k = 0U; k < kReverbCombCount; ++k)
    {
        p.m_comb[k] = WrapReverbTap(ram_base, rel, rp.m_comb[c][k], span, safe_pairs);
    }
    p.d_apf1 = WrapReverbTap(ram_base, rel, rp.d_apf1[c], span, safe_pairs);
    p.m_apf1 = WrapReverbTap(ram_base, rel, rp.m_apf1[c], span, safe_pairs);
    p.d_apf2 = WrapReverbTap(ram_base, rel, rp.d_apf2[c], span, safe_pairs);
    p.m_apf2 = WrapReverbTap(ram_base, rel, rp.m_apf2[c], span, safe_pairs);
}

template <bool WriteEnabled>
std::uint32_t PrepareReverbChannelPtrs(std::uint8_t* ram_base, std::int32_t rel, std::int32_t span,
                                       std::uint32_t max_pairs,
                                       std::array<ReverbChannelPtrs, 2>& ptrs,
                                       const auto& rp) noexcept
{
    std::uint32_t safe_pairs = std::min(max_pairs, static_cast<std::uint32_t>(span - rel) >> 1U);
    FillReverbChannelPtrs<WriteEnabled>(ram_base, rel, span, 0U, ptrs[0], rp, safe_pairs);
    FillReverbChannelPtrs<WriteEnabled>(ram_base, rel, span, 1U, ptrs[1], rp, safe_pairs);
    return safe_pairs;
}

template <bool WriteEnabled, bool ZeroInput, auto FirFn>
inline std::int16_t
StepReverbPairChannel(std::size_t ch, std::uint32_t n, std::uint32_t h0, std::int16_t in_sample_l,
                      std::int16_t in_sample_r,
                      std::array<std::array<std::int16_t, kReverbInSize>, 2>& in_h0,
                      std::array<std::array<std::int16_t, kReverbInSize>, 2>& in_h1,
                      const ReverbChannelPtrs& p, const ReverbGains& g, std::size_t off,
                      std::int16_t* out_ring, std::uint32_t& t_ch, std::int32_t& wrote_or) noexcept
{
    if constexpr (!ZeroInput)
    {
        const auto parity = static_cast<std::uint32_t>(ch);
        WriteInputHalfMirror(in_h0, parity, h0, in_sample_l);
        WriteInputHalfMirror(in_h1, parity, h0, in_sample_r);
    }
    std::int32_t ds = 0;
    if constexpr (WriteEnabled && !ZeroInput)
    {
        ds = DownsampleFromHalf<FirFn>((ch == 0U) ? in_h0 : in_h1, n - kReverbDownDelay,
                                       static_cast<std::uint32_t>(ch));
    }
    const std::int16_t rev_out = StepReverbNetworkPtrs<WriteEnabled>(p, g, ds, off, wrote_or);
    WriteOutputRingMirror(out_ring, (t_ch++) & kReverbOutMask, rev_out);
    return rev_out;
}
} // namespace

template <bool WriteEnabled>
std::int16_t SPU::ReverbNetworkImpl(int ch, std::int32_t input, const ReverbBlockParams& rp)
{
    const auto c = static_cast<std::size_t>(ch);
    const std::int32_t rel =
        static_cast<std::int32_t>(m_reverb.cursor) - static_cast<std::int32_t>(rp.base);
    std::uint32_t unused_pairs = 1U;
    ReverbChannelPtrs p{};
    FillReverbChannelPtrs<WriteEnabled>(m_ram.data() + rp.base, rel, rp.span, c, p, rp,
                                        unused_pairs);
    const ReverbGains g{rp.v_wall,  rp.v_iir,  rp.v_comb1, rp.v_comb2, rp.v_comb3,
                        rp.v_comb4, rp.v_apf1, rp.v_apf2,  rp.v_in[c]};
    std::int32_t wrote_or = 0;
    const std::int16_t out = StepReverbNetworkPtrs<WriteEnabled>(p, g, input, 0U, wrote_or);
    if constexpr (WriteEnabled)
    {
        if (wrote_or != 0)
        {
            m_reverb_zero_base = static_cast<std::uint32_t>(kSPURamSize);
            m_reverb_ram_scanned = false;
        }
    }
    return out;
}

std::int16_t SPU::ReverbNetwork(int ch, std::int32_t input, const ReverbBlockParams& rp)
{
    return rp.write_enabled ? ReverbNetworkImpl<true>(ch, input, rp)
                            : ReverbNetworkImpl<false>(ch, input, rp);
}

std::int32_t SPU::ReverbDownsample(int ch, std::uint32_t centre) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t first_slot = (centre - kReverbDownDelay) & kReverbInMask;
    const std::uint32_t tap_parity = first_slot & 1U;
    const std::uint32_t start = first_slot >> 1U;
    const std::uint32_t center_slot = (centre & kReverbInMask) >> 1U;
    const std::int16_t* samples = &m_reverb.input_half[c_idx][tap_parity][start];
    const std::int32_t fir_acc = ReverbFirDot20(samples);
    const std::int64_t acc =
        (static_cast<std::int64_t>(m_reverb.input_half[c_idx][tap_parity ^ 1U][center_slot])
         << kFractionBits) +
        static_cast<std::int64_t>(fir_acc);
    return core::Clamp16(static_cast<std::int32_t>(acc >> (kFractionBits + 1U)));
}

std::int32_t SPU::ReverbUpsample(int ch, bool on_output_frame) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t t = m_reverb.output_ticks[c_idx];
    if (on_output_frame)
    {
        return m_reverb.output_ring[c_idx][(t - kReverbUpDelay) & kReverbOutMask];
    }
    const std::uint32_t start = (t - static_cast<std::uint32_t>(kReverbUpTaps)) & kReverbOutMask;
    const std::int16_t* samples = &m_reverb.output_ring[c_idx][start];
    return core::Clamp16(ReverbFirDot20(samples) >> kFractionBits);
}

std::pair<std::int32_t, std::int32_t> SPU::ReverbTick(std::int32_t in_left, std::int32_t in_right,
                                                      const ReverbBlockParams& rp)
{
    const std::uint32_t n = m_ticks;
    const int ch = static_cast<int>(n & 1U);
    const std::uint32_t parity = n & 1U;
    const std::uint32_t half_idx = (n >> 1U) & kReverbHalfMask;
    const auto s_left = static_cast<std::int16_t>(in_left);
    const auto s_right = static_cast<std::int16_t>(in_right);
    m_reverb.input_half[0][parity][half_idx] = s_left;
    m_reverb.input_half[0][parity][half_idx + kReverbHalfSize] = s_left;
    m_reverb.input_half[1][parity][half_idx] = s_right;
    m_reverb.input_half[1][parity][half_idx + kReverbHalfSize] = s_right;
    if ((s_left | s_right) != 0)
    {
        m_reverb_quiet_in = 0U;
        m_reverb_quiet_blocks = 0U;
        m_reverb_out_zero = false;
    }
    const std::int32_t ds = rp.write_enabled ? ReverbDownsample(ch, n - kReverbDownDelay) : 0;
    const std::uint32_t slot = m_reverb.output_ticks[static_cast<std::size_t>(ch)]++;
    const std::uint32_t out_idx = slot & kReverbOutMask;
    const std::int16_t rev_out = ReverbNetwork(ch, ds, rp);
    m_reverb.output_ring[static_cast<std::size_t>(ch)][out_idx] = rev_out;
    m_reverb.output_ring[static_cast<std::size_t>(ch)][out_idx + kReverbOutSize] = rev_out;
    if (rev_out != 0)
    {
        m_reverb_out_zero = false;
    }
    if (ch == 1)
    {
        AdvanceReverbCursor(rp.base, 1U);
    }
    return {ReverbUpsample(0, ch == 1), ReverbUpsample(1, ch == 0)};
}

void SPU::ResetReverbCaches(std::uint32_t zero_base, std::uint16_t quiet_in, bool out_zero,
                            bool ram_scanned) noexcept
{
    m_reverb_zero_base = zero_base;
    m_reverb_quiet_in = quiet_in;
    m_reverb_quiet_blocks = 0U;
    m_reverb_out_zero = out_zero;
    m_reverb_ram_scanned = ram_scanned;
    if (m_studio_hd != nullptr)
    {
        m_studio_hd->Reset();
    }
}

void SPU::AdvanceReverbCursor(std::uint32_t base, std::uint32_t pairs) noexcept
{
    const auto span = static_cast<std::uint32_t>(kSPURamSize - base);
    const std::uint32_t rel = m_reverb.cursor - base;
    const std::uint32_t adv = (pairs * 2U) % span;
    const std::uint32_t next = rel + adv;
    m_reverb.cursor = base + ((next >= span) ? (next - span) : next);
}

void SPU::AdvanceDormantReverb(int block, const ReverbBlockParams& rp) noexcept
{
    const auto count = static_cast<std::uint32_t>(block);
    const std::uint32_t first_odd = m_ticks & 1U;
    const std::uint32_t even_ticks = (count + (first_odd ^ 1U)) >> 1U;
    const std::uint32_t odd_ticks = (count + first_odd) >> 1U;
    m_reverb.output_ticks[0] += even_ticks;
    m_reverb.output_ticks[1] += odd_ticks;
    if (odd_ticks > 0U)
    {
        AdvanceReverbCursor(rp.base, odd_ticks);
    }
    m_ticks += count;
}

bool SPU::TrySkipDormantReverb(std::int32_t* out_l, std::int32_t* out_r, int block,
                               const ReverbBlockParams& rp, bool in_zero) noexcept
{
    if (!in_zero || m_reverb_quiet_in < kReverbInSize)
    {
        return false;
    }
    if (!m_reverb_out_zero)
    {
        if (!AreOutputRingsZero(m_reverb))
        {
            return false;
        }
        m_reverb_out_zero = true;
    }
    if (rp.base < m_reverb_zero_base)
    {
        if (m_reverb_ram_scanned || ++m_reverb_quiet_blocks < kReverbScanDelayBlocks)
        {
            return false;
        }
        if (!IsRamRangeAllZero(m_ram.data() + rp.base, kSPURamSize - rp.base))
        {
            m_reverb_ram_scanned = true;
            return false;
        }
        m_reverb_zero_base = rp.base;
    }
    const auto bytes = static_cast<std::size_t>(block) * sizeof(std::int32_t);
    core::memory::MemorySet(out_l, 0, bytes);
    core::memory::MemorySet(out_r, 0, bytes);
    AdvanceDormantReverb(block, rp);
    return true;
}

template <bool WriteEnabled, bool ZeroInput, auto FirFn>
std::int32_t SPU::ReverbProcessChunk(std::size_t pairs, const std::int16_t* in_l,
                                     const std::int16_t* in_r, std::int32_t* out_l,
                                     std::int32_t* out_r, const ReverbBlockParams& rp) noexcept
{
    const std::int32_t rel =
        static_cast<std::int32_t>(m_reverb.cursor) - static_cast<std::int32_t>(rp.base);
    std::array<ReverbChannelPtrs, 2> ptrs{};
    const std::uint32_t safe_pairs = PrepareReverbChannelPtrs<WriteEnabled>(
        m_ram.data() + rp.base, rel, rp.span, static_cast<std::uint32_t>(pairs), ptrs, rp);
    const ReverbGains g0{rp.v_wall,  rp.v_iir,  rp.v_comb1, rp.v_comb2, rp.v_comb3,
                         rp.v_comb4, rp.v_apf1, rp.v_apf2,  rp.v_in[0]};
    const ReverbGains g1{rp.v_wall,  rp.v_iir,  rp.v_comb1, rp.v_comb2, rp.v_comb3,
                         rp.v_comb4, rp.v_apf1, rp.v_apf2,  rp.v_in[1]};
    std::int32_t wrote_or = 0;
    std::int32_t rev_out_or = 0;
    std::uint32_t n = m_ticks;
    for (std::uint32_t p = 0U; p < safe_pairs; ++p)
    {
        const std::size_t i0 = static_cast<std::size_t>(p) * 2U;
        const std::size_t i1 = i0 + 1U;
        const std::uint32_t h0 = (n >> 1U) & kReverbHalfMask;
        const std::int16_t rev0 = StepReverbPairChannel<WriteEnabled, ZeroInput, FirFn>(
            0U, n, h0, in_l[i0], in_r[i0], m_reverb.input_half[0], m_reverb.input_half[1], ptrs[0],
            g0, i0, m_reverb.output_ring[0].data(), m_reverb.output_ticks[0], wrote_or);
        out_l[i0] = UpsampleFromRing<FirFn>(m_reverb.output_ring[0].data(),
                                            m_reverb.output_ticks[0], false);
        out_r[i0] =
            UpsampleFromRing<FirFn>(m_reverb.output_ring[1].data(), m_reverb.output_ticks[1], true);
        ++n;
        const std::int16_t rev1 = StepReverbPairChannel<WriteEnabled, ZeroInput, FirFn>(
            1U, n, h0, in_l[i1], in_r[i1], m_reverb.input_half[0], m_reverb.input_half[1], ptrs[1],
            g1, i0, m_reverb.output_ring[1].data(), m_reverb.output_ticks[1], wrote_or);
        out_l[i1] =
            UpsampleFromRing<FirFn>(m_reverb.output_ring[0].data(), m_reverb.output_ticks[0], true);
        out_r[i1] = UpsampleFromRing<FirFn>(m_reverb.output_ring[1].data(),
                                            m_reverb.output_ticks[1], false);
        ++n;
        rev_out_or |= static_cast<std::int32_t>(rev0) | static_cast<std::int32_t>(rev1);
    }
    if constexpr (WriteEnabled)
    {
        if (wrote_or != 0)
        {
            m_reverb_zero_base = static_cast<std::uint32_t>(kSPURamSize);
            m_reverb_ram_scanned = false;
        }
    }
    m_reverb_out_zero = m_reverb_out_zero && (rev_out_or == 0);
    m_ticks = n;
    AdvanceReverbCursor(rp.base, safe_pairs);
    return static_cast<std::int32_t>(safe_pairs);
}

template <bool WriteEnabled, bool ZeroInput>
int SPU::ReverbProcessPairsScalar(const std::int16_t* in_l, const std::int16_t* in_r,
                                  std::int32_t* out_l, std::int32_t* out_r, int pos, int block,
                                  const ReverbBlockParams& rp) noexcept
{
    while (pos + 2 <= block)
    {
        const auto rem_pairs = static_cast<std::size_t>(block - pos) >> 1U;
        pos += ReverbProcessChunk<WriteEnabled, ZeroInput, &ReverbFirDot20Scalar>(
                   rem_pairs, in_l + pos, in_r + pos, out_l + pos, out_r + pos, rp) *
               2;
    }
    return pos;
}

template <bool WriteEnabled, bool ZeroInput>
REVERB_TARGET_SSE2 int SPU::ReverbProcessPairsSse2(const std::int16_t* in_l,
                                                   const std::int16_t* in_r, std::int32_t* out_l,
                                                   std::int32_t* out_r, int pos, int block,
                                                   const ReverbBlockParams& rp) noexcept
{
    while (pos + 2 <= block)
    {
        const auto rem_pairs = static_cast<std::size_t>(block - pos) >> 1U;
        pos += ReverbProcessChunk<WriteEnabled, ZeroInput, kSse2SimdOps.fir_dot20>(
                   rem_pairs, in_l + pos, in_r + pos, out_l + pos, out_r + pos, rp) *
               2;
    }
    return pos;
}

template <bool WriteEnabled, bool ZeroInput>
REVERB_TARGET_AVX2 int SPU::ReverbProcessPairsAvx2(const std::int16_t* in_l,
                                                   const std::int16_t* in_r, std::int32_t* out_l,
                                                   std::int32_t* out_r, int pos, int block,
                                                   const ReverbBlockParams& rp) noexcept
{
    while (pos + 2 <= block)
    {
        const auto rem_pairs = static_cast<std::size_t>(block - pos) >> 1U;
        pos += ReverbProcessChunk<WriteEnabled, ZeroInput, kAvx2SimdOps.fir_dot20>(
                   rem_pairs, in_l + pos, in_r + pos, out_l + pos, out_r + pos, rp) *
               2;
    }
    return pos;
}

template <bool WriteEnabled, bool ZeroInput>
int SPU::ReverbProcessPairsNeon(const std::int16_t* in_l, const std::int16_t* in_r,
                                std::int32_t* out_l, std::int32_t* out_r, int pos, int block,
                                const ReverbBlockParams& rp) noexcept
{
    while (pos + 2 <= block)
    {
        const auto rem_pairs = static_cast<std::size_t>(block - pos) >> 1U;
        pos += ReverbProcessChunk<WriteEnabled, ZeroInput, kNeonSimdOps.fir_dot20>(
                   rem_pairs, in_l + pos, in_r + pos, out_l + pos, out_r + pos, rp) *
               2;
    }
    return pos;
}

constexpr std::size_t kReverbDispatchModes = 4U;

const std::array<SPU::ReverbPairsFn, kReverbDispatchModes>&
SPU::GetReverbPairsTable(ReverbSimdKernel kernel) noexcept
{
    static constexpr std::array<ReverbPairsFn, kReverbDispatchModes> kScalarTable = {
        &SPU::ReverbProcessPairsScalar<false, false>,
        &SPU::ReverbProcessPairsScalar<false, true>,
        &SPU::ReverbProcessPairsScalar<true, false>,
        &SPU::ReverbProcessPairsScalar<true, true>,
    };
    static constexpr std::array<ReverbPairsFn, kReverbDispatchModes> kAvx2Table = {
        &SPU::ReverbProcessPairsAvx2<false, false>,
        &SPU::ReverbProcessPairsAvx2<false, true>,
        &SPU::ReverbProcessPairsAvx2<true, false>,
        &SPU::ReverbProcessPairsAvx2<true, true>,
    };
    static constexpr std::array<ReverbPairsFn, kReverbDispatchModes> kSse2Table = {
        &SPU::ReverbProcessPairsSse2<false, false>,
        &SPU::ReverbProcessPairsSse2<false, true>,
        &SPU::ReverbProcessPairsSse2<true, false>,
        &SPU::ReverbProcessPairsSse2<true, true>,
    };
    static constexpr std::array<ReverbPairsFn, kReverbDispatchModes> kNeonTable = {
        &SPU::ReverbProcessPairsNeon<false, false>,
        &SPU::ReverbProcessPairsNeon<false, true>,
        &SPU::ReverbProcessPairsNeon<true, false>,
        &SPU::ReverbProcessPairsNeon<true, true>,
    };
    switch (kernel)
    {
    case ReverbSimdKernel::Avx2:
        return kHasX86Simd ? kAvx2Table : kScalarTable;
    case ReverbSimdKernel::Sse2:
        return kHasX86Simd ? kSse2Table : kScalarTable;
    case ReverbSimdKernel::Neon:
        return kHasArmSimd ? kNeonTable : kScalarTable;
    case ReverbSimdKernel::Scalar:
    case ReverbSimdKernel::Auto:
    default:
        return kScalarTable;
    }
}

void SPU::ReverbProcessHardware(const std::int16_t* in_l, const std::int16_t* in_r,
                                std::int32_t* out_l, std::int32_t* out_r, int block,
                                const ReverbBlockParams& rp)
{
    const auto count = static_cast<std::size_t>(block);
    const bool in_zero = IsBufferAllZeroS16(in_l, count) && IsBufferAllZeroS16(in_r, count);
    if (TrySkipDormantReverb(out_l, out_r, block, rp, in_zero))
    {
        return;
    }
    if (!in_zero)
    {
        m_reverb_quiet_in = 0U;
        m_reverb_quiet_blocks = 0U;
        m_reverb_out_zero = false;
    }
    int pos = 0;
    if ((m_ticks & 1U) != 0U && pos < block)
    {
        const auto [rl, rr] = ReverbTick(in_l[pos], in_r[pos], rp);
        out_l[pos] = rl;
        out_r[pos] = rr;
        ++m_ticks;
        ++pos;
    }
    const bool zero_in = in_zero && (m_reverb_quiet_in >= kReverbInSize);
    const std::array<ReverbPairsFn, kReverbDispatchModes>& dispatch =
        GetReverbPairsTable(ActiveReverbSimdKernel());
    const std::size_t mode = (rp.write_enabled ? 2U : 0U) | (zero_in ? 1U : 0U);
    pos = (this->*dispatch[mode])(in_l, in_r, out_l, out_r, pos, block, rp);
    if (pos < block)
    {
        const auto [rl, rr] = ReverbTick(in_l[pos], in_r[pos], rp);
        out_l[pos] = rl;
        out_r[pos] = rr;
        ++m_ticks;
    }
    if (in_zero && m_reverb_quiet_in < kReverbInSize)
    {
        m_reverb_quiet_in = static_cast<std::uint16_t>(std::min<std::uint32_t>(
            kReverbInSize, m_reverb_quiet_in + static_cast<std::uint32_t>(block)));
    }
}

void SPU::ReverbProcessStudioHd(const std::int16_t* in_l, const std::int16_t* in_r,
                                std::int32_t* out_l, std::int32_t* out_r, int block,
                                const ReverbBlockParams& rp) noexcept
{
    if (m_studio_hd == nullptr)
    {
        m_studio_hd.reset(new (std::nothrow) StudioHdReverbState());
    }
    if (m_studio_hd == nullptr)
    {
        ReverbProcessHardware(in_l, in_r, out_l, out_r, block, rp);
        return;
    }
    const float wall = std::min(1.0F, static_cast<float>(core::memory::AbsInt(rp.v_wall)) *
                                          StudioHdReverbState::kInvInt16);
    const float iir = std::min(1.0F, static_cast<float>(core::memory::AbsInt(rp.v_iir)) *
                                         StudioHdReverbState::kInvInt16);
    const float feedback =
        StudioHdReverbState::kFeedbackBase + (wall * StudioHdReverbState::kFeedbackRange);
    const float damp =
        StudioHdReverbState::kDampBase + ((1.0F - iir) * StudioHdReverbState::kDampRange);
    const float in_gain_l = rp.write_enabled
                                ? (static_cast<float>(rp.v_in[0]) * StudioHdReverbState::kInvInt16 *
                                   StudioHdReverbState::kInputScale)
                                : 0.0F;
    const float in_gain_r = rp.write_enabled
                                ? (static_cast<float>(rp.v_in[1]) * StudioHdReverbState::kInvInt16 *
                                   StudioHdReverbState::kInputScale)
                                : 0.0F;
    const float scale = StudioHdReverbState::kOutputScale * StudioHdReverbState::kInt16Scale;
    StudioHdReverbState& st = *m_studio_hd;
    for (int i = 0; i < block; ++i)
    {
        const float mono_l = static_cast<float>(in_l[i]) * in_gain_l;
        const float mono_r = static_cast<float>(in_r[i]) * in_gain_r;
        const float wet_l = st.StepChannel(0U, mono_l, feedback, damp);
        const float wet_r = st.StepChannel(1U, mono_r, feedback, damp);
        out_l[i] = core::Clamp16(static_cast<std::int32_t>(wet_l * scale));
        out_r[i] = core::Clamp16(static_cast<std::int32_t>(wet_r * scale));
    }
    AdvanceDormantReverb(block, rp);
}

void SPU::ReverbProcessStudioHdFloat(const float* in_l, const float* in_r, float* out_l,
                                     float* out_r, int block, const ReverbBlockParams& rp) noexcept
{
    if (m_studio_hd == nullptr)
    {
        m_studio_hd.reset(new (std::nothrow) StudioHdReverbState());
    }
    if (m_studio_hd == nullptr)
    {
        std::fill_n(out_l, static_cast<std::size_t>(block), 0.0F);
        std::fill_n(out_r, static_cast<std::size_t>(block), 0.0F);
        AdvanceDormantReverb(block, rp);
        return;
    }
    const float wall = std::min(1.0F, static_cast<float>(core::memory::AbsInt(rp.v_wall)) *
                                          StudioHdReverbState::kInvInt16);
    const float iir = std::min(1.0F, static_cast<float>(core::memory::AbsInt(rp.v_iir)) *
                                         StudioHdReverbState::kInvInt16);
    const float feedback =
        StudioHdReverbState::kFeedbackBase + (wall * StudioHdReverbState::kFeedbackRange);
    const float damp =
        StudioHdReverbState::kDampBase + ((1.0F - iir) * StudioHdReverbState::kDampRange);
    const float in_gain_l = rp.write_enabled
                                ? (static_cast<float>(rp.v_in[0]) * StudioHdReverbState::kInvInt16 *
                                   StudioHdReverbState::kInputScale)
                                : 0.0F;
    const float in_gain_r = rp.write_enabled
                                ? (static_cast<float>(rp.v_in[1]) * StudioHdReverbState::kInvInt16 *
                                   StudioHdReverbState::kInputScale)
                                : 0.0F;
    StudioHdReverbState& st = *m_studio_hd;
    for (int i = 0; i < block; ++i)
    {
        const float mono_l = in_l[i] * in_gain_l;
        const float mono_r = in_r[i] * in_gain_r;
        out_l[i] = st.StepChannel(0U, mono_l, feedback, damp) * StudioHdReverbState::kOutputScale;
        out_r[i] = st.StepChannel(1U, mono_r, feedback, damp) * StudioHdReverbState::kOutputScale;
    }
    AdvanceDormantReverb(block, rp);
}

void SPU::ReverbProcessBlock(const std::int16_t* in_l, const std::int16_t* in_r,
                             std::int32_t* out_l, std::int32_t* out_r, int block,
                             const ReverbBlockParams& rp)
{
    if (m_reverb_quality == ReverbQuality::StudioHd)
    {
        ReverbProcessStudioHd(in_l, in_r, out_l, out_r, block, rp);
        return;
    }
    ReverbProcessHardware(in_l, in_r, out_l, out_r, block, rp);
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

struct SPU::VoiceBlockCtx
{
    bool use_noise = false;
    bool use_pmon = false;
    bool record_prev = false;
    bool reverb_send = false;
    const std::int16_t* noise_buf = nullptr;
    std::int16_t* prev_voice_buf = nullptr;
    std::int32_t* dry_l = nullptr;
    std::int32_t* dry_r = nullptr;
    std::int32_t* rev_l = nullptr;
    std::int32_t* rev_r = nullptr;
    std::int16_t* cap_v1 = nullptr;
    std::int16_t* cap_v3 = nullptr;
};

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

struct SPU::VoiceBlockParams
{
    std::uint16_t reg_vl = 0U;
    std::uint16_t reg_vr = 0U;
    std::uint32_t pitch = 0U;
    std::uint32_t clamped_pitch = 0U;
    bool fixed_vl = false;
    bool fixed_vr = false;
    std::int16_t fixed_vl_val = 0;
    std::int16_t fixed_vr_val = 0;
    std::int32_t bus_gain = kMixGainUnityQ8;
};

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
        const Sinc8DotFn sinc_fn = GetSinc8DotKernel(kernel);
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
        const CubicHermiteDotFn cubic_fn = GetCubicHermiteDotKernel(kernel);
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
            EmitSimpleVoiceRunFloat(voice, i, run, ctx, p.fixed_vl_val, p.fixed_vr_val, step);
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
        raw = FloatToS16(SampleVoiceFloat(voice, idx, v.counter));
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

struct SPU::VoiceBlockCtxFloat
{
    bool use_noise = false;
    bool use_pmon = false;
    bool record_prev = false;
    bool reverb_send = false;
    const std::int16_t* noise_buf = nullptr;
    std::int16_t* prev_voice_buf = nullptr;
    float* dry_l = nullptr;
    float* dry_r = nullptr;
    float* rev_l = nullptr;
    float* rev_r = nullptr;
    std::int16_t* cap_v1 = nullptr;
    std::int16_t* cap_v3 = nullptr;
};

float SPU::SampleVoiceFloat(std::size_t voice, std::size_t idx,
                            std::uint32_t counter) const noexcept
{
    const std::int16_t* const win = m_voice_window[voice].data();
    switch (m_voice_interpolation)
    {
    case VoiceInterpolation::Sinc8:
        return InterpolateSinc8Ptr(win + idx, counter, GetSinc8DotKernel(ActiveReverbSimdKernel()));
    case VoiceInterpolation::CubicHermite:
        return InterpolateCubicHermitePtr(win + kVoiceWindowGaussOffset + idx, counter,
                                          GetCubicHermiteDotKernel(ActiveReverbSimdKernel()));
    case VoiceInterpolation::Gaussian:
    default:
        return static_cast<float>(
            InterpolateGaussPtr(win + kVoiceWindowGaussOffset + idx, counter));
    }
}

template <VoiceInterpolation Interp, bool ReverbSend>
void SPU::RenderSimpleVoiceChunkFloat(std::size_t voice, int start, int count,
                                      const VoiceBlockCtxFloat& ctx, std::int32_t vl_cur,
                                      std::int32_t vr_cur, std::uint32_t step) noexcept
{
    SPUVoice& v = m_voices[voice];
    const std::int16_t* const win = m_voice_window[voice].data();
    const float env_f = static_cast<float>(v.env_level) * kInvInt16F;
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
        sinc_fn = GetSinc8DotKernel(ActiveReverbSimdKernel());
    }
    else if constexpr (Interp == VoiceInterpolation::CubicHermite)
    {
        cubic_fn = GetCubicHermiteDotKernel(ActiveReverbSimdKernel());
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
                                  std::int32_t vr_cur, std::uint32_t step) noexcept
{
    SPUVoice& v = m_voices[voice];
    if (v.env_level == 0 || (vl_cur == 0 && vr_cur == 0))
    {
        v.counter += step * static_cast<std::uint32_t>(run);
        return;
    }
    using ChunkFn = void (SPU::*)(std::size_t, int, int, const VoiceBlockCtxFloat&, std::int32_t,
                                  std::int32_t, std::uint32_t) noexcept;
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
    (this->*kDispatch[interp_idx][rev_idx])(voice, start, run, ctx, vl_cur, vr_cur, step);
}

void SPU::RenderSimpleVoiceBlockFloat(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx,
                                      const VoiceBlockParams& p)
{
    RenderSimpleVoiceBlockImpl(voice, block, ctx, p);
}

template <bool SimpleVoice>
bool SPU::RenderVoiceFrameFloat(std::size_t voice, int i, const VoiceBlockCtxFloat& ctx,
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
    const float raw = (!SimpleVoice && ctx.use_noise) ? static_cast<float>(ctx.noise_buf[i])
                                                      : SampleVoiceFloat(voice, idx, v.counter);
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

constexpr int kMinVoiceGain16 = -32768;
constexpr int kMaxVoiceGain16 = 32767;

void SPU::RenderScaledSimpleVoiceBlockFloat(std::size_t voice, int block,
                                            const VoiceBlockCtxFloat& ctx,
                                            const VoiceBlockParams& p)
{
    if (p.bus_gain == kMixGainUnityQ8)
    {
        RenderSimpleVoiceBlockFloat(voice, block, ctx, p);
        return;
    }
    VoiceBlockParams scaled = p;
    const int vl_scaled = (static_cast<int>(p.fixed_vl_val) * p.bus_gain) / kMixGainUnityQ8;
    const int vr_scaled = (static_cast<int>(p.fixed_vr_val) * p.bus_gain) / kMixGainUnityQ8;
    scaled.fixed_vl_val =
        static_cast<std::int16_t>(std::clamp(vl_scaled, kMinVoiceGain16, kMaxVoiceGain16));
    scaled.fixed_vr_val =
        static_cast<std::int16_t>(std::clamp(vr_scaled, kMinVoiceGain16, kMaxVoiceGain16));
    scaled.bus_gain = kMixGainUnityQ8;
    RenderSimpleVoiceBlockFloat(voice, block, ctx, scaled);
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
        RenderScaledSimpleVoiceBlockFloat(voice, block, ctx, p);
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        if (!RenderVoiceFrameFloat<SimpleVoice>(voice, i, ctx, p))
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

namespace
{
std::int32_t VolumeToQ8(float volume) noexcept
{
    const float clamped = core::Clamp(volume, 0.0F, 1.0F);
    return core::RoundAwayFromZero(clamped * static_cast<float>(kMixGainUnityQ8));
}
} // namespace

void SPU::SetMusicVolume(float volume) noexcept
{
    m_music_gain_q8 = VolumeToQ8(volume);
}

void SPU::SetSfxVolume(float volume) noexcept
{
    m_sfx_gain_q8 = VolumeToQ8(volume);
}

void SPU::SetMusicVoiceMask(std::uint32_t mask) noexcept
{
    m_music_voice_mask = mask;
}

void SPU::MarkNextKeyOnMusic(std::size_t voice) noexcept
{
    if (voice < kSPUNumVoices)
    {
        m_next_keyon_music_mask |= (1U << voice);
    }
}

void SPU::SetReverbQuality(ReverbQuality quality) noexcept
{
    if (m_reverb_quality == quality)
    {
        return;
    }
    m_reverb_quality = quality;
    if (quality == ReverbQuality::StudioHd)
    {
        if (m_studio_hd == nullptr)
        {
            m_studio_hd.reset(new (std::nothrow) StudioHdReverbState());
        }
        if (m_studio_hd != nullptr)
        {
            m_studio_hd->Reset();
        }
    }
}

void SPU::SetVoiceInterpolation(VoiceInterpolation mode) noexcept
{
    m_voice_interpolation = mode;
}

void SPU::SetMixQuality(MixQuality quality) noexcept
{
    if (m_mix_quality == quality)
    {
        return;
    }
    m_mix_quality = quality;
    m_dc_x_prev = {};
    m_dc_y_prev = {};
}

void SPU::SetStereoWidth(float width) noexcept
{
    m_stereo_width = core::Clamp(width, kStereoWidthMin, kStereoWidthMax);
}

void SPU::ApplyMasteringFloat(float* interleaved_stereo, int frames) noexcept
{
    if (frames <= 0)
    {
        return;
    }
    const auto frame_count = static_cast<std::size_t>(frames);
    const ReverbSimdKernel kernel = ActiveReverbSimdKernel();
    ApplyDcBlockerScalar(interleaved_stereo, frame_count, m_dc_x_prev, m_dc_y_prev);
    GetStereoWidthKernel(kernel)(interleaved_stereo, frame_count, m_stereo_width);
    GetSoftLimiterKernel(kernel)(interleaved_stereo, frame_count * 2U);
}

struct SPU::MixBlockParams
{
    bool unmuted = false;
    bool cd_enable = false;
    bool cd_reverb = false;
    bool fixed_ml = false;
    bool fixed_mr = false;
    bool reverb_active = false;
    std::uint16_t reg_cd_l = 0U;
    std::uint16_t reg_cd_r = 0U;
    std::uint16_t reg_rev_l = 0U;
    std::uint16_t reg_rev_r = 0U;
    std::uint16_t reg_main_l = 0U;
    std::uint16_t reg_main_r = 0U;
    std::int16_t fixed_ml_val = 0;
    std::int16_t fixed_mr_val = 0;
    std::int32_t music_gain_q8 = kMixGainUnityQ8;
};

void SPU::MixOneFrame(std::int16_t* out, std::size_t idx, const MixBlockParams& p,
                      const ReverbBlockParams& rp, std::int32_t dl, std::int32_t dr,
                      std::int32_t rl, std::int32_t rr, std::int16_t cd_l, std::int16_t cd_r,
                      std::int16_t cap_v1, std::int16_t cap_v3)
{
    if (p.cd_enable)
    {
        std::int32_t cm_l = Mul15(cd_l, p.reg_cd_l);
        std::int32_t cm_r = Mul15(cd_r, p.reg_cd_r);
        if (p.music_gain_q8 != kMixGainUnityQ8)
        {
            cm_l = (cm_l * p.music_gain_q8) >> kMixGainShiftQ8;
            cm_r = (cm_r * p.music_gain_q8) >> kMixGainShiftQ8;
        }
        dl += cm_l;
        dr += cm_r;
        if (p.cd_reverb)
        {
            rl += cm_l;
            rr += cm_r;
        }
    }
    const auto [ro_l, ro_r] =
        p.reverb_active ? ReverbTick(core::Clamp16(rl), core::Clamp16(rr), rp) : std::pair{0, 0};
    const std::int32_t ml_cur =
        StepSweepAndCurrent(m_main_vol_l, p.reg_main_l, p.fixed_ml, p.fixed_ml_val);
    const std::int32_t mr_cur =
        StepSweepAndCurrent(m_main_vol_r, p.reg_main_r, p.fixed_mr, p.fixed_mr_val);
    out[idx * 2U] =
        core::Clamp16(((core::Clamp16(dl) * ml_cur) >> kFractionBits) + Mul15(ro_l, p.reg_rev_l));
    out[(idx * 2U) + 1U] =
        core::Clamp16(((core::Clamp16(dr) * mr_cur) >> kFractionBits) + Mul15(ro_r, p.reg_rev_r));
    WriteCapture(0U, cd_l);
    WriteCapture(1U, cd_r);
    WriteCapture(2U, cap_v1);
    WriteCapture(kCaptureSlotV3, cap_v3);
    m_capture_pos = static_cast<std::uint16_t>((m_capture_pos + 2U) & kCaptureMask);
    ++m_ticks;
}

SPU::MixBlockParams SPU::BuildMixBlockParams() const noexcept
{
    const std::uint16_t spucnt = m_regs[kRegSPUCnt];
    const std::uint16_t reg_rev_l = m_regs[kRegRevVolL];
    const std::uint16_t reg_rev_r = m_regs[kRegRevVolR];
    const std::uint16_t reg_main_l = m_regs[kRegMainVolL];
    const std::uint16_t reg_main_r = m_regs[kRegMainVolR];
    const bool fixed_ml = (reg_main_l & kVolSweepBit) == 0U;
    const bool fixed_mr = (reg_main_r & kVolSweepBit) == 0U;
    return MixBlockParams{
        .unmuted = (spucnt & kCntMuteSPU) != 0U,
        .cd_enable = (spucnt & kCntCdEnable) != 0U,
        .cd_reverb = (spucnt & kCntCdReverb) != 0U,
        .fixed_ml = fixed_ml,
        .fixed_mr = fixed_mr,
        .reverb_active = (spucnt & kCntRevMasterEnable) != 0U || reg_rev_l != 0U || reg_rev_r != 0U,
        .reg_cd_l = m_regs[kRegCdVolL],
        .reg_cd_r = m_regs[kRegCdVolR],
        .reg_rev_l = reg_rev_l,
        .reg_rev_r = reg_rev_r,
        .reg_main_l = reg_main_l,
        .reg_main_r = reg_main_r,
        .fixed_ml_val = fixed_ml ? FixedVolume(reg_main_l) : std::int16_t{0},
        .fixed_mr_val = fixed_mr ? FixedVolume(reg_main_r) : std::int16_t{0},
        .music_gain_q8 = m_music_gain_q8,
    };
}

void SPU::MixBlockPrepareReverbInputs(int block, const MixBlockParams& params,
                                      const std::int32_t* dry_l, const std::int32_t* dry_r,
                                      const std::int32_t* rev_l, const std::int32_t* rev_r,
                                      const std::int16_t* cd_pcm, std::int32_t* mix_dl,
                                      std::int32_t* mix_dr, std::int16_t* rev_in_l,
                                      std::int16_t* rev_in_r) noexcept
{
    const std::int32_t mute_mask = params.unmuted ? -1 : 0;
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        std::int32_t dl = dry_l[idx] & mute_mask;
        std::int32_t dr = dry_r[idx] & mute_mask;
        std::int32_t rl = rev_l[idx] & mute_mask;
        std::int32_t rr = rev_r[idx] & mute_mask;
        if (params.cd_enable)
        {
            std::int32_t cm_l = Mul15(cd_pcm[idx * 2U], params.reg_cd_l);
            std::int32_t cm_r = Mul15(cd_pcm[(idx * 2U) + 1U], params.reg_cd_r);
            if (params.music_gain_q8 != kMixGainUnityQ8)
            {
                cm_l = (cm_l * params.music_gain_q8) >> kMixGainShiftQ8;
                cm_r = (cm_r * params.music_gain_q8) >> kMixGainShiftQ8;
            }
            dl += cm_l;
            dr += cm_r;
            if (params.cd_reverb)
            {
                rl += cm_l;
                rr += cm_r;
            }
        }
        mix_dl[idx] = dl;
        mix_dr[idx] = dr;
        rev_in_l[idx] = core::Clamp16(rl);
        rev_in_r[idx] = core::Clamp16(rr);
    }
}

void SPU::MixBlockWithReverb(std::int16_t* out, int block, const MixBlockParams& params,
                             const ReverbBlockParams& rp, const std::int32_t* dry_l,
                             const std::int32_t* dry_r, const std::int32_t* rev_l,
                             const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                             const std::int16_t* cap_v1, const std::int16_t* cap_v3)
{
    std::array<std::int32_t, kBlockMaxFrames> mix_dl;
    std::array<std::int32_t, kBlockMaxFrames> mix_dr;
    std::array<std::int16_t, kBlockMaxFrames> rev_in_l;
    std::array<std::int16_t, kBlockMaxFrames> rev_in_r;
    std::array<std::int32_t, kBlockMaxFrames> rev_out_l;
    std::array<std::int32_t, kBlockMaxFrames> rev_out_r;
    MixBlockPrepareReverbInputs(block, params, dry_l, dry_r, rev_l, rev_r, cd_pcm, mix_dl.data(),
                                mix_dr.data(), rev_in_l.data(), rev_in_r.data());
    ReverbProcessBlock(rev_in_l.data(), rev_in_r.data(), rev_out_l.data(), rev_out_r.data(), block,
                       rp);
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const std::int32_t ml_cur = StepSweepAndCurrent(m_main_vol_l, params.reg_main_l,
                                                        params.fixed_ml, params.fixed_ml_val);
        const std::int32_t mr_cur = StepSweepAndCurrent(m_main_vol_r, params.reg_main_r,
                                                        params.fixed_mr, params.fixed_mr_val);
        out[idx * 2U] = core::Clamp16(((core::Clamp16(mix_dl[idx]) * ml_cur) >> kFractionBits) +
                                      Mul15(rev_out_l[idx], params.reg_rev_l));
        out[(idx * 2U) + 1U] =
            core::Clamp16(((core::Clamp16(mix_dr[idx]) * mr_cur) >> kFractionBits) +
                          Mul15(rev_out_r[idx], params.reg_rev_r));
        WriteCapture(0U, cd_pcm[idx * 2U]);
        WriteCapture(1U, cd_pcm[(idx * 2U) + 1U]);
        WriteCapture(2U, cap_v1[idx]);
        WriteCapture(kCaptureSlotV3, cap_v3[idx]);
        m_capture_pos = static_cast<std::uint16_t>((m_capture_pos + 2U) & kCaptureMask);
    }
}

void SPU::MixBlockOutput(std::int16_t* out, int block, const std::int32_t* dry_l,
                         const std::int32_t* dry_r, const std::int32_t* rev_l,
                         const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                         const std::int16_t* cap_v1, const std::int16_t* cap_v3)
{
    const MixBlockParams params = BuildMixBlockParams();
    const ReverbBlockParams rp =
        params.reverb_active ? BuildReverbBlockParams() : ReverbBlockParams{};
    if (params.reverb_active && rp.base >= kCaptureAreaEnd)
    {
        MixBlockWithReverb(out, block, params, rp, dry_l, dry_r, rev_l, rev_r, cd_pcm, cap_v1,
                           cap_v3);
    }
    else
    {
        const std::int32_t mute_mask = params.unmuted ? -1 : 0;
        for (int i = 0; i < block; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            MixOneFrame(out, idx, params, rp, dry_l[idx] & mute_mask, dry_r[idx] & mute_mask,
                        rev_l[idx] & mute_mask, rev_r[idx] & mute_mask, cd_pcm[idx * 2U],
                        cd_pcm[(idx * 2U) + 1U], cap_v1[idx], cap_v3[idx]);
        }
    }
    const std::uint16_t half = (m_capture_pos & kCaptureHalfBit) != 0U ? kStatCaptureHalf : 0U;
    SetRegRaw(kRegSPUStat,
              static_cast<std::uint16_t>((m_regs[kRegSPUStat] & ~kStatCaptureHalf) | half));
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
}

void SPU::FillNoiseBuffer(int block, std::uint32_t noise_mask, std::int16_t* noise_buf)
{
    if ((noise_mask & m_active_mask) == 0U)
    {
        AdvanceNoiseSilent(block);
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        noise_buf[i] = StepNoise();
    }
}

template <typename SampleT, typename Ctx>
void SPU::RenderActiveVoicesImpl(int block, SampleT* dry_l, SampleT* dry_r, SampleT* rev_l,
                                 SampleT* rev_r, VoiceCaptureBufs cap)
{
    std::array<std::int16_t, kBlockMaxFrames> prev_voice{};
    std::array<std::int16_t, kBlockMaxFrames> noise_buf{};
    const auto mask32 = [&](std::size_t lo, std::size_t hi)
    {
        return static_cast<std::uint32_t>(m_regs[lo]) |
               (static_cast<std::uint32_t>(m_regs[hi]) << kHalfwordBits);
    };
    const std::uint32_t pmon_mask = mask32(kRegPmonLo, kRegPmonHi);
    const std::uint32_t noise_mask = mask32(kRegNonLo, kRegNonHi);
    const std::uint32_t rev_mask = mask32(kRegEonLo, kRegEonHi);
    FillNoiseBuffer(block, noise_mask, noise_buf.data());
    std::uint32_t active = m_active_mask;
    std::size_t last_recorded = kSPUNumVoices;
    while (active != 0U)
    {
        const auto voice = static_cast<std::size_t>(std::countr_zero(active));
        active &= (active - 1U);
        const bool use_pmon = (voice > 0U) && ((pmon_mask & (1U << voice)) != 0U);
        if (use_pmon && last_recorded != voice - 1U)
        {
            prev_voice.fill(0);
        }
        const bool record_prev =
            (voice + 1U < kSPUNumVoices) && ((pmon_mask & (1U << (voice + 1U))) != 0U);
        const Ctx ctx{
            .use_noise = (noise_mask & (1U << voice)) != 0U,
            .use_pmon = use_pmon,
            .record_prev = record_prev,
            .reverb_send = (rev_mask & (1U << voice)) != 0U,
            .noise_buf = noise_buf.data(),
            .prev_voice_buf = prev_voice.data(),
            .dry_l = dry_l,
            .dry_r = dry_r,
            .rev_l = rev_l,
            .rev_r = rev_r,
            .cap_v1 = cap.v1,
            .cap_v3 = cap.v3,
        };
        if constexpr (std::is_same_v<Ctx, VoiceBlockCtx>)
        {
            RenderVoiceBlock(voice, block, ctx);
        }
        else
        {
            RenderVoiceBlockFloat(voice, block, ctx);
        }
        last_recorded = record_prev ? voice : last_recorded;
    }
}

void SPU::RenderActiveVoices(int block, std::int32_t* dry_l, std::int32_t* dry_r,
                             std::int32_t* rev_l, std::int32_t* rev_r, std::int16_t* cap_v1,
                             std::int16_t* cap_v3)
{
    RenderActiveVoicesImpl<std::int32_t, VoiceBlockCtx>(block, dry_l, dry_r, rev_l, rev_r,
                                                        {.v1 = cap_v1, .v3 = cap_v3});
}

void SPU::RenderBlock(std::int16_t* out, int block, SPUCdPullFn cd_pull)
{
    const auto block_u = static_cast<std::size_t>(block);
    std::array<std::int32_t, kBlockMaxFrames> dry_l;
    std::array<std::int32_t, kBlockMaxFrames> dry_r;
    std::array<std::int32_t, kBlockMaxFrames> rev_l;
    std::array<std::int32_t, kBlockMaxFrames> rev_r;
    std::array<std::int16_t, kBlockMaxFrames> cap_v1;
    std::array<std::int16_t, kBlockMaxFrames> cap_v3;
    std::array<std::int16_t, kBlockMaxFrames * 2U> cd_pcm;

    core::memory::MemorySet(dry_l.data(), 0, block_u * sizeof(std::int32_t));
    core::memory::MemorySet(dry_r.data(), 0, block_u * sizeof(std::int32_t));
    core::memory::MemorySet(rev_l.data(), 0, block_u * sizeof(std::int32_t));
    core::memory::MemorySet(rev_r.data(), 0, block_u * sizeof(std::int32_t));
    core::memory::MemorySet(cap_v1.data(), 0, block_u * sizeof(std::int16_t));
    core::memory::MemorySet(cap_v3.data(), 0, block_u * sizeof(std::int16_t));

    const std::size_t cd_got = (cd_pull != nullptr) ? cd_pull(cd_pcm.data(), block_u) : 0U;
    if (cd_got < block_u)
    {
        core::memory::MemorySet(&cd_pcm[cd_got * 2U], 0,
                                (block_u - cd_got) * 2U * sizeof(std::int16_t));
    }
    RenderActiveVoices(block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(), cap_v1.data(),
                       cap_v3.data());
    MixBlockOutput(out, block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(),
                   cd_pcm.data(), cap_v1.data(), cap_v3.data());
}

void SPU::RenderActiveVoicesFloat(int block, float* dry_l, float* dry_r, float* rev_l, float* rev_r,
                                  std::int16_t* cap_v1, std::int16_t* cap_v3)
{
    RenderActiveVoicesImpl<float, VoiceBlockCtxFloat>(block, dry_l, dry_r, rev_l, rev_r,
                                                      {.v1 = cap_v1, .v3 = cap_v3});
}

namespace
{
[[nodiscard]] inline float CdGainFloat(bool enable, std::uint16_t reg,
                                       std::int32_t music_gain_q8) noexcept
{
    if (!enable)
    {
        return 0.0F;
    }
    const float bus =
        (music_gain_q8 == kMixGainUnityQ8) ? 1.0F : (static_cast<float>(music_gain_q8) * kInvQ8F);
    return static_cast<float>(static_cast<std::int16_t>(reg)) * kInvInt16F * kInvInt16F * bus;
}

inline void PrepareMixFloatInputs(int block, float mute_scale, bool cd_enable, bool cd_reverb,
                                  float cd_gain_l, float cd_gain_r, const float* dry_l,
                                  const float* dry_r, const float* rev_l, const float* rev_r,
                                  const std::int16_t* cd_pcm, float* mix_dl, float* mix_dr,
                                  float* rev_in_fl, float* rev_in_fr) noexcept
{
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        float dl = dry_l[idx] * mute_scale;
        float dr = dry_r[idx] * mute_scale;
        float rl = rev_l[idx] * mute_scale;
        float rr = rev_r[idx] * mute_scale;
        if (cd_enable)
        {
            const float cm_l = static_cast<float>(cd_pcm[idx * 2U]) * cd_gain_l;
            const float cm_r = static_cast<float>(cd_pcm[(idx * 2U) + 1U]) * cd_gain_r;
            dl += cm_l;
            dr += cm_r;
            rl += cd_reverb ? cm_l : 0.0F;
            rr += cd_reverb ? cm_r : 0.0F;
        }
        mix_dl[idx] = dl;
        mix_dr[idx] = dr;
        rev_in_fl[idx] = rl;
        rev_in_fr[idx] = rr;
    }
}
} // namespace

void SPU::MixBlockRunReverbFloat(int block, bool reverb_active, const ReverbBlockParams& rp,
                                 const float* rev_in_fl, const float* rev_in_fr, float* rev_out_fl,
                                 float* rev_out_fr)
{
    if (!reverb_active)
    {
        m_ticks += static_cast<std::uint32_t>(block);
        return;
    }
    if (m_reverb_quality == ReverbQuality::StudioHd)
    {
        ReverbProcessStudioHdFloat(rev_in_fl, rev_in_fr, rev_out_fl, rev_out_fr, block, rp);
        return;
    }
    std::array<std::int16_t, kBlockMaxFrames> rev_in_l{};
    std::array<std::int16_t, kBlockMaxFrames> rev_in_r{};
    std::array<std::int32_t, kBlockMaxFrames> rev_out_l{};
    std::array<std::int32_t, kBlockMaxFrames> rev_out_r{};
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        rev_in_l[idx] = FloatToS16(rev_in_fl[idx] * kInt16ScaleF);
        rev_in_r[idx] = FloatToS16(rev_in_fr[idx] * kInt16ScaleF);
    }
    ReverbProcessHardware(rev_in_l.data(), rev_in_r.data(), rev_out_l.data(), rev_out_r.data(),
                          block, rp);
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        rev_out_fl[idx] = static_cast<float>(rev_out_l[idx]) * kInvInt16F;
        rev_out_fr[idx] = static_cast<float>(rev_out_r[idx]) * kInvInt16F;
    }
}

void SPU::MixBlockOutputFloat(float* out, int block, const float* dry_l, const float* dry_r,
                              const float* rev_l, const float* rev_r, const std::int16_t* cd_pcm,
                              const std::int16_t* cap_v1, const std::int16_t* cap_v3)
{
    const MixBlockParams params = BuildMixBlockParams();
    const ReverbBlockParams rp =
        params.reverb_active ? BuildReverbBlockParams() : ReverbBlockParams{};
    const float rev_vol_l =
        static_cast<float>(static_cast<std::int16_t>(params.reg_rev_l)) * kInvInt16F;
    const float rev_vol_r =
        static_cast<float>(static_cast<std::int16_t>(params.reg_rev_r)) * kInvInt16F;

    std::array<float, kBlockMaxFrames> mix_dl{};
    std::array<float, kBlockMaxFrames> mix_dr{};
    std::array<float, kBlockMaxFrames> rev_in_fl{};
    std::array<float, kBlockMaxFrames> rev_in_fr{};
    std::array<float, kBlockMaxFrames> rev_out_fl{};
    std::array<float, kBlockMaxFrames> rev_out_fr{};

    PrepareMixFloatInputs(block, params.unmuted ? 1.0F : 0.0F, params.cd_enable, params.cd_reverb,
                          CdGainFloat(params.cd_enable, params.reg_cd_l, params.music_gain_q8),
                          CdGainFloat(params.cd_enable, params.reg_cd_r, params.music_gain_q8),
                          dry_l, dry_r, rev_l, rev_r, cd_pcm, mix_dl.data(), mix_dr.data(),
                          rev_in_fl.data(), rev_in_fr.data());
    MixBlockRunReverbFloat(block, params.reverb_active, rp, rev_in_fl.data(), rev_in_fr.data(),
                           rev_out_fl.data(), rev_out_fr.data());

    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const float ml_f =
            static_cast<float>(StepSweepAndCurrent(m_main_vol_l, params.reg_main_l, params.fixed_ml,
                                                   params.fixed_ml_val)) *
            kInvInt16F;
        const float mr_f =
            static_cast<float>(StepSweepAndCurrent(m_main_vol_r, params.reg_main_r, params.fixed_mr,
                                                   params.fixed_mr_val)) *
            kInvInt16F;
        out[idx * 2U] = (mix_dl[idx] * ml_f) + (rev_out_fl[idx] * rev_vol_l);
        out[(idx * 2U) + 1U] = (mix_dr[idx] * mr_f) + (rev_out_fr[idx] * rev_vol_r);
        WriteCapture(0U, cd_pcm[idx * 2U]);
        WriteCapture(1U, cd_pcm[(idx * 2U) + 1U]);
        WriteCapture(2U, cap_v1[idx]);
        WriteCapture(kCaptureSlotV3, cap_v3[idx]);
        m_capture_pos = static_cast<std::uint16_t>((m_capture_pos + 2U) & kCaptureMask);
    }

    ApplyMasteringFloat(out, block);
    const std::uint16_t half = (m_capture_pos & kCaptureHalfBit) != 0U ? kStatCaptureHalf : 0U;
    SetRegRaw(kRegSPUStat,
              static_cast<std::uint16_t>((m_regs[kRegSPUStat] & ~kStatCaptureHalf) | half));
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
}

void SPU::RenderBlockFloat(float* out, int block, SPUCdPullFn cd_pull)
{
    const auto block_u = static_cast<std::size_t>(block);
    std::array<float, kBlockMaxFrames> dry_l{};
    std::array<float, kBlockMaxFrames> dry_r{};
    std::array<float, kBlockMaxFrames> rev_l{};
    std::array<float, kBlockMaxFrames> rev_r{};
    std::array<std::int16_t, kBlockMaxFrames> cap_v1{};
    std::array<std::int16_t, kBlockMaxFrames> cap_v3{};
    std::array<std::int16_t, kBlockMaxFrames * 2U> cd_pcm{};

    const std::size_t cd_got = (cd_pull != nullptr) ? cd_pull(cd_pcm.data(), block_u) : 0U;
    if (cd_got < block_u)
    {
        core::memory::MemorySet(&cd_pcm[cd_got * 2U], 0,
                                (block_u - cd_got) * 2U * sizeof(std::int16_t));
    }
    RenderActiveVoicesFloat(block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(),
                            cap_v1.data(), cap_v3.data());
    MixBlockOutputFloat(out, block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(),
                        cd_pcm.data(), cap_v1.data(), cap_v3.data());
}

void SPU::PullSamples(std::int16_t* out, int frames, SPUCdPullFn cd_pull)
{
    if (frames <= 0)
    {
        return;
    }
    if (!m_initialized)
    {
        core::memory::MemorySet(out, 0,
                                static_cast<std::size_t>(frames) * 2U * sizeof(std::int16_t));
        return;
    }
    if (m_mix_quality == MixQuality::StudioFloat32)
    {
        std::array<float, kBlockMaxFrames * 2U> scratch{};
        int done = 0;
        while (done < frames)
        {
            const int block = std::min(frames - done, static_cast<int>(kBlockMaxFrames));
            RenderBlockFloat(scratch.data(), block, cd_pull);
            const auto base = static_cast<std::size_t>(done) * 2U;
            const auto count = static_cast<std::size_t>(block) * 2U;
            for (std::size_t i = 0U; i < count; ++i)
            {
                out[base + i] = FloatToS16(scratch[i] * kInt16ScaleF);
            }
            done += block;
        }
        return;
    }
    int done = 0;
    while (done < frames)
    {
        const int block = std::min(frames - done, static_cast<int>(kBlockMaxFrames));
        RenderBlock(out + (static_cast<std::size_t>(done) * 2U), block, cd_pull);
        done += block;
    }
}

void SPU::PullSamplesFloat(float* out, int frames, SPUCdPullFn cd_pull)
{
    if (frames <= 0)
    {
        return;
    }
    if (!m_initialized)
    {
        std::fill_n(out, static_cast<std::size_t>(frames) * 2U, 0.0F);
        return;
    }
    if (m_mix_quality == MixQuality::StudioFloat32)
    {
        int done = 0;
        while (done < frames)
        {
            const int block = std::min(frames - done, static_cast<int>(kBlockMaxFrames));
            RenderBlockFloat(out + (static_cast<std::size_t>(done) * 2U), block, cd_pull);
            done += block;
        }
        return;
    }
    std::array<std::int16_t, kBlockMaxFrames * 2U> scratch{};
    int done = 0;
    while (done < frames)
    {
        const int block = std::min(frames - done, static_cast<int>(kBlockMaxFrames));
        RenderBlock(scratch.data(), block, cd_pull);
        const auto base = static_cast<std::size_t>(done) * 2U;
        const auto count = static_cast<std::size_t>(block) * 2U;
        for (std::size_t i = 0U; i < count; ++i)
        {
            out[base + i] = static_cast<float>(scratch[i]) * kInvInt16F;
        }
        done += block;
    }
}

std::uint32_t SPU::ActiveVoiceCount() const
{
    return m_initialized ? static_cast<std::uint32_t>(std::popcount(m_active_mask)) : 0U;
}

std::size_t SPU::SnapshotSize()
{
    return sizeof(SPUSnapshotPod);
}

namespace
{
void CaptureReverbSnapshot(const SPUReverbState& src, SPUReverbSnapshot& dst) noexcept
{
    dst.cursor = src.cursor;
    dst.output_ticks = src.output_ticks;
    for (std::size_t idx = 0U; idx < kReverbInSize; ++idx)
    {
        dst.input_ring[idx][0] = src.input_half[0][idx & 1U][idx >> 1U];
        dst.input_ring[idx][1] = src.input_half[1][idx & 1U][idx >> 1U];
    }
    for (std::size_t c = 0U; c < 2U; ++c)
    {
        for (std::size_t idx = 0U; idx < kReverbOutSize; ++idx)
        {
            dst.output_ring[c][idx] = src.output_ring[c][idx];
        }
    }
}

void RestoreReverbSnapshot(const SPUReverbSnapshot& src, SPUReverbState& dst,
                           std::uint32_t base) noexcept
{
    dst.cursor = src.cursor;
    dst.output_ticks = src.output_ticks;
    for (std::size_t idx = 0U; idx < kReverbInSize; ++idx)
    {
        const auto s0 = static_cast<std::int16_t>(src.input_ring[idx][0]);
        const auto s1 = static_cast<std::int16_t>(src.input_ring[idx][1]);
        const std::size_t p = idx & 1U;
        const std::size_t h = idx >> 1U;
        dst.input_half[0][p][h] = s0;
        dst.input_half[0][p][h + kReverbHalfSize] = s0;
        dst.input_half[1][p][h] = s1;
        dst.input_half[1][p][h + kReverbHalfSize] = s1;
    }
    for (std::size_t c = 0U; c < 2U; ++c)
    {
        for (std::size_t idx = 0U; idx < kReverbOutSize; ++idx)
        {
            const std::int16_t val = src.output_ring[c][idx];
            dst.output_ring[c][idx] = val;
            dst.output_ring[c][idx + kReverbOutSize] = val;
        }
    }
    if (dst.cursor < base || dst.cursor >= kSPURamSize)
    {
        dst.cursor = base;
    }
    dst.cursor &= ~1U;
}
}

void DecodeAdpcmBlock(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                      std::array<std::int16_t, kAdpcmBlockSamples>& out) noexcept
{
    DecodeAdpcmBlockDirect(block, prev1, prev2, out.data());
}

bool SPU::CaptureSnapshot(void* dst, std::size_t size) const
{
    if (!m_initialized || dst == nullptr || size != sizeof(SPUSnapshotPod))
    {
        return false;
    }
    static_assert(std::is_standard_layout_v<SPUSnapshotPod>);
    auto* const out = static_cast<std::uint8_t*>(dst);
    core::memory::MemorySet(out, 0, offsetof(SPUSnapshotPod, ram));
    std::array<SPUVoice, kSPUNumVoices> voices = m_voices;
    for (std::size_t v = 0U; v < kSPUNumVoices; ++v)
    {
        const auto& w = m_voice_window[v];
        core::memory::MemoryCopy(voices[v].samples.data(), w.data() + kVoiceWindowPrefix,
                                 kAdpcmBlockSamples * sizeof(std::int16_t));
        if (voices[v].pushed > 0U && voices[v].pushed <= kAdpcmBlockSamples)
        {
            const std::size_t idx =
                kVoiceWindowGaussOffset + static_cast<std::size_t>(voices[v].pushed) - 1U;
            voices[v].history[0] = w[idx];
            voices[v].history[1] = w[idx + 1U];
            voices[v].history[2] = w[idx + 2U];
            voices[v].history[kGaussLastTap] = w[idx + kGaussLastTap];
        }
    }
    SPUReverbSnapshot reverb{};
    CaptureReverbSnapshot(m_reverb, reverb);
    const auto put = [out](std::size_t off, const auto& val) noexcept
    { core::memory::MemoryCopy(out + off, &val, sizeof(val)); };
    put(offsetof(SPUSnapshotPod, voices), voices);
    put(offsetof(SPUSnapshotPod, main_vol_l), m_main_vol_l);
    put(offsetof(SPUSnapshotPod, main_vol_r), m_main_vol_r);
    put(offsetof(SPUSnapshotPod, active_mask), m_active_mask);
    put(offsetof(SPUSnapshotPod, music_voice_mask), m_music_voice_mask);
    put(offsetof(SPUSnapshotPod, next_keyon_music_mask), m_next_keyon_music_mask);
    put(offsetof(SPUSnapshotPod, transfer_addr), m_transfer_addr);
    put(offsetof(SPUSnapshotPod, ticks), m_ticks);
    put(offsetof(SPUSnapshotPod, noise_timer), m_noise_timer);
    put(offsetof(SPUSnapshotPod, reverb), reverb);
    put(offsetof(SPUSnapshotPod, capture_pos), m_capture_pos);
    put(offsetof(SPUSnapshotPod, noise_level), m_noise_level);
    put(offsetof(SPUSnapshotPod, regs), m_regs);
    put(offsetof(SPUSnapshotPod, ram), m_ram);
    return true;
}

bool SPU::RestoreSnapshot(const void* src, std::size_t size)
{
    if (src == nullptr || size != sizeof(SPUSnapshotPod))
    {
        return false;
    }
    static_assert(std::is_standard_layout_v<SPUSnapshotPod>);
    const auto* const in = static_cast<const std::uint8_t*>(src);
    if (!m_initialized)
    {
        Init();
    }
    const auto get = [in](std::size_t off, auto& val) noexcept
    { core::memory::MemoryCopy(&val, in + off, sizeof(val)); };
    SPUReverbSnapshot reverb{};
    std::array<std::uint32_t, kSnapshotVoiceMaskCount> voice_masks{};
    std::uint32_t transfer_addr = 0U;
    std::uint16_t capture_pos = 0U;
    get(offsetof(SPUSnapshotPod, voices), m_voices);
    get(offsetof(SPUSnapshotPod, main_vol_l), m_main_vol_l);
    get(offsetof(SPUSnapshotPod, main_vol_r), m_main_vol_r);
    get(offsetof(SPUSnapshotPod, active_mask), voice_masks[0]);
    get(offsetof(SPUSnapshotPod, music_voice_mask), voice_masks[1]);
    get(offsetof(SPUSnapshotPod, next_keyon_music_mask), voice_masks[2]);
    get(offsetof(SPUSnapshotPod, transfer_addr), transfer_addr);
    get(offsetof(SPUSnapshotPod, ticks), m_ticks);
    get(offsetof(SPUSnapshotPod, noise_timer), m_noise_timer);
    get(offsetof(SPUSnapshotPod, reverb), reverb);
    get(offsetof(SPUSnapshotPod, capture_pos), capture_pos);
    get(offsetof(SPUSnapshotPod, noise_level), m_noise_level);
    get(offsetof(SPUSnapshotPod, regs), m_regs);
    get(offsetof(SPUSnapshotPod, ram), m_ram);
    const std::uint32_t voice_mask = (1U << kSPUNumVoices) - 1U;
    m_active_mask = voice_masks[0] & voice_mask;
    m_music_voice_mask = voice_masks[1] & voice_mask;
    m_next_keyon_music_mask = voice_masks[2] & voice_mask;
    m_transfer_addr = transfer_addr & kRamMask;
    m_capture_pos = static_cast<std::uint16_t>(capture_pos & kCaptureMask);
    for (std::size_t v = 0U; v < kSPUNumVoices; ++v)
    {
        RebuildVoiceWindow(v);
    }
    ThreadBlockCache().Clear();
    RestoreReverbSnapshot(reverb, m_reverb, ReverbBase());
    ResetReverbCaches(static_cast<std::uint32_t>(kSPURamSize), 0U, false, false);
    SyncExternalRegs();
    return true;
}

SPU& GlobalSPU()
{
    return ActiveConsole()->spu;
}

ReverbSimdKernel ActiveReverbSimdKernel() noexcept
{
    static std::atomic<std::uint32_t> s_gen{0U};
    static std::atomic<ReverbSimdKernel> s_active{ReverbSimdKernel::Scalar};
    const std::uint32_t gen = core::CPUFeaturesGeneration();
    if (gen != s_gen.load(std::memory_order_acquire)) [[unlikely]]
    {
        s_active.store(SelectReverbSimdKernel(), std::memory_order_release);
        s_gen.store(gen, std::memory_order_release);
    }
    return s_active.load(std::memory_order_acquire);
}

bool IsReverbSimdKernelSupported(ReverbSimdKernel kernel) noexcept
{
    const core::CPUFeatureSet& cpu = core::CPUFeatures();
    switch (kernel)
    {
    case ReverbSimdKernel::Auto:
    case ReverbSimdKernel::Scalar:
        return true;
    case ReverbSimdKernel::Sse2:
        return kHasX86Simd && cpu.sse2;
    case ReverbSimdKernel::Avx2:
        return kHasX86Simd && cpu.avx2;
    case ReverbSimdKernel::Neon:
        return kHasArmSimd && cpu.neon;
    }
    (void)cpu;
    return false;
}

std::int32_t ReverbFirDot20ForTest(const std::int16_t* samples, ReverbSimdKernel kernel) noexcept
{
    if (kernel == ReverbSimdKernel::Auto)
    {
        return ReverbFirDot20(samples);
    }
    if (!IsReverbSimdKernelSupported(kernel))
    {
        return ReverbFirDot20Scalar(samples);
    }
    return GetReverbFirKernel(kernel)(samples);
}

float Sinc8DotForTest(const std::int16_t* samples, const float* weights,
                      ReverbSimdKernel kernel) noexcept
{
    const ReverbSimdKernel resolved =
        (kernel == ReverbSimdKernel::Auto) ? ActiveReverbSimdKernel() : kernel;
    if (!IsReverbSimdKernelSupported(resolved))
    {
        return Sinc8DotScalar(samples, weights);
    }
    return GetSinc8DotKernel(resolved)(samples, weights);
}

float CubicHermiteDotForTest(const std::int16_t* samples, float frac,
                             ReverbSimdKernel kernel) noexcept
{
    const ReverbSimdKernel resolved =
        (kernel == ReverbSimdKernel::Auto) ? ActiveReverbSimdKernel() : kernel;
    if (!IsReverbSimdKernelSupported(resolved))
    {
        return CubicHermiteDotScalar(samples, frac);
    }
    return GetCubicHermiteDotKernel(resolved)(samples, frac);
}

void ApplyStereoWidthFloatForTest(float* interleaved_stereo, std::size_t frames, float width,
                                  ReverbSimdKernel kernel) noexcept
{
    const ReverbSimdKernel resolved =
        (kernel == ReverbSimdKernel::Auto) ? ActiveReverbSimdKernel() : kernel;
    if (!IsReverbSimdKernelSupported(resolved))
    {
        ApplyStereoWidthScalar(interleaved_stereo, frames, width);
        return;
    }
    GetStereoWidthKernel(resolved)(interleaved_stereo, frames, width);
}

void ApplySoftLimiterFloatForTest(float* samples, std::size_t count,
                                  ReverbSimdKernel kernel) noexcept
{
    const ReverbSimdKernel resolved =
        (kernel == ReverbSimdKernel::Auto) ? ActiveReverbSimdKernel() : kernel;
    if (!IsReverbSimdKernelSupported(resolved))
    {
        ApplySoftLimiterScalar(samples, count);
        return;
    }
    GetSoftLimiterKernel(resolved)(samples, count);
}

void ApplyDcBlockerFloatForTest(float* interleaved_stereo, std::size_t frames,
                                std::array<float, 2>& x_prev, std::array<float, 2>& y_prev) noexcept
{
    ApplyDcBlockerScalar(interleaved_stereo, frames, x_prev, y_prev);
}

void SetGlobalSPUWriteObserver(SPUWriteObserver observer, void* user)
{
    s_write_observer = observer;
    s_write_observer_user = user;
}

void SetSPUWorkerDrainFn(SPUDrainFn fn) noexcept
{
    s_spu_drain_fn.store(fn, std::memory_order_release);
}

void DrainSPUWorker() noexcept
{
    if (const SPUDrainFn fn = s_spu_drain_fn.load(std::memory_order_acquire); fn != nullptr)
    {
        fn();
    }
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_SpuBindExternalRegs(unsigned short* regs)
    {
        psx::DrainSPUWorker();
        psx::GlobalSPU().BindExternalRegs(regs);
    }

    void PsxBackend_SpuWrite(unsigned int reg_offset, unsigned short value)
    {
        psx::DrainSPUWorker();
        if (psx::s_write_observer != nullptr)
        {
            psx::s_write_observer(reg_offset, value, psx::s_write_observer_user);
        }
        psx::GlobalSPU().WriteReg(reg_offset, value);
    }

    unsigned short PsxBackend_SpuRead(unsigned int reg_offset)
    {
        psx::DrainSPUWorker();
        return psx::GlobalSPU().ReadReg(reg_offset);
    }

    void PsxBackend_SpuMemRead(unsigned int offset, void* dst, unsigned int size)
    {
        psx::DrainSPUWorker();
        psx::GlobalSPU().MemRead(offset, dst, size);
    }

    void PsxBackend_SpuMemWrite(unsigned int offset, const void* src, unsigned int size)
    {
        psx::DrainSPUWorker();
        psx::GlobalSPU().MemWrite(offset, src, size);
    }

    void PsxBackend_SpuDmaWrite(unsigned int offset, const void* src, unsigned int size)
    {
        psx::DrainSPUWorker();
        if (size <= psx::kSectorSize && size % psx::kDmaBlockBytes != 0U)
        {
            // EMI fills each nonzero AreaWork ring slot with a whole sector, including padding.
            constexpr auto kAreaWork =
                psx::kArenaTable[static_cast<std::size_t>(psx::ArenaID::AreaWork)];
            auto& arenas = *psx::ActiveArenas();
            const auto address = arenas.GuestAddress(src);
            const auto slot_offset = address - kAreaWork.ps1_base;
            if (address > kAreaWork.ps1_base && slot_offset % psx::kSectorSize == 0U)
            {
                const auto ref = arenas.Reference(kAreaWork.id, address, psx::kSectorSize);
                const auto sector = arenas.Borrow(ref);
                if (!sector.Bytes().empty())
                {
                    psx::GlobalSPU().MemWrite(offset, sector.Bytes().data(),
                                              core::AlignUp(size, psx::kDmaBlockBytes));
                    return;
                }
            }
        }
        psx::GlobalSPU().MemWrite(offset, src, size);
    }

    void Psx_SpuSetMusicVoiceMask(std::uint32_t mask)
    {
        psx::DrainSPUWorker();
        psx::GlobalSPU().SetMusicVoiceMask(mask);
    }

    void Psx_SpuMarkNextKeyOnMusic(int voice)
    {
        psx::DrainSPUWorker();
        if (voice >= 0)
        {
            psx::GlobalSPU().MarkNextKeyOnMusic(static_cast<std::size_t>(voice));
        }
    }
}
// NOLINTEND(readability-identifier-naming)
