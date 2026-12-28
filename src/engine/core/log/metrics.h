#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace core
{

// Hot-path boundaries are split by subsystem so stalls can be attributed without
// allocating or locking on the frame thread. Workers only accumulate async time.
enum class Subsystem : std::uint8_t
{
    Frame = 0,
    Pacing,
    Present,
    GPU,
    Texture,
    Asset,
    Audio,
    Input,
    UI,
    State,
    Emulation,
    Mods,
    Count,
};

inline constexpr std::size_t kSubsystemCount = static_cast<std::size_t>(Subsystem::Count);

[[nodiscard]] const char* SubsystemName(Subsystem subsystem) noexcept;

struct SubsystemSummary
{
    std::uint32_t active_p50_us = 0;
    std::uint32_t active_p95_us = 0;
    std::uint32_t active_p99_us = 0;
    std::uint32_t active_p999_us = 0;
    std::uint32_t active_max_us = 0;
    std::uint32_t blocking_p99_us = 0;
    std::uint32_t blocking_max_us = 0;
    std::uint64_t active_total_us = 0;
    std::uint64_t blocking_total_us = 0;
    std::uint64_t async_total_us = 0;
    std::uint64_t ops = 0;
    std::uint64_t bytes = 0;
};

struct FrameMetrics
{
    bool valid = false;
    std::uint32_t index = 0;
    std::uint32_t active_us = 0;
    std::uint32_t blocking_us = 0;
    std::array<std::uint32_t, kSubsystemCount> active_us_by_subsystem{};
    std::array<std::uint32_t, kSubsystemCount> blocking_us_by_subsystem{};
    std::array<std::uint32_t, kSubsystemCount> async_us_by_subsystem{};
};

struct FrameSummary
{
    std::uint32_t count = 0;
    std::uint32_t budget_us = 0;
    std::uint32_t avg_us = 0;
    std::uint32_t p50_us = 0;
    std::uint32_t p95_us = 0;
    std::uint32_t p99_us = 0;
    std::uint32_t p999_us = 0;
    std::uint32_t max_us = 0;
    std::uint32_t blocking_p99_us = 0;
    std::uint32_t blocking_max_us = 0;
    std::uint64_t over_budget_frames = 0;
    std::uint64_t total_frames = 0;
    std::array<SubsystemSummary, kSubsystemCount> subsystems{};
};

class Metrics
{
public:
    // Policy defaults: frame history is bounded so accounting never allocates
    // on the hot path; override the budget at runtime with CORE_FRAME_BUDGET_US.
    static constexpr std::uint32_t kDefaultBudgetUs = 6000U;
    static constexpr std::uint32_t kDefaultGuardThresholdUs = 250U;
    static constexpr std::uint64_t kDefaultGuardThresholdNs =
        static_cast<std::uint64_t>(kDefaultGuardThresholdUs) * 1'000ULL;
    static constexpr std::size_t kCapacity = 512U;

    Metrics(const Metrics&) = delete;
    Metrics& operator=(const Metrics&) = delete;
    Metrics(Metrics&&) = delete;
    Metrics& operator=(Metrics&&) = delete;

    static Metrics& Instance() noexcept;
    [[nodiscard]] static std::uint64_t NowNs() noexcept;

    void BeginFrame() noexcept;
    void EndFrame() noexcept;
    void Reset() noexcept;

    void Pause() noexcept;
    void Resume() noexcept;

    [[nodiscard]] bool IsPaused() const noexcept;

    [[nodiscard]] bool IsFrameThread() const noexcept;
    [[nodiscard]] std::uint64_t CurrentFrameActiveNs() const noexcept;
    [[nodiscard]] std::uint64_t CurrentPausedNs() const noexcept;
    [[nodiscard]] std::uint64_t RemainingBudgetNs() const noexcept;
    [[nodiscard]] bool OverBudget() const noexcept;

    void AddActiveNs(Subsystem subsystem, std::uint64_t ns) noexcept;
    void AddBlockingNs(Subsystem subsystem, std::uint64_t ns, const char* label = nullptr) noexcept;
    void AddAsyncNs(Subsystem subsystem, std::uint64_t ns) noexcept;
    void AddOps(Subsystem subsystem, std::uint64_t count) noexcept;
    void AddBytes(Subsystem subsystem, std::uint64_t count) noexcept;

    void SetBudgetUs(std::uint32_t budget_us) noexcept;
    [[nodiscard]] std::uint32_t BudgetUs() const noexcept;

    void SetHotPathGuard(bool enabled) noexcept;
    [[nodiscard]] bool HotPathGuard() const noexcept;

    [[nodiscard]] FrameMetrics LastFrame() const noexcept;
    [[nodiscard]] FrameSummary ComputeSummary(std::size_t max_frames = 0U) const noexcept;

    [[nodiscard]] std::uint32_t LastActiveUs() const noexcept;

private:
    Metrics() noexcept;
};

class ScopedTimer
{
public:
    explicit ScopedTimer(Subsystem subsystem) noexcept
        : m_subsystem(subsystem), m_start_ns(Metrics::Instance().NowNs()),
          m_start_paused_ns(Metrics::Instance().CurrentPausedNs())
    {
    }

    ~ScopedTimer() noexcept
    {
        Metrics& metrics = Metrics::Instance();
        const std::uint64_t now_ns = metrics.NowNs();
        std::uint64_t elapsed_ns = now_ns > m_start_ns ? now_ns - m_start_ns : 0U;
        if (metrics.IsFrameThread())
        {
            const std::uint64_t paused_ns = metrics.CurrentPausedNs();
            const std::uint64_t paused_delta =
                paused_ns > m_start_paused_ns ? paused_ns - m_start_paused_ns : 0U;
            elapsed_ns = elapsed_ns > paused_delta ? elapsed_ns - paused_delta : 0U;
        }
        metrics.AddActiveNs(m_subsystem, elapsed_ns);
    }

    ScopedTimer(const ScopedTimer&) = delete;
    ScopedTimer& operator=(const ScopedTimer&) = delete;

private:
    Subsystem m_subsystem;
    std::uint64_t m_start_ns;
    std::uint64_t m_start_paused_ns;
};

// Worker-side timing wrapper: worker work is accounted as async and never
// counted toward the frame's critical path.
class AsyncScopedTimer
{
public:
    explicit AsyncScopedTimer(Subsystem subsystem) noexcept
        : m_subsystem(subsystem), m_start_ns(Metrics::Instance().NowNs())
    {
    }

    ~AsyncScopedTimer() noexcept
    {
        Metrics::Instance().AddAsyncNs(m_subsystem, Metrics::Instance().NowNs() - m_start_ns);
    }

    AsyncScopedTimer(const AsyncScopedTimer&) = delete;
    AsyncScopedTimer& operator=(const AsyncScopedTimer&) = delete;

private:
    Subsystem m_subsystem;
    std::uint64_t m_start_ns;
};

class PauseScope
{
public:
    explicit PauseScope(bool active = true) noexcept : m_active(active)
    {
        if (m_active)
        {
            Metrics::Instance().Pause();
        }
    }

    ~PauseScope() noexcept
    {
        if (m_active)
        {
            Metrics::Instance().Resume();
        }
    }

    PauseScope(const PauseScope&) = delete;
    PauseScope& operator=(const PauseScope&) = delete;

private:
    bool m_active;
};

class BlockingScope
{
public:
    BlockingScope(Subsystem subsystem, const char* label, bool active = true) noexcept
        : m_subsystem(subsystem), m_label(label), m_start_ns(Metrics::Instance().NowNs()),
          m_active(active)
    {
    }

    ~BlockingScope() noexcept
    {
        if (m_active)
        {
            Metrics::Instance().AddBlockingNs(m_subsystem, Metrics::Instance().NowNs() - m_start_ns,
                                              m_label);
        }
    }

    BlockingScope(const BlockingScope&) = delete;
    BlockingScope& operator=(const BlockingScope&) = delete;

private:
    Subsystem m_subsystem;
    const char* m_label;
    std::uint64_t m_start_ns;
    bool m_active;
};

} // namespace core

#define CORE_METRICS_DETAIL2(subsystem, line)                                                      \
    ::core::ScopedTimer core_metrics_scope_##line(subsystem)
#define CORE_METRICS_DETAIL(subsystem, line) CORE_METRICS_DETAIL2(subsystem, line)
#define CORE_METRICS_SCOPE(subsystem) CORE_METRICS_DETAIL(subsystem, __LINE__)
