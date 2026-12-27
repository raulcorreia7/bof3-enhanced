#include "console/bus/arena.h"
#include "console/bus/console.h"
#include "console/cdrom/disc.h"
#include "console/psyq/_backend.h"
#include "console/spu/spu_internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <utility>

namespace psx
{
using namespace detail;

namespace
{
constexpr std::uint32_t kDmaBlockBytes = 64U;
static_assert(kSectorSize % kDmaBlockBytes == 0U);
static_assert(static_cast<std::uint8_t>(VoiceInterpolation::Gaussian) == 0U);
static_assert(static_cast<std::uint8_t>(VoiceInterpolation::CubicHermite) == 1U);
static_assert(static_cast<std::uint8_t>(VoiceInterpolation::Sinc8) == 2U);
static_assert(static_cast<std::uint8_t>(MixQuality::Hardware16) == 0U);
static_assert(static_cast<std::uint8_t>(MixQuality::StudioFloat32) == 1U);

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

} // namespace

SPU::SPU() : m_block_cache(std::make_unique<DecodedBlockCache>()) {}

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
    WarmSpuVoiceTables();
    WarmSpuReverbTables();
    m_initialized = true;
}

void SPU::Reset(bool hot)
{
    if (!hot)
    {
        m_ram.fill(0U);
        m_block_cache->Clear();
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
    m_block_cache->InvalidateRange(m_transfer_addr, 2U);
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
    m_block_cache->InvalidateRange(offset, size);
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
    m_block_cache->Clear();
    RestoreReverbSnapshot(reverb, m_reverb, ReverbBase());
    ResetReverbCaches(static_cast<std::uint32_t>(kSPURamSize), 0U, false, false);
    SyncExternalRegs();
    return true;
}

SPU& GlobalSPU()
{
    return ActiveConsole()->spu;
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
