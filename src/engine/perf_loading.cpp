#include "engine/perf_loading.h"

#include "engine/settings/options.h"

#include <algorithm>
#include <chrono>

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
    m_was_loading = false;
    m_has_present_time = false;
    m_last_present = {};
}

LoadingTurboPlan LoadingTurboController::Plan(bool policy_enabled, bool cd_or_emi_loading,
                                              bool overlay_blocking,
                                              std::chrono::steady_clock::time_point now) noexcept
{
    if (!policy_enabled || !cd_or_emi_loading || overlay_blocking)
    {
        m_was_loading = false;
        m_last_present = now;
        m_has_present_time = true;
        return {};
    }

    const bool entered_load = !m_was_loading;
    m_was_loading = true;
    const auto elapsed_ms =
        m_has_present_time
            ? std::chrono::duration_cast<std::chrono::milliseconds>(now - m_last_present).count()
            : kHeartbeatIntervalMs;
    const bool heartbeat_due = entered_load || elapsed_ms >= kHeartbeatIntervalMs;
    const bool skip_present = !heartbeat_due;
    if (heartbeat_due)
    {
        m_last_present = now;
        m_has_present_time = true;
    }
    else
    {
        ++m_stats.skipped_presents;
    }
    ++m_stats.turbo_ticks;
    m_stats.turbo_vblanks += m_batch_vblanks;
    return LoadingTurboPlan{
        .active = true,
        .skip_present = skip_present,
        .batch_vblanks = m_batch_vblanks,
    };
}

} // namespace runtime
