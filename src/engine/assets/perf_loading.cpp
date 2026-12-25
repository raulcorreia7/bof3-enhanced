#include "engine/assets/perf_loading.h"

#include "engine/settings/options.h"

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace runtime
{

bool PerfRuntimePolicy::IsDeterministicMode(const Options& options) noexcept
{
    return options.vanilla || options.headless || !options.input_script.empty() ||
           !options.record_input.empty() || options.soak_seed != 0U ||
           !options.digest_log.empty() || !options.dump_at.empty() || !options.shots.empty();
}

PerfRuntimePolicy PerfRuntimePolicy::Resolve(const Options& options,
                                             const Settings& settings) noexcept
{
    if (IsDeterministicMode(options))
    {
        return {};
    }
    return PerfRuntimePolicy{
        .loading_turbo = settings.loading_turbo,
        .asset_cache = settings.asset_cache,
        .async_texture_decode = settings.async_texture_decode,
        .async_rewind = settings.async_rewind,
    };
}

LoadingTurboController::LoadingTurboController(unsigned batch_vblanks) noexcept
    : m_batch_vblanks(std::max(1U, batch_vblanks))
{
}

void LoadingTurboController::Reset() noexcept
{
    m_stats = {};
}

LoadingTurboPlan LoadingTurboController::Plan(bool policy_enabled, bool cd_or_emi_loading,
                                              bool overlay_blocking) noexcept
{
    if (!policy_enabled || !cd_or_emi_loading || overlay_blocking)
    {
        return {};
    }
    ++m_stats.turbo_ticks;
    m_stats.turbo_vblanks += m_batch_vblanks;
    return LoadingTurboPlan{
        .active = true,
        .batch_vblanks = m_batch_vblanks,
    };
}

bool ShouldBreakTurboBatch(unsigned step_index, unsigned vblanks,
                           std::chrono::steady_clock::time_point batch_start,
                           std::chrono::steady_clock::time_point now,
                           std::int64_t max_batch_ms) noexcept
{
    if (max_batch_ms <= 0 || step_index + 1U >= vblanks)
    {
        return false;
    }
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - batch_start).count();
    return elapsed_ms >= max_batch_ms;
}

} // namespace runtime
