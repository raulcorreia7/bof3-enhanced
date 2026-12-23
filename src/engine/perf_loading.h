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
    bool skip_present = false;
    unsigned batch_vblanks = 1U;
};

struct LoadingTurboStats
{
    std::uint64_t turbo_ticks = 0U;
    std::uint64_t turbo_vblanks = 0U;
    std::uint64_t skipped_presents = 0U;
};

// Plans deterministic loading-frame acceleration during active non-realtime CD-ROM/EMI loads.
// Every guest VBlank, CD callback, and RNG step executes in identical order; only host pacing
// sleeps and redundant intermediate GPU presents are elided.
class LoadingTurboController final
{
public:
    static constexpr unsigned kDefaultBatchVBlanks = 128U;
    static constexpr std::int64_t kHeartbeatIntervalMs = 32;

    explicit LoadingTurboController(unsigned batch_vblanks = kDefaultBatchVBlanks) noexcept;

    void Reset() noexcept;

    [[nodiscard]] LoadingTurboPlan Plan(bool policy_enabled, bool cd_or_emi_loading,
                                        bool overlay_blocking,
                                        std::chrono::steady_clock::time_point now) noexcept;

    [[nodiscard]] LoadingTurboStats Stats() const noexcept { return m_stats; }

private:
    unsigned m_batch_vblanks = kDefaultBatchVBlanks;
    bool m_was_loading = false;
    bool m_has_present_time = false;
    std::chrono::steady_clock::time_point m_last_present;
    LoadingTurboStats m_stats{};
};

struct GameplayTurboPlan
{
    bool active = false;
    unsigned render_tail_vblanks = 1U;
    bool force_render_all = false;
    std::int64_t max_batch_ms = 0;

    [[nodiscard]] bool ShouldSkipHostPresent(unsigned step_index, unsigned vblanks) const noexcept;
    [[nodiscard]] bool ShouldBreakBatch(unsigned step_index, unsigned vblanks,
                                        std::chrono::steady_clock::time_point batch_start,
                                        std::chrono::steady_clock::time_point now) const noexcept;
};

// Plans smooth, non-blocking host rendering and wall-clock batch budgets during windowed
// gameplay fast-forward. Every guest VBlank executes unchanged; only intermediate host GPU
// presents outside the trailing window are skipped, and if a tick presents zero unskipped host
// frames (for example, 20 FPS cadence mismatch or an early budget break), the next tick keeps
// host rendering active until a frame actually renders.
class GameplayTurboController final
{
public:
    static constexpr unsigned kRenderTailVBlanks = 2U;
    static constexpr std::int64_t kMaxBatchMs = 10;

    explicit GameplayTurboController(unsigned render_tail_vblanks = kRenderTailVBlanks,
                                     std::int64_t max_batch_ms = kMaxBatchMs) noexcept;

    void Reset() noexcept;

    [[nodiscard]] GameplayTurboPlan Plan(bool gameplay_turbo_active) const noexcept;

    void RecordBatch(bool gameplay_turbo_active, bool any_host_presented) noexcept;

private:
    unsigned m_render_tail_vblanks = kRenderTailVBlanks;
    std::int64_t m_max_batch_ms = kMaxBatchMs;
    bool m_force_render_next = false;
};

} // namespace runtime
