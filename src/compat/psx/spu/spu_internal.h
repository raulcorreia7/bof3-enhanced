#pragma once

#include "compat/psx/spu/audio.h"
#include "compat/psx/spu/spu.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/memory.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <span>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  #define REVERB_ARCH_X86 1
  #if defined(__GNUC__) || defined(__clang__)
    #define REVERB_TARGET_SSE2 __attribute__((target("sse2")))
    #define REVERB_TARGET_AVX2 __attribute__((target("avx2")))
  #else
    #define REVERB_TARGET_SSE2
    #define REVERB_TARGET_AVX2
  #endif
#elif defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
  #define REVERB_ARCH_ARM 1
  #define REVERB_TARGET_SSE2
  #define REVERB_TARGET_AVX2
#else
  #define REVERB_TARGET_SSE2
  #define REVERB_TARGET_AVX2
#endif

namespace psx
{

namespace detail
{
inline constexpr std::uint32_t kRamMask = static_cast<std::uint32_t>(kSPURamSize - 1U);
inline constexpr std::size_t kVoiceWindowPrefix = 7U;
inline constexpr std::size_t kVoiceWindowGaussOffset = kVoiceWindowPrefix - 3U;
inline constexpr std::size_t kGaussHistoryPushedMax = 3U;
inline constexpr std::size_t kSincTaps = 8U;
inline constexpr std::size_t kSincPhases = 256U;
inline constexpr std::size_t kSincTableEntries = kSincPhases + 1U;
inline constexpr std::size_t kCubicTaps = 4U;
inline constexpr std::size_t kCacheLineAlign = 64U;
[[maybe_unused]] inline constexpr std::size_t kSseFloatLanes = 4U;
[[maybe_unused]] inline constexpr std::size_t kAvxFloatLanes = 8U;
inline constexpr float kInvPitchFrac = 1.0F / 4096.0F;
inline constexpr float kInvInt16F = 1.0F / 32768.0F;
inline constexpr float kInt16ScaleF = 32768.0F;
inline constexpr float kInvQ8F = 1.0F / 256.0F;
inline constexpr float kHalfF = 0.5F;
inline constexpr float kCubicTwoF = 2.0F;
inline constexpr float kCubicThreeF = 3.0F;
inline constexpr float kCubicFourF = 4.0F;
inline constexpr float kCubicFiveF = 5.0F;
inline constexpr float kStereoWidthMin = 0.0F;
inline constexpr float kStereoWidthMax = 1.5F;
inline constexpr float kDcBlockCutoffHz = 12.0F;
inline constexpr float kLimiterThreshold = 0.84139514F;
inline constexpr float kLimiterHeadroom = 1.0F - kLimiterThreshold;
inline constexpr std::uint32_t kBlockCounterLimit = static_cast<std::uint32_t>(kAdpcmBlockSamples)
                                                    << 12U;
inline constexpr std::size_t kAdpcmDataBytes = 14U;
inline constexpr std::size_t kGaussEntries = 256U;
inline constexpr std::size_t kGaussRawSize = 512U;
inline constexpr std::size_t kGaussTaps = 4U;
inline constexpr std::size_t kGaussLastTap = 3U;
inline constexpr std::size_t kVoiceCapture3 = 3U;
inline constexpr std::uint32_t kCaptureSlotV3 = 3U;
inline constexpr std::uint32_t kU16Mask = 0xFFFFU;
inline constexpr std::size_t kLoVoiceCount = 16U;
inline constexpr std::size_t kHiVoiceCount = 8U;
inline constexpr unsigned kHalfwordBits = 16U;
inline constexpr std::size_t kBlockMaxFrames = 256U;
inline constexpr std::size_t kVoiceRegStride = 8U;
inline constexpr std::size_t kVoiceRegBytes = 16U;
inline constexpr std::size_t kVoiceTableEnd = kSPUNumVoices * kVoiceRegBytes;

inline constexpr std::uint32_t kAddrShift = 3U;
inline constexpr std::uint32_t kPitchShift = 12U;
inline constexpr std::uint32_t kPitchMax = 0x4000U;
inline constexpr std::uint32_t kGaussIndexShift = 4U;
inline constexpr std::uint32_t kGaussIndexMask = 0xFFU;
inline constexpr std::uint32_t kFractionBits = 15U;
inline constexpr std::int32_t kLevelMax = 0x7FFF;
inline constexpr std::int32_t kExpAttackKnee = 0x6000;
inline constexpr std::int32_t kSustainLevelUnit = 0x800;
inline constexpr std::int32_t kRatePivot = 11;
inline constexpr std::int32_t kMaxWaitShift = 40;
inline constexpr std::int64_t kExpSlowdown = 4;
inline constexpr std::int32_t kPmonBias = 0x8000;

inline constexpr std::uint8_t kFlagEnd = 0x01U;
inline constexpr std::uint8_t kFlagRepeat = 0x02U;
inline constexpr std::uint8_t kFlagLoopStart = 0x04U;
inline constexpr int kMaxAdpcmShift = 12;
inline constexpr int kReservedAdpcmShift = 9;
inline constexpr int kMaxAdpcmFilter = 4;
inline constexpr int kAdpcmPredictorShift = 6;
inline constexpr unsigned kAdpcmNibbleShift = 12U;
inline constexpr unsigned kNibbleBits = 4U;
inline constexpr std::uint8_t kSpuNibbleMask = 0x0FU;

// Register halfword indices (byte offset >> 1).
inline constexpr std::size_t kRegMainVolL = 0x180U >> 1U;
inline constexpr std::size_t kRegMainVolR = 0x182U >> 1U;
inline constexpr std::size_t kRegRevVolL = 0x184U >> 1U;
inline constexpr std::size_t kRegRevVolR = 0x186U >> 1U;
inline constexpr std::size_t kRegKeyOnLo = 0x188U >> 1U;
inline constexpr std::size_t kRegKeyOnHi = 0x18AU >> 1U;
inline constexpr std::size_t kRegKeyOffLo = 0x18CU >> 1U;
inline constexpr std::size_t kRegKeyOffHi = 0x18EU >> 1U;
inline constexpr std::size_t kRegPmonLo = 0x190U >> 1U;
inline constexpr std::size_t kRegPmonHi = 0x192U >> 1U;
inline constexpr std::size_t kRegNonLo = 0x194U >> 1U;
inline constexpr std::size_t kRegNonHi = 0x196U >> 1U;
inline constexpr std::size_t kRegEonLo = 0x198U >> 1U;
inline constexpr std::size_t kRegEonHi = 0x19AU >> 1U;
inline constexpr std::size_t kRegEndxLo = 0x19CU >> 1U;
inline constexpr std::size_t kRegEndxHi = 0x19EU >> 1U;
inline constexpr std::size_t kRegRevBase = 0x1A2U >> 1U;
inline constexpr std::size_t kRegTransAddr = 0x1A6U >> 1U;
inline constexpr std::size_t kRegTransFifo = 0x1A8U >> 1U;
inline constexpr std::size_t kRegSPUCnt = 0x1AAU >> 1U;
inline constexpr std::size_t kRegSPUStat = 0x1AEU >> 1U;
inline constexpr std::size_t kRegCdVolL = 0x1B0U >> 1U;
inline constexpr std::size_t kRegCdVolR = 0x1B2U >> 1U;
inline constexpr std::size_t kRegMainVolCurL = 0x1B8U >> 1U;
inline constexpr std::size_t kRegMainVolCurR = 0x1BAU >> 1U;
inline constexpr std::size_t kRegRevBaseIdx = 0x1C0U >> 1U;

// Voice register offsets within a 16-byte voice slot (in halfwords).
inline constexpr std::size_t kVoiceVolL = 0U;
inline constexpr std::size_t kVoiceVolR = 1U;
inline constexpr std::size_t kVoicePitch = 2U;
inline constexpr std::size_t kVoiceAddr = 3U;
inline constexpr std::size_t kVoiceAdsr1 = 4U;
inline constexpr std::size_t kVoiceAdsr2 = 5U;
inline constexpr std::size_t kVoiceEnvX = 6U;
inline constexpr std::size_t kVoiceLoopAddr = 7U;

// SPUCNT / SPUSTAT bit masks.
inline constexpr std::uint16_t kCntCdEnable = 1U << 0U;
inline constexpr std::uint16_t kCntCdReverb = 1U << 2U;
inline constexpr std::uint16_t kCntRevMasterEnable = 1U << 7U;
inline constexpr std::uint16_t kCntMuteSPU = 1U << 14U;
inline constexpr std::uint16_t kCntSPUEnable = 1U << 15U;
inline constexpr std::uint16_t kStatModeMask = 0x003FU;
inline constexpr std::uint16_t kStatCaptureHalf = 1U << 11U;
inline constexpr std::uint16_t kBootMainVol = 0x3FFFU;
inline constexpr std::uint16_t kBootCdVol = 0x7FFFU;
inline constexpr std::uint16_t kVolSweepBit = 0x8000U;
inline constexpr std::uint16_t kVolExpBit = 0x4000U;
inline constexpr std::uint16_t kVolDecBit = 0x2000U;
inline constexpr std::uint16_t kVolNegBit = 0x1000U;
inline constexpr std::uint16_t kVolFixedMask = 0x7FFFU;

// Reverb register indices relative to 0x1C0.
inline constexpr std::size_t kRevDApf1 = 0U;
inline constexpr std::size_t kRevDApf2 = 1U;
inline constexpr std::size_t kRevVIir = 2U;
inline constexpr std::size_t kRevVComb1 = 3U;
inline constexpr std::size_t kRevVComb2 = 4U;
inline constexpr std::size_t kRevVComb3 = 5U;
inline constexpr std::size_t kRevVComb4 = 6U;
inline constexpr std::size_t kRevVWall = 7U;
inline constexpr std::size_t kRevVApf1 = 8U;
inline constexpr std::size_t kRevVApf2 = 9U;
inline constexpr std::size_t kRevMLSame = 10U;
inline constexpr std::size_t kRevMRSame = 11U;
inline constexpr std::size_t kRevMLComb1 = 12U;
inline constexpr std::size_t kRevMRComb1 = 13U;
inline constexpr std::size_t kRevMLComb2 = 14U;
inline constexpr std::size_t kRevMRComb2 = 15U;
inline constexpr std::size_t kRevDLSame = 16U;
inline constexpr std::size_t kRevDRSame = 17U;
inline constexpr std::size_t kRevMLDiff = 18U;
inline constexpr std::size_t kRevMRDiff = 19U;
inline constexpr std::size_t kRevMLComb3 = 20U;
inline constexpr std::size_t kRevMRComb3 = 21U;
inline constexpr std::size_t kRevMLComb4 = 22U;
inline constexpr std::size_t kRevMRComb4 = 23U;
inline constexpr std::size_t kRevDLDiff = 24U;
inline constexpr std::size_t kRevDRDiff = 25U;
inline constexpr std::size_t kRevMLApf1 = 26U;
inline constexpr std::size_t kRevMRApf1 = 27U;
inline constexpr std::size_t kRevMLApf2 = 28U;
inline constexpr std::size_t kRevMRApf2 = 29U;
inline constexpr std::size_t kRevVLIn = 30U;
inline constexpr std::size_t kRevVRIn = 31U;

inline constexpr std::uint32_t kCaptureStride = 0x400U;
inline constexpr std::uint32_t kCaptureSlotCount = 4U;
inline constexpr std::uint32_t kCaptureAreaEnd = kCaptureStride * kCaptureSlotCount;
inline constexpr std::uint16_t kCaptureMask = 0x3FFU;
inline constexpr std::uint16_t kCaptureHalfBit = 0x200U;
inline constexpr std::uint32_t kReverbInSize = 64U;
inline constexpr std::uint32_t kReverbInMask = kReverbInSize - 1U;
inline constexpr std::uint32_t kReverbHalfSize = 32U;
inline constexpr std::uint32_t kReverbHalfMask = kReverbHalfSize - 1U;
inline constexpr std::uint32_t kReverbOutSize = 32U;
inline constexpr std::uint32_t kReverbOutMask = kReverbOutSize - 1U;
inline constexpr std::uint32_t kReverbDownDelay = 19U;
inline constexpr std::uint32_t kReverbUpDelay = 10U;
inline constexpr int kReverbUpTaps = 20;
inline constexpr std::uint8_t kReverbScanDelayBlocks = 8U;
inline constexpr std::size_t kReverbCombCount = 4U;
inline constexpr std::size_t kReverbComb3Idx = 3U;
inline constexpr std::uint32_t kNoiseTimerBase = 0x20000U;
inline constexpr std::int32_t kMixGainUnityQ8 = 256;
inline constexpr unsigned kMixGainShiftQ8 = 8U;
inline constexpr std::uint16_t kNoiseStepBias = 4U;
inline constexpr unsigned kNoiseStepShift = 8U;
inline constexpr unsigned kNoiseFreqShift = 10U;
inline constexpr std::uint16_t kNoiseStepMask = 3U;
inline constexpr std::uint16_t kNoiseShiftMask = 15U;

inline void WriteRamLe16(std::uint8_t* ram, std::uint32_t addr, std::int16_t value) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        core::memory::MemoryCopy(&ram[addr], &value, sizeof(value));
    }
    else
    {
        core::endian::WriteLe16(&ram[addr], static_cast<std::uint16_t>(value));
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
        return static_cast<std::int16_t>(core::endian::ReadLe16(ptr));
    }
}

