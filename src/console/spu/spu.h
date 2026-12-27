#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace psx
{

inline constexpr std::size_t kSPURamSize = 512U * 1024U;
inline constexpr std::size_t kSPUNumVoices = 24U;
inline constexpr std::uint32_t kSPUSampleRate = 44100U;
inline constexpr std::size_t kSPURegHalfwords = 0x100U;
inline constexpr std::size_t kSPURegBytes = kSPURegHalfwords * sizeof(std::uint16_t);

using SPUCdPullFn = std::size_t (*)(std::int16_t* out, std::size_t frames);
using SPUWriteObserver = void (*)(std::uint32_t reg_offset, std::uint16_t value, void* user);

enum class AdsrPhase : std::uint8_t
{
    Attack = 0,
    Decay = 1,
    Sustain = 2,
    Release = 3,
    Off = 4,
};

enum class ReverbQuality : std::uint8_t
{
    Hardware = 0,
    StudioHd = 1,
};

enum class VoiceInterpolation : std::uint8_t
{
    Gaussian = 0,
    CubicHermite = 1,
    Sinc8 = 2,
};

enum class MixQuality : std::uint8_t
{
    Hardware16 = 0,
    StudioFloat32 = 1,
};

enum class ReverbSimdKernel : std::uint8_t
{
    Auto = 0,
    Scalar = 1,
    Sse2 = 2,
    Avx2 = 3,
    Neon = 4,
};

struct VolumeSweep
{
    std::int16_t current = 0;
    std::int64_t wait = 0;
};

inline constexpr std::size_t kSPUVoiceCacheLine = 64U;
inline constexpr std::size_t kSPUVoiceWideAlign = 8U;
inline constexpr std::size_t kSPUVoiceWideTailPadding = 63U;
inline constexpr std::size_t kSPUVoiceNarrowTailPadding = 7U;
inline constexpr std::size_t kSPUVoiceTailPadding = alignof(std::int64_t) == kSPUVoiceWideAlign
                                                        ? kSPUVoiceWideTailPadding
                                                        : kSPUVoiceNarrowTailPadding;

struct alignas(kSPUVoiceCacheLine) SPUVoice
{
    std::uint32_t cur_addr = 0U;
    std::uint32_t repeat_addr = 0U;
    std::uint32_t counter = 0U;
    std::int32_t env_level = 0;
    std::int64_t env_wait = 0;
    VolumeSweep vol_l{};
    VolumeSweep vol_r{};
    std::array<std::int16_t, 28> samples{};
    std::array<std::int16_t, 4> history{};
    std::int16_t adpcm_prev1 = 0;
    std::int16_t adpcm_prev2 = 0;
    std::uint8_t block_flags = 0U;
    std::uint8_t pushed = 0U;
    AdsrPhase env_phase = AdsrPhase::Off;
    bool loop_addr_written = false;
    bool ended = false;
    std::array<std::byte, kSPUVoiceTailPadding> padding{};
};

struct SPUReverbState
{
    std::uint32_t cursor = 0U;
    std::array<std::array<std::array<std::int16_t, 64>, 2>, 2> input_half{};
    std::array<std::array<std::int16_t, 64>, 2> output_ring{};
    std::array<std::uint32_t, 2> output_ticks{};
};

class SPU
{
public:
    SPU();
    ~SPU();
    SPU(const SPU&) = delete;
    SPU& operator=(const SPU&) = delete;
    SPU(SPU&&) = delete;
    SPU& operator=(SPU&&) = delete;

    void Init();
    void Reset(bool hot);
    void BindExternalRegs(std::uint16_t* regs);

    void WriteReg(std::uint32_t reg_offset, std::uint16_t value);
    [[nodiscard]] std::uint16_t ReadReg(std::uint32_t reg_offset) const;

    void SetTransferAddr(std::uint32_t addr);
    void FifoWrite(std::uint16_t word);
    void MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const;
    void MemWrite(std::uint32_t offset, const void* src, std::uint32_t size);

    void PullSamples(std::int16_t* out, int frames, SPUCdPullFn cd_pull);
    void PullSamplesFloat(float* out, int frames, SPUCdPullFn cd_pull);

    void SetMusicVolume(float volume) noexcept;
    void SetSfxVolume(float volume) noexcept;
    void SetMusicVoiceMask(std::uint32_t mask) noexcept;
    void MarkNextKeyOnMusic(std::size_t voice) noexcept;
    void SetReverbQuality(ReverbQuality quality) noexcept;
    void SetVoiceInterpolation(VoiceInterpolation mode) noexcept;
    void SetMixQuality(MixQuality quality) noexcept;
    void SetStereoWidth(float width) noexcept;

    [[nodiscard]] ReverbQuality GetReverbQuality() const noexcept { return m_reverb_quality; }

    [[nodiscard]] VoiceInterpolation GetVoiceInterpolation() const noexcept
    {
        return m_voice_interpolation;
    }

    [[nodiscard]] MixQuality GetMixQuality() const noexcept { return m_mix_quality; }

    [[nodiscard]] float GetStereoWidth() const noexcept { return m_stereo_width; }

    [[nodiscard]] std::uint8_t* Ram()
    {
        m_reverb_zero_base = static_cast<std::uint32_t>(kSPURamSize);
        m_reverb_ram_scanned = false;
        return m_ram.data();
    }

    [[nodiscard]] const std::uint8_t* Ram() const { return m_ram.data(); }

    [[nodiscard]] std::uint32_t ActiveVoiceCount() const;

    [[nodiscard]] bool Initialized() const { return m_initialized; }

    [[nodiscard]] static std::size_t SnapshotSize();
    [[nodiscard]] bool CaptureSnapshot(void* dst, std::size_t size) const;
    [[nodiscard]] bool RestoreSnapshot(const void* src, std::size_t size);

private:
    void SetRegRaw(std::size_t index, std::uint16_t value);
    void SyncExternalRegs() const;
    void WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value);
    void WriteControlReg(std::size_t idx, std::uint16_t value);
    void ApplyVoiceMask(std::size_t base_v, std::size_t count, std::uint16_t value, bool key_on);
    void KeyOnVoice(std::size_t voice);
    void KeyOffVoice(std::size_t voice);
    void DecodeBlock(std::size_t voice);
    void NextBlock(std::size_t voice);
    void RebuildVoiceWindow(std::size_t voice) noexcept;
    void StepEnvelopeSlow(std::size_t voice);
    void AdvanceNoiseSilent(int block);
    [[nodiscard]] std::int16_t StepNoise();
    [[nodiscard]] std::uint32_t ReverbBase() const;
    void InvalidateReverbZero(std::uint32_t offset, std::uint32_t size) noexcept;
    struct DecodedBlockCache;
    struct ReverbBlockParams;
    struct StudioHdReverbState;
    [[nodiscard]] ReverbBlockParams BuildReverbBlockParams() const noexcept;
    template <bool WriteEnabled>
    [[nodiscard]] std::int16_t ReverbNetworkImpl(int ch, std::int32_t input,
                                                 const ReverbBlockParams& rp);
    [[nodiscard]] std::int16_t ReverbNetwork(int ch, std::int32_t input,
                                             const ReverbBlockParams& rp);
    [[nodiscard]] std::int32_t ReverbDownsample(int ch, std::uint32_t centre,
                                                ReverbSimdKernel kernel) const;
    [[nodiscard]] std::int32_t ReverbUpsample(int ch, bool on_output_frame,
                                              ReverbSimdKernel kernel) const;
    [[nodiscard]] std::pair<std::int32_t, std::int32_t>
    ReverbTick(std::int32_t in_left, std::int32_t in_right, const ReverbBlockParams& rp);
    void AdvanceReverbCursor(std::uint32_t base, std::uint32_t pairs) noexcept;
    void ResetReverbCaches(std::uint32_t zero_base, std::uint16_t quiet_in, bool out_zero,
                           bool ram_scanned) noexcept;
    void AdvanceDormantReverb(int block, const ReverbBlockParams& rp) noexcept;
    [[nodiscard]] bool TrySkipDormantReverb(std::int32_t* out_l, std::int32_t* out_r, int block,
                                            const ReverbBlockParams& rp, bool in_zero) noexcept;
    template <bool WriteEnabled, bool ZeroInput, auto FirFn>
    std::int32_t ReverbProcessChunk(std::size_t pairs, const std::int16_t* in_l,
                                    const std::int16_t* in_r, std::int32_t* out_l,
                                    std::int32_t* out_r, const ReverbBlockParams& rp) noexcept;
    template <bool WriteEnabled, bool ZeroInput>
    int ReverbProcessPairsScalar(const std::int16_t* in_l, const std::int16_t* in_r,
                                 std::int32_t* out_l, std::int32_t* out_r, int pos, int block,
                                 const ReverbBlockParams& rp) noexcept;
    template <bool WriteEnabled, bool ZeroInput>
    int ReverbProcessPairsSse2(const std::int16_t* in_l, const std::int16_t* in_r,
                               std::int32_t* out_l, std::int32_t* out_r, int pos, int block,
                               const ReverbBlockParams& rp) noexcept;
    template <bool WriteEnabled, bool ZeroInput>
    int ReverbProcessPairsAvx2(const std::int16_t* in_l, const std::int16_t* in_r,
                               std::int32_t* out_l, std::int32_t* out_r, int pos, int block,
                               const ReverbBlockParams& rp) noexcept;
    template <bool WriteEnabled, bool ZeroInput>
    int ReverbProcessPairsNeon(const std::int16_t* in_l, const std::int16_t* in_r,
                               std::int32_t* out_l, std::int32_t* out_r, int pos, int block,
                               const ReverbBlockParams& rp) noexcept;
    using ReverbPairsFn = int (SPU::*)(const std::int16_t*, const std::int16_t*, std::int32_t*,
                                       std::int32_t*, int, int, const ReverbBlockParams&) noexcept;
    [[nodiscard]] static const std::array<ReverbPairsFn, 4>&
    GetReverbPairsTable(ReverbSimdKernel kernel) noexcept;
    void ReverbProcessHardware(const std::int16_t* in_l, const std::int16_t* in_r,
                               std::int32_t* out_l, std::int32_t* out_r, int block,
                               const ReverbBlockParams& rp);
    void ReverbProcessStudioHd(const std::int16_t* in_l, const std::int16_t* in_r,
                               std::int32_t* out_l, std::int32_t* out_r, int block,
                               const ReverbBlockParams& rp) noexcept;
    void ReverbProcessStudioHdFloat(const float* in_l, const float* in_r, float* out_l,
                                    float* out_r, int block, const ReverbBlockParams& rp) noexcept;
    void ReverbProcessBlock(const std::int16_t* in_l, const std::int16_t* in_r, std::int32_t* out_l,
                            std::int32_t* out_r, int block, const ReverbBlockParams& rp);
    void RenderBlock(std::int16_t* out, int block, SPUCdPullFn cd_pull);
    void RenderBlockFloat(float* out, int block, SPUCdPullFn cd_pull);
    struct VoiceBlockCtx;
    struct VoiceBlockCtxFloat;
    struct VoiceBlockParams;
    [[nodiscard]] VoiceBlockParams BuildVoiceBlockParams(std::size_t voice) const noexcept;
    template <bool ReverbSend>
    void RenderSimpleVoiceChunk(std::size_t voice, int start, int count, const VoiceBlockCtx& ctx,
                                std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step);
    template <VoiceInterpolation Interp, bool ReverbSend>
    void RenderSimpleVoiceChunkFloat(std::size_t voice, int start, int count,
                                     const VoiceBlockCtxFloat& ctx, std::int32_t vl_cur,
                                     std::int32_t vr_cur, int bus_gain,
                                     std::uint32_t step) noexcept;
    [[nodiscard]] float SampleVoiceFloat(std::size_t voice, std::size_t idx, std::uint32_t counter,
                                         ReverbSimdKernel kernel) const noexcept;
    [[nodiscard]] bool AdvanceToReadyBlock(std::size_t voice);
    [[nodiscard]] std::int64_t StationarySustainCycles(std::size_t voice) const noexcept;
    void EmitSimpleVoiceRun(std::size_t voice, int start, int run, const VoiceBlockCtx& ctx,
                            std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step);
    void EmitSimpleVoiceRunFloat(std::size_t voice, int start, int run,
                                 const VoiceBlockCtxFloat& ctx, std::int32_t vl_cur,
                                 std::int32_t vr_cur, int bus_gain, std::uint32_t step) noexcept;
    [[nodiscard]] bool StepSimpleVoiceEnvelope(std::size_t voice, int run,
                                               std::int64_t& stuck_cycles);
    template <typename Ctx>
    void RenderSimpleVoiceBlockImpl(std::size_t voice, int block, const Ctx& ctx,
                                    const VoiceBlockParams& p);
    void RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                const VoiceBlockParams& p);
    void RenderSimpleVoiceBlockFloat(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx,
                                     const VoiceBlockParams& p);
    template <bool SimpleVoice>
    [[nodiscard]] bool RenderVoiceFrame(std::size_t voice, int i, const VoiceBlockCtx& ctx,
                                        const VoiceBlockParams& p);
    template <bool SimpleVoice>
    [[nodiscard]] bool RenderVoiceFrameFloat(std::size_t voice, int i,
                                             const VoiceBlockCtxFloat& ctx,
                                             const VoiceBlockParams& p, ReverbSimdKernel kernel);
    template <bool SimpleVoice>
    void RenderVoiceBlockImpl(std::size_t voice, int block, const VoiceBlockCtx& ctx);
    template <bool SimpleVoice>
    void RenderVoiceBlockFloatImpl(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx);
    void RenderVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx);
    void RenderVoiceBlockFloat(std::size_t voice, int block, const VoiceBlockCtxFloat& ctx);

    struct VoiceCaptureBufs
    {
        std::int16_t* v1 = nullptr;
        std::int16_t* v3 = nullptr;
    };

    template <typename SampleT, typename Ctx>
    void RenderActiveVoicesImpl(int block, SampleT* dry_l, SampleT* dry_r, SampleT* rev_l,
                                SampleT* rev_r, VoiceCaptureBufs cap);
    void RenderActiveVoices(int block, std::int32_t* dry_l, std::int32_t* dry_r,
                            std::int32_t* rev_l, std::int32_t* rev_r, std::int16_t* cap_v1,
                            std::int16_t* cap_v3);
    void RenderActiveVoicesFloat(int block, float* dry_l, float* dry_r, float* rev_l, float* rev_r,
                                 std::int16_t* cap_v1, std::int16_t* cap_v3);
    struct MixBlockParams;
    [[nodiscard]] MixBlockParams BuildMixBlockParams() const noexcept;
    void FillNoiseBuffer(int block, std::uint32_t noise_mask, std::int16_t* noise_buf);
    void MixOneFrame(std::int16_t* out, std::size_t idx, const MixBlockParams& p,
                     const ReverbBlockParams& rp, std::int32_t dl, std::int32_t dr, std::int32_t rl,
                     std::int32_t rr, std::int16_t cd_l, std::int16_t cd_r, std::int16_t cap_v1,
                     std::int16_t cap_v3);
    static void MixBlockPrepareReverbInputs(int block, const MixBlockParams& params,
                                            const std::int32_t* dry_l, const std::int32_t* dry_r,
                                            const std::int32_t* rev_l, const std::int32_t* rev_r,
                                            const std::int16_t* cd_pcm, std::int32_t* mix_dl,
                                            std::int32_t* mix_dr, std::int16_t* rev_in_l,
                                            std::int16_t* rev_in_r) noexcept;
    void MixBlockWithReverb(std::int16_t* out, int block, const MixBlockParams& params,
                            const ReverbBlockParams& rp, const std::int32_t* dry_l,
                            const std::int32_t* dry_r, const std::int32_t* rev_l,
                            const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                            const std::int16_t* cap_v1, const std::int16_t* cap_v3);
    void MixBlockOutput(std::int16_t* out, int block, const std::int32_t* dry_l,
                        const std::int32_t* dry_r, const std::int32_t* rev_l,
                        const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                        const std::int16_t* cap_v1, const std::int16_t* cap_v3);
    void MixBlockRunReverbFloat(int block, bool reverb_active, const ReverbBlockParams& rp,
                                const float* rev_in_fl, const float* rev_in_fr, float* rev_out_fl,
                                float* rev_out_fr);
    void MixBlockOutputFloat(float* out, int block, const float* dry_l, const float* dry_r,
                             const float* rev_l, const float* rev_r, const std::int16_t* cd_pcm,
                             const std::int16_t* cap_v1, const std::int16_t* cap_v3);
    void ApplyMasteringFloat(float* interleaved_stereo, int frames) noexcept;
    void WriteCapture(std::uint32_t idx, std::int16_t value);

    static constexpr std::size_t kVoiceWindowSize = 40U;
    alignas(64) std::array<std::uint8_t, kSPURamSize> m_ram{};
    alignas(64) std::array<SPUVoice, kSPUNumVoices> m_voices{};
    alignas(
        64) std::array<std::array<std::int16_t, kVoiceWindowSize>, kSPUNumVoices> m_voice_window{};
    std::array<std::uint16_t, kSPURegHalfwords> m_regs{};
    std::uint16_t* m_external_regs = nullptr;
    std::uint32_t m_active_mask = 0U;
    std::uint32_t m_transfer_addr = 0U;
    std::uint32_t m_ticks = 0U;
    std::uint16_t m_capture_pos = 0U;
    std::int16_t m_noise_level = 1;
    std::int32_t m_noise_timer = 0;
    VolumeSweep m_main_vol_l{};
    VolumeSweep m_main_vol_r{};
    SPUReverbState m_reverb{};
    std::int32_t m_music_gain_q8 = 256;
    std::int32_t m_sfx_gain_q8 = 256;
    std::uint32_t m_music_voice_mask = 0U;
    std::uint32_t m_next_keyon_music_mask = 0U;
    std::uint32_t m_reverb_zero_base = static_cast<std::uint32_t>(kSPURamSize);
    std::uint16_t m_reverb_quiet_in = 0U;
    std::uint8_t m_reverb_quiet_blocks = 0U;
    bool m_reverb_out_zero = false;
    bool m_reverb_ram_scanned = false;
    ReverbQuality m_reverb_quality = ReverbQuality::Hardware;
    VoiceInterpolation m_voice_interpolation = VoiceInterpolation::Gaussian;
    MixQuality m_mix_quality = MixQuality::Hardware16;
    float m_stereo_width = 1.0F;
    std::array<float, 2> m_dc_x_prev{};
    std::array<float, 2> m_dc_y_prev{};
    std::unique_ptr<DecodedBlockCache> m_block_cache;
    std::unique_ptr<StudioHdReverbState> m_studio_hd;
    bool m_initialized = false;
};

using SPUDrainFn = void (*)() noexcept;

SPU& GlobalSPU();
[[nodiscard]] ReverbSimdKernel ActiveReverbSimdKernel() noexcept;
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
void SetSPUWorkerDrainFn(SPUDrainFn fn) noexcept;
void DrainSPUWorker() noexcept;
void SetGlobalSPUWriteObserver(SPUWriteObserver observer, void* user = nullptr);

}
