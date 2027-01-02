#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

enum class FastForwardAudioMode : int
{
    TimeStretch = 0,
    PitchShift = 1,
    Mute = 2,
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

inline constexpr std::uint32_t kAudioSampleRate = 44100U;
inline constexpr std::size_t kAdpcmBlockBytes = 16U;
inline constexpr std::size_t kAdpcmBlockSamples = 28U;

struct AudioStats
{
    float ring_fill_ms = 0.0F;
    float ring_fill_pct = 0.0F;
    float hardware_period_ms = 0.0F;
    float total_latency_ms = 0.0F;
    float target_fill_ms = 0.0F;
    float drc_ratio = 1.0F;
    float spu_pull_us = 0.0F;
    std::uint32_t device_sample_rate = 0;
    std::uint32_t underruns = 0;
    std::uint32_t overflows = 0;
    std::uint32_t dropped_frames = 0;
    std::uint32_t active_voices = 0;
};

using SPUWriteObserverFn = void (*)(std::uint32_t reg_offset, std::uint16_t value, void* user);
using SndSnapshotSizeFn = std::size_t (*)();
using SndCaptureSnapshotFn = int (*)(void* dst, std::size_t size);
using SndValidateSnapshotFn = int (*)(const void* src, std::size_t size);
using SndRestoreSnapshotFn = int (*)(const void* src, std::size_t size);

using SPUAudioReadyFn = void (*)(std::span<const std::int16_t> pcm, double factor, void* user);

void InitSPU();
void ResetAudioClock() noexcept;
void DrainSPUWorker() noexcept;
void PumpAudioVBlank(std::vector<std::int16_t>& out);
void PumpAudioVBlankAsync(std::vector<std::int16_t>& out, SPUAudioReadyFn on_ready, void* user,
                          double factor);
void SetAudioMusicVolume(float volume);
void SetAudioMusicDuckGain(float gain) noexcept;
void SetAudioSfxVolume(float volume);
void SetAudioVoiceInterpolation(VoiceInterpolation mode) noexcept;
void SetAudioMixQuality(MixQuality quality) noexcept;
void SetAudioStereoWidth(float width) noexcept;
[[nodiscard]] std::uint32_t ActiveSPUVoices() noexcept;
[[nodiscard]] bool CaptureSPUSnapshot(std::vector<std::uint8_t>& spu_out);
[[nodiscard]] bool RestoreSPUSnapshot(std::span<const std::uint8_t> spu_in);
void SetSndSnapshotHooks(SndSnapshotSizeFn size_fn, SndCaptureSnapshotFn capture_fn,
                         SndValidateSnapshotFn validate_fn,
                         SndRestoreSnapshotFn restore_fn) noexcept;
[[nodiscard]] bool CaptureSndSnapshot(std::vector<std::uint8_t>& out);
[[nodiscard]] bool ValidateSndSnapshot(std::span<const std::uint8_t> in) noexcept;
[[nodiscard]] bool RestoreSndSnapshot(std::span<const std::uint8_t> in);
void SetSPUWriteObserver(SPUWriteObserverFn observer, void* user = nullptr);
void DecodeAdpcmBlock(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                      std::array<std::int16_t, kAdpcmBlockSamples>& out) noexcept;

}