inline void StoreRamLeS16Ptr(std::uint8_t* ptr, std::int32_t value) noexcept
{
    const std::int16_t clamped = core::math::Clamp16(value);
    if constexpr (std::endian::native == std::endian::little)
    {
        std::memcpy(ptr, &clamped, sizeof(clamped));
    }
    else
    {
        core::endian::WriteLe16(ptr, static_cast<std::uint16_t>(clamped));
    }
}

[[nodiscard]] inline std::int32_t Mul15Coeff(std::int32_t sample, std::int32_t coeff) noexcept
{
    const auto prod = static_cast<std::int32_t>(static_cast<std::uint32_t>(sample) *
                                                static_cast<std::uint32_t>(coeff));
    return prod >> kFractionBits;
}

[[nodiscard]] inline std::int16_t FixedVolume(std::uint16_t reg) noexcept
{
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(reg & kVolFixedMask) << 1U);
}

[[nodiscard]] inline std::int32_t Mul15(std::int32_t sample, std::uint16_t reg) noexcept
{
    const auto coeff = static_cast<std::int32_t>(static_cast<std::int16_t>(reg));
    const auto prod = static_cast<std::int32_t>(static_cast<std::uint32_t>(sample) *
                                                static_cast<std::uint32_t>(coeff));
    return prod >> kFractionBits;
}

