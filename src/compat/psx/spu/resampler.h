#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace psx
{

struct ResamplerStats
{
    float ring_fill_ms = 0.0F;
    float ring_fill_pct = 0.0F;
    float hardware_period_ms = 0.0F;
    float total_latency_ms = 0.0F;
    float target_fill_ms = 0.0F;
    float drc_ratio = 1.0F;
    std::uint32_t underruns = 0U;
    std::uint32_t overflows = 0U;
    std::uint32_t dropped_frames = 0U;
};

class AudioRingResampler
{
public:
    static constexpr std::uint32_t kRingFrames = 16384U;
    static constexpr std::uint32_t kRingMask = kRingFrames - 1U;
    static constexpr std::uint32_t kChannels = 2U;
    static constexpr std::uint32_t kFadeFrames = 256U;
    static constexpr std::uint32_t kSourceRate = 44100U;
    static constexpr std::uint32_t kHighWaterHeadroom = 4096U;
    static constexpr std::size_t kCacheLine = 64U;
    static constexpr std::size_t kResampleTaps = 48U;
    static constexpr std::uint32_t kResamplePhaseCount = 256U;
    static constexpr std::uint32_t kMaxDecimFactor = 32U;
    static constexpr std::uint32_t kStretchWindow = 512U;
    static constexpr std::uint32_t kStretchHop = 256U;
    static constexpr std::int32_t kStretchSearch = 256;
    static constexpr std::size_t kStretchRingFrames = 8192U;
    static constexpr double kTimeStretchRatioEpsilon = 1e-4;
    static constexpr std::uint32_t kMinPitchShiftFactor = 2U;
    static constexpr std::uint32_t kRecoveryFillFrames = 1024U;

    void Configure(std::uint32_t dev_freq, std::uint32_t dev_frames);
    void SetLatencyTargetMs(int target_ms);
    void ArmSmoothRamp();
    void Flush();
    void RequestRefill();
    void RequestRecovery();
    // The consumer reserves the entire callback before splitting it into smaller pulls.
    void ReserveCallbackFrames(std::uint32_t frames);

    std::uint32_t Push(const std::int16_t* src, std::uint32_t frames);
    std::uint32_t PushFloat(const float* src, std::uint32_t frames);
    std::uint32_t PushDecimated(const std::int16_t* src, std::uint32_t frames, unsigned factor);
    std::uint32_t PushPitchShifted(const std::int16_t* src, std::uint32_t frames, double factor);
    std::uint32_t PushTimeStretched(const std::int16_t* src, std::uint32_t frames, double factor);
    void Pull(std::int16_t* dst, std::uint32_t out_frames, bool paused, float target_gain);
    void PullFloat(float* dst, std::uint32_t out_frames, bool paused, float target_gain);

    [[nodiscard]] std::uint32_t FillFrames() const;

    [[nodiscard]] std::uint32_t TargetFillFrames() const
    {
        return m_target_fill.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint32_t HighWaterFrames() const
    {
        return TargetFillFrames() + kHighWaterHeadroom;
    }

    [[nodiscard]] std::uint32_t DeviceFreq() const { return m_dev_freq; }

    [[nodiscard]] std::uint32_t DeviceFrames() const { return m_dev_frames; }

    [[nodiscard]] ResamplerStats Stats() const;

private:
    using Frame = std::array<float, kChannels>;
    using IntFrame = std::array<std::int16_t, kChannels>;
    enum class InputMode : std::uint8_t
    {
        None = 0,
        Pcm = 1,
        PitchShift = 2,
        TimeStretch = 3,
    };
    static constexpr std::size_t kResampleHalf = kResampleTaps / 2U;
    static constexpr std::size_t kResampleHistory = 64U;
    static constexpr std::size_t kResampleHistoryMask = kResampleHistory - 1U;
    static constexpr std::size_t kDecimHalfPerFactor = 16U;
    static constexpr std::size_t kDecimMaxHalf = kDecimHalfPerFactor * kMaxDecimFactor;
    static constexpr std::size_t kDecimTaps = (2U * kDecimMaxHalf) + 1U;
    static constexpr std::size_t kDecimHistory = 2048U;
    static constexpr std::size_t kDecimHistoryMask = kDecimHistory - 1U;
    static constexpr std::uint32_t kPitchMaxHalf = 128U;
    static constexpr std::size_t kPitchMaxTaps = (2U * kPitchMaxHalf) + 1U;
    static constexpr std::uint32_t kPitchPhases = 32U;
    static constexpr double kPitchFactorRecalcThreshold = 0.02;
    static constexpr std::size_t kDiscontinuityQueue = 16U;

    void BuildResampleFilter(double cutoff) noexcept;
    void BuildDecimFilter(std::uint32_t factor) noexcept;
    void BuildPitchFilter(double factor) noexcept;
    [[nodiscard]] IntFrame ComputePitchSample(std::uint64_t center_i, double frac) const noexcept;
    void ResetBufferState(std::uint32_t target);
    void ResetEpochAtomics() noexcept;
    void ResetFilterAndRateState(std::uint32_t target) noexcept;
    void InitStretchWindow() noexcept;
    void StartCalibration() noexcept;
    void ResetDecimator() noexcept;
    void ResetStretchState() noexcept;
    [[nodiscard]] IntFrame ComputeDecimSample(std::uint64_t base, std::size_t half_size,
                                              std::size_t coeff_first) const noexcept;
    [[nodiscard]] double ComputeStretchTargetEnergy() const noexcept;
    [[nodiscard]] double ScoreStretchCandidate(std::int64_t start,
                                               double target_energy) const noexcept;
    [[nodiscard]] std::int32_t FindStretchOffset(double target_energy) const noexcept;
    void EmitStretchHop(std::uint64_t start, std::int16_t* out) noexcept;
    void MarkInputMode(InputMode mode, std::uint32_t factor, double ratio = 0.0);
    void MarkDiscontinuity(std::uint32_t position) noexcept;
    void LoadDiscontinuities() noexcept;
    template <typename Sample>
    std::uint32_t WriteRingImpl(const Sample* src, std::uint32_t frames, std::vector<Sample>& ring,
                                bool float_mode);
    std::uint32_t WriteRing(const std::int16_t* src, std::uint32_t frames);
    std::uint32_t WriteRingFloat(const float* src, std::uint32_t frames);
    [[nodiscard]] Frame ReadRingFrame(std::uint32_t idx, bool float_mode) const noexcept;
    void PrimeFilter(std::uint32_t w, std::uint32_t& r, bool float_mode) noexcept;
    using ResampleFirDotFn = Frame (*)(const float* samples, const float* c0, const float* c1,
                                       float a, std::size_t taps) noexcept;
    [[nodiscard]] Frame ComputeResampled(std::uint32_t pos, double frac,
                                         ResampleFirDotFn fir_dot) const noexcept;
    void AdvanceBoundaryQueue(std::uint32_t pos, double frac) noexcept;
    [[nodiscard]] double ApplyBoundaryFadeIn(double gain) noexcept;
    [[nodiscard]] float BoundaryGain(std::uint32_t pos, double frac, double step) noexcept;
    [[nodiscard]] Frame NextUnderrunFrame(float target_gain);
    [[nodiscard]] Frame NextGainScaled(float left, float right, float target_gain);
    void ResetRateServo() noexcept;
    [[nodiscard]] double UpdateRateCalibration(std::uint32_t avail) noexcept;
    [[nodiscard]] double UpdateRateStep(std::uint32_t avail, bool active) noexcept;
    void ApplyTargetFillEpoch(std::uint32_t w, std::uint32_t& r, bool paused) noexcept;
    bool HandleBufferOverrun(std::uint32_t w, std::uint32_t& r) noexcept;
    [[nodiscard]] double PrepareCallback(std::uint32_t w, std::uint32_t& r, bool paused) noexcept;
    void ApplyFlushEpoch(std::uint32_t w, std::uint32_t& r);
    void ApplyRecoveryEpoch();
    void ApplyRefillEpoch();
    void ApplyRampEpoch();
    void ApplyPendingRequests(std::uint32_t w, std::uint32_t& r);
    void StartCrossfade() noexcept;
    void EnterUnderrun(bool paused);
    bool EnsureStreamReady(std::uint32_t w, std::uint32_t& r, bool float_mode);
    bool FillFilterToCurrentPos(std::uint32_t w, std::uint32_t& r, bool float_mode);
    [[nodiscard]] Frame ApplyFadeIn(Frame raw) noexcept;
    [[nodiscard]] Frame NextResampledFrame(std::uint32_t w, std::uint32_t& r, bool paused,
                                           float target_gain, double step, bool float_mode,
                                           ResampleFirDotFn fir_dot);
    template <typename SampleT>
    void PullImpl(SampleT* dst, std::uint32_t out_frames, bool paused, float target_gain);

    using Position = std::atomic<std::uint32_t>;
    alignas(kCacheLine) Position m_write_pos{0U};
    [[maybe_unused]] std::array<std::byte, kCacheLine - sizeof(Position)> m_cursor_padding{};
    alignas(kCacheLine) Position m_read_pos{0U};

    std::uint32_t m_dev_freq = kSourceRate;
    std::uint32_t m_dev_frames = 512U;
    std::uint32_t m_min_safe_fill = 1024U;
    double m_callback_seconds = 512.0 / 48000.0;
    double m_ema_alpha = 0.01;
    int m_requested_latency_ms = 35;
    std::atomic<std::uint32_t> m_target_fill{1024U};
    std::atomic<std::uint32_t> m_target_epoch{0U};
    double m_base_step = 1.0;
    std::uint32_t m_callback_frames_remaining = 0U;
    std::uint32_t m_last_reserved_frames = 0U;
    double m_callback_step = 1.0;
    bool m_callback_step_valid = false;
    float m_hardware_period_ms = 0.0F;

    std::atomic<std::uint32_t> m_ramp_epoch{0U};
    std::atomic<std::uint32_t> m_refill_epoch{0U};
    std::atomic<std::uint32_t> m_flush_epoch{0U};
    std::atomic<std::uint32_t> m_flush_target{0U};
    std::atomic<float> m_last_drc_ratio{1.0F};
    std::atomic<std::uint32_t> m_underrun_count{0U};
    std::atomic<std::uint32_t> m_overflow_count{0U};
    std::atomic<std::uint32_t> m_dropped_frames{0U};
    std::atomic<std::uint32_t> m_recovery_epoch{0U};
    std::uint32_t m_seen_target_epoch = 0U;
    std::uint32_t m_seen_ramp_epoch = 0U;
    std::uint32_t m_seen_refill_epoch = 0U;
    std::uint32_t m_seen_flush_epoch = 0U;
    std::uint32_t m_seen_recovery_epoch = 0U;
    bool m_recovery_pending = false;

    std::vector<std::int16_t> m_ring =
        std::vector<std::int16_t>(static_cast<std::size_t>(kRingFrames) * kChannels, 0);
    std::vector<float> m_float_ring =
        std::vector<float>(static_cast<std::size_t>(kRingFrames) * kChannels, 0.0F);
    std::atomic<bool> m_float_mode{false};

    // Consumer-side windowed-sinc interpolator state.
    std::vector<float> m_coeff = std::vector<float>(
        (static_cast<std::size_t>(kResamplePhaseCount) + 1U) * kResampleTaps, 0.0F);
    // Mirror the first kResampleTaps frames past the end so ComputeResampled reads contiguously
    // without per-tap ring masking, enabling SIMD auto-vectorization.
    std::array<Frame, kResampleHistory + kResampleTaps> m_hist{};
    bool m_primed = false;
    bool m_has_played = false;
    bool m_in_underrun = true;
    std::uint32_t m_pos = 0U;
    double m_frac = 0.0;
    double m_ema_avail = 1024.0;
    double m_center_fill = 0.0;
    double m_cal_ema = 0.0;
    bool m_center_valid = false;
    bool m_cal_ema_valid = false;
    std::uint32_t m_calibration_remaining = 0U;
    double m_smoothed_skew = 0.0;
    float m_cur_gain = 0.0F;
    Frame m_last_sample{};
    Frame m_fade_anchor{};
    std::uint32_t m_fade_out_rem = 0U;
    std::uint32_t m_fade_in_rem = 0U;

    // Discontinuity fade markers queued by the producer at speed changes.
    std::array<std::atomic<std::uint32_t>, kDiscontinuityQueue> m_disc_pos{};
    std::atomic<std::uint32_t> m_disc_write{0U};
    std::atomic<std::uint32_t> m_disc_read{0U};
    std::array<std::uint32_t, kDiscontinuityQueue> m_pending_disc{};
    std::size_t m_pending_disc_head = 0U;
    std::size_t m_pending_disc_count = 0U;
    bool m_boundary_active = false;
    std::uint32_t m_boundary_pos = 0U;
    std::uint32_t m_boundary_fade_in_rem = 0U;

    // Producer-side anti-aliased continuous decimator used for fast-forward.
    InputMode m_input_mode = InputMode::None;
    std::uint32_t m_input_factor = 0U;
    double m_input_ratio = 0.0;
    std::uint32_t m_decim_half = 0U;
    std::uint64_t m_decim_received = 0U;
    std::uint64_t m_decim_center = 0U;
    std::array<float, kDecimTaps> m_decim_coeff{};
    std::vector<IntFrame> m_decim_hist = std::vector<IntFrame>(kDecimHistory, IntFrame{});
    double m_pitch_center = 0.0;
    double m_pitch_cached_factor = 0.0;
    std::uint32_t m_pitch_half = 0U;
    std::uint32_t m_pitch_taps = 0U;
    std::vector<float> m_pitch_coeff =
        std::vector<float>((static_cast<std::size_t>(kPitchPhases) + 1U) * kPitchMaxTaps, 0.0F);

    // Producer-side WSOLA time stretcher for pitch-preserving fast-forward.
    std::array<float, kStretchWindow> m_stretch_hann{};
    std::vector<IntFrame> m_stretch_ring = std::vector<IntFrame>(kStretchRingFrames, IntFrame{});
    std::array<Frame, kStretchHop> m_stretch_tail{};
    std::array<IntFrame, kStretchHop> m_stretch_match{};
    std::uint64_t m_stretch_received = 0U;
    double m_stretch_center = static_cast<double>(kStretchWindow);
    bool m_stretch_have_match = false;
};

} // namespace psx
