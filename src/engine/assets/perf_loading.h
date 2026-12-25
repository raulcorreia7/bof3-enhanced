#pragma once

#include <chrono>
#include <cstdint>

namespace runtime
{

struct Options;
struct Settings;

struct PerfRuntimePolicy
{
    bool loading_turbo = false;
    bool asset_cache = false;
    bool async_texture_decode = false;
    bool async_rewind = false;

    [[nodiscard]] static bool IsDeterministicMode(const Options& options) noexcept;
    [[nodiscard]] static PerfRuntimePolicy Resolve(const Options& options,
                                                   const Settings& settings) noexcept;
};

struct LoadingTurboPlan
{
    bool active = false;
    unsigned batch_vblanks = 1U;
};

struct LoadingTurboStats
{
    std::uint64_t turbo_ticks = 0U;
    std::uint64_t turbo_vblanks = 0U;
};

// Plans deterministic loading-frame acceleration during active non-realtime CD-ROM/EMI loads.
// Every guest VBlank, CD callback, and RNG step executes in identical order through the normal
// rendering path; only host pacing sleeps are elided.
class LoadingTurboController final
{
public:
    static constexpr unsigned kDefaultBatchVBlanks = 128U;

    explicit LoadingTurboController(unsigned batch_vblanks = kDefaultBatchVBlanks) noexcept;

    void Reset() noexcept;

    [[nodiscard]] LoadingTurboPlan Plan(bool policy_enabled, bool cd_or_emi_loading,
                                        bool overlay_blocking) noexcept;

    [[nodiscard]] LoadingTurboStats Stats() const noexcept { return m_stats; }

private:
    unsigned m_batch_vblanks = kDefaultBatchVBlanks;
    LoadingTurboStats m_stats{};
};

inline constexpr std::int64_t kTurboMaxBatchMs = 10;

// Breaks multi-VBlank turbo and loading-turbo batches once the wall-clock budget expires so input
// polling, audio, and window events stay responsive while every VBlank renders normally.
[[nodiscard]] bool ShouldBreakTurboBatch(unsigned step_index, unsigned vblanks,
                                         std::chrono::steady_clock::time_point batch_start,
                                         std::chrono::steady_clock::time_point now,
                                         std::int64_t max_batch_ms = kTurboMaxBatchMs) noexcept;

} // namespace runtime