[[nodiscard]] inline float FlushDenormalF(float value) noexcept
{
    constexpr float kDenormalThreshold = 1e-24F;
    return (value > -kDenormalThreshold && value < kDenormalThreshold) ? 0.0F : value;
}

[[nodiscard]] inline std::int32_t RegBytes(std::uint16_t reg_val) noexcept
{
    return static_cast<std::int32_t>(reg_val) << kAddrShift;
}

using ReverbFirDot20Fn = std::int32_t (*)(const std::int16_t*) noexcept;
using Sinc8DotFn = float (*)(const std::int16_t*, const float*) noexcept;
using CubicHermiteDotFn = float (*)(const std::int16_t*, float) noexcept;
using StereoWidthFn = void (*)(float*, std::size_t, float) noexcept;
using SoftLimiterFn = void (*)(float*, std::size_t) noexcept;

struct SpuSimdOps
{
    ReverbFirDot20Fn fir_dot20 = nullptr;
    Sinc8DotFn sinc8_dot = nullptr;
    CubicHermiteDotFn cubic_hermite_dot = nullptr;
    StereoWidthFn stereo_width = nullptr;
    SoftLimiterFn soft_limiter = nullptr;
};

[[nodiscard]] inline double Sinc(double x) noexcept
{
    constexpr double kSincEpsilon = 1e-9;
    if (std::fabs(x) < kSincEpsilon)
    {
        return 1.0;
    }
    const double px = std::numbers::pi * x;
    return std::sin(px) / px;
}

[[nodiscard]] inline double BesselI0(double x) noexcept
{
    constexpr int kBesselMaxTerms = 64;
    constexpr double kBesselEpsilon = 1e-16;
    const double y = (0.25 * x) * x;
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < kBesselMaxTerms; ++k)
    {
        term *= y / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < kBesselEpsilon * sum)
        {
            break;
        }
    }
    return sum;
}

[[nodiscard]] inline std::int16_t FloatToS16(float value) noexcept
{
    const float clamped = core::math::Clamp(value, -32768.0F, 32767.0F);
    return static_cast<std::int16_t>(core::math::RoundAwayFromZero(clamped));
}

[[nodiscard]] inline std::int32_t VolumeToQ8(float volume) noexcept
{
    const float clamped = core::math::Clamp(volume, 0.0F, 1.0F);
    return core::math::RoundAwayFromZero(clamped * static_cast<float>(kMixGainUnityQ8));
}

class MusicDuck
{
public:
    void Pull(SPU& spu, std::span<std::int16_t> out, SPUCdPullFn cd_pull, float music_volume,
              float impact_gain);

private:
    void AdvanceStudio(int frames, float level) noexcept;

    float m_impact_gain = 1.0F;
    float m_depth = 0.0F;
    int m_hold = 0;
    bool m_armed = true;
};

void WarmSpuVoiceTables() noexcept;
void WarmSpuReverbTables() noexcept;
[[nodiscard]] const SpuSimdOps& GetSpuSimdOps(ReverbSimdKernel kernel) noexcept;
void ApplyDcBlockerScalar(float* stereo, std::size_t frames, std::array<float, 2>& x_prev,
                          std::array<float, 2>& y_prev) noexcept;
void StepVolumeSweepSlow(VolumeSweep& sweep, std::uint16_t reg);
std::int32_t StepSweepAndCurrent(VolumeSweep& sweep, std::uint16_t reg, bool fixed,
                                 std::int16_t fixed_val);
void DecodeAdpcmBlockDirect(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                            std::int16_t* out) noexcept;
} // namespace detail

struct SPU::DecodedBlockCache
{
    static constexpr std::size_t kBlockCount = 256U;
    static constexpr std::size_t kBlockMask = kBlockCount - 1U;

    struct alignas(detail::kCacheLineAlign) DecodedBlock
    {
        std::uint64_t raw0 = 0U;
        std::uint64_t raw1 = 0U;
        std::uint32_t prev_key = 0U;
        std::int16_t out_prev1 = 0;
        std::int16_t out_prev2 = 0;
        std::array<std::int16_t, kAdpcmBlockSamples> samples{};
        bool valid = false;
    };

    void Clear() noexcept;
    void InvalidateRange(std::uint32_t offset, std::uint32_t size) noexcept;
    void Decode(std::uint32_t addr, const std::uint8_t* raw, std::int16_t& prev1,
                std::int16_t& prev2, std::int16_t* out) noexcept;

private:
    static constexpr unsigned kBlockAddrShift = 4U;
    std::array<DecodedBlock, kBlockCount> m_blocks{};
};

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
    std::uint32_t quiet_samples = 0U;

    void Reset() noexcept;
    float StepChannel(std::size_t ch, float input, float feedback, float damp,
                      ReverbSimdKernel kernel) noexcept;
};

struct SPU::ReverbBlockParams
{
    std::uint32_t base = 0U;
    std::int32_t span = 0;
    bool write_enabled = false;
    ReverbSimdKernel simd_kernel = ReverbSimdKernel::Scalar;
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
    std::array<std::array<std::int32_t, detail::kReverbCombCount>, 2> m_comb{};
    std::array<std::int32_t, 2> m_apf1{};
    std::array<std::int32_t, 2> d_apf1{};
    std::array<std::int32_t, 2> m_apf2{};
    std::array<std::int32_t, 2> d_apf2{};
};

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
    std::int32_t bus_gain = detail::kMixGainUnityQ8;
};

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

[[nodiscard]] bool IsReverbSimdKernelSupported(ReverbSimdKernel kernel) noexcept;
[[nodiscard]] std::int32_t ReverbFirDot20ForTest(const std::int16_t* samples,
                                                 ReverbSimdKernel kernel) noexcept;
[[nodiscard]] float Sinc8DotForTest(const std::int16_t* samples, const float* weights,
                                    ReverbSimdKernel kernel) noexcept;
[[nodiscard]] float CubicHermiteDotForTest(const std::int16_t* samples, float frac,
                                           ReverbSimdKernel kernel) noexcept;
void ApplyStereoWidthFloatForTest(float* interleaved_stereo, std::size_t frames, float width,
                                  ReverbSimdKernel kernel) noexcept;
void ApplySoftLimiterFloatForTest(float* samples, std::size_t count,
                                  ReverbSimdKernel kernel) noexcept;
void ApplyDcBlockerFloatForTest(float* interleaved_stereo, std::size_t frames,
                                std::array<float, 2>& x_prev,
                                std::array<float, 2>& y_prev) noexcept;

} // namespace psx
