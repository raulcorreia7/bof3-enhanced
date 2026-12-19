#pragma once

#include <array>
#include <atomic>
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
    Gpu,
    Texture,
    Asset,
    Audio,
    Input,
    Ui,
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

struct FrameTelemetry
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

// Interaction ("ticket click") latency is separate from emulated frame time:
// it follows an input event from its source timestamp through host drain and
// mapping, the receiving simulation tick, and the first presented frame.
using InteractionToken = std::uint64_t;

struct InteractionRecord
{
    bool valid = false;
    std::uint32_t id = 0;
    std::uint64_t source_ns = 0;
    std::uint64_t observed_ns = 0;
    std::uint64_t mapped_ns = 0;
    std::uint64_t consumed_ns = 0;
    std::uint64_t simulated_ns = 0;
    std::uint64_t presented_ns = 0;
    std::uint64_t start_frame = 0;
    std::uint64_t mapped_frame = 0;
    std::uint64_t consumed_frame = 0;
    std::uint64_t simulated_frame = 0;
    std::uint64_t presented_frame = 0;
    std::uint32_t queued_us = 0;
    std::uint32_t mapping_us = 0;
    std::uint32_t tick_wait_us = 0;
    std::uint32_t simulation_us = 0;
    std::uint32_t present_wait_us = 0;
    std::uint32_t total_us = 0;
    std::uint32_t total_frames = 0;
    std::uint32_t tick_wait_frames = 0;
    std::uint32_t present_wait_frames = 0;
};

struct InteractionDistribution
{
    std::uint32_t p50 = 0;
    std::uint32_t p95 = 0;
    std::uint32_t p99 = 0;
    std::uint32_t p999 = 0;
    std::uint32_t max = 0;
};

struct InteractionSummary
{
    std::uint32_t count = 0;
    std::uint64_t total_interactions = 0;
    std::uint64_t dropped = 0;
    InteractionDistribution total_us{};
    InteractionDistribution queued_us{};
    InteractionDistribution mapping_us{};
    InteractionDistribution tick_wait_us{};
    InteractionDistribution simulation_us{};
    InteractionDistribution present_wait_us{};
    InteractionDistribution total_frames{};
    InteractionDistribution tick_wait_frames{};
    InteractionDistribution present_wait_frames{};
};

class Telemetry
{
public:
    // Policy defaults: frame history and interaction history are bounded so
    // accounting never allocates on the hot path; override the budget at
    // runtime with CORE_FRAME_BUDGET_US.
    static constexpr std::uint32_t kDefaultBudgetUs = 6000U;
    static constexpr std::uint32_t kDefaultGuardThresholdUs = 250U;
    static constexpr std::uint64_t kDefaultGuardThresholdNs =
        static_cast<std::uint64_t>(kDefaultGuardThresholdUs) * 1'000ULL;
    static constexpr std::size_t kCapacity = 512U;
    static constexpr std::size_t kInteractionSlots = 64U;
    static constexpr std::size_t kInteractionCapacity = 256U;

    static Telemetry& Instance() noexcept;
    [[nodiscard]] static std::uint64_t NowNs() noexcept;

    void BeginFrame() noexcept;
    void EndFrame() noexcept;
    void Reset() noexcept;

    void Pause() noexcept;
    void Resume() noexcept;

    [[nodiscard]] bool IsPaused() const noexcept { return m_pause_depth > 0U; }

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

    void SetBudgetUs(std::uint32_t budget_us) noexcept
    {
        m_budget_us.store(budget_us, std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint32_t BudgetUs() const noexcept
    {
        return m_budget_us.load(std::memory_order_relaxed);
    }

    void SetHotPathGuard(bool enabled) noexcept
    {
        m_guard_enabled.store(enabled, std::memory_order_relaxed);
    }

    [[nodiscard]] bool HotPathGuard() const noexcept
    {
        return m_guard_enabled.load(std::memory_order_relaxed);
    }

    [[nodiscard]] FrameTelemetry LastFrame() const noexcept;
    [[nodiscard]] FrameSummary ComputeSummary() const noexcept;
    [[nodiscard]] FrameSummary ComputeSummary(std::size_t max_frames) const noexcept;

    // Frame-thread API. source_timestamp_ns must use the same monotonic clock
    // as NowNs(); pass 0 when the event carries no usable timestamp.
    [[nodiscard]] InteractionToken BeginInteraction(std::uint64_t source_timestamp_ns = 0) noexcept;
    [[nodiscard]] bool MarkInteractionMapped(InteractionToken token) noexcept;
    [[nodiscard]] bool MarkInteractionConsumed(InteractionToken token) noexcept;
    [[nodiscard]] bool MarkInteractionSimulated(InteractionToken token) noexcept;
    [[nodiscard]] bool MarkInteractionPresented(InteractionToken token) noexcept;
    [[nodiscard]] InteractionRecord LastInteraction() const noexcept;
    [[nodiscard]] InteractionSummary ComputeInteractionSummary() const noexcept;
    [[nodiscard]] InteractionSummary
    ComputeInteractionSummary(std::size_t max_records) const noexcept;

    [[nodiscard]] std::uint32_t LastActiveUs() const noexcept
    {
        return m_last_active_us.load(std::memory_order_relaxed);
    }

private:
    struct StoredRecord
    {
        std::atomic<std::uint32_t> seq{0};
        std::atomic<std::uint32_t> index{0};
        std::atomic<std::uint32_t> wall_us{0};
        std::atomic<std::uint32_t> active_us{0};
        std::atomic<std::uint32_t> paused_us{0};
        std::atomic<std::uint32_t> blocking_us{0};
        std::array<std::atomic<std::uint32_t>, kSubsystemCount> active{};
        std::array<std::atomic<std::uint32_t>, kSubsystemCount> blocking{};
        std::array<std::atomic<std::uint32_t>, kSubsystemCount> async{};
    };

    struct PlainRecord
    {
        std::uint32_t index = 0;
        std::uint32_t active_us = 0;
        std::uint32_t blocking_us = 0;
        std::array<std::uint32_t, kSubsystemCount> active{};
        std::array<std::uint32_t, kSubsystemCount> blocking{};
        std::array<std::uint32_t, kSubsystemCount> async{};
    };

    struct ActiveInteraction
    {
        bool active = false;
        InteractionToken token = 0;
        std::uint32_t id = 0;
        std::uint64_t source_ns = 0;
        std::uint64_t observed_ns = 0;
        std::uint64_t mapped_ns = 0;
        std::uint64_t consumed_ns = 0;
        std::uint64_t simulated_ns = 0;
        std::uint64_t start_frame = 0;
        std::uint64_t mapped_frame = 0;
        std::uint64_t consumed_frame = 0;
        std::uint64_t simulated_frame = 0;
    };

    struct StoredInteraction
    {
        std::atomic<std::uint32_t> seq{0};
        std::atomic<std::uint64_t> index{0};
        std::atomic<std::uint32_t> id{0};
        std::atomic<std::uint64_t> source_ns{0};
        std::atomic<std::uint64_t> observed_ns{0};
        std::atomic<std::uint64_t> mapped_ns{0};
        std::atomic<std::uint64_t> consumed_ns{0};
        std::atomic<std::uint64_t> simulated_ns{0};
        std::atomic<std::uint64_t> presented_ns{0};
        std::atomic<std::uint64_t> start_frame{0};
        std::atomic<std::uint64_t> mapped_frame{0};
        std::atomic<std::uint64_t> consumed_frame{0};
        std::atomic<std::uint64_t> simulated_frame{0};
        std::atomic<std::uint64_t> presented_frame{0};
    };

    Telemetry() noexcept;

    [[nodiscard]] static std::uint32_t ToUs(std::uint64_t ns) noexcept;
    [[nodiscard]] static std::uint32_t FrameDelta(std::uint64_t later,
                                                  std::uint64_t earlier) noexcept;
    void StoreRecord(const PlainRecord& record, std::uint64_t frame_number) noexcept;
    [[nodiscard]] bool LoadRecord(std::uint64_t frame_number, PlainRecord& out) const noexcept;
    void ResetStoredRecords() noexcept;
    void ResetCounters() noexcept;
    static void FillFrameDistributions(const PlainRecord* records, std::size_t count,
                                       FrameSummary& summary) noexcept;
    static void FillSubsystemDistributions(const PlainRecord* records, std::size_t count,
                                           std::size_t subsystem, SubsystemSummary& out) noexcept;
    [[nodiscard]] FrameSummary ComputeSummaryImpl(std::size_t max_frames) const noexcept;
    [[nodiscard]] ActiveInteraction* FindInteraction(InteractionToken token) noexcept;
    void StoreInteraction(const ActiveInteraction& interaction, std::uint64_t presented_ns,
                          std::uint64_t sequence) noexcept;
    [[nodiscard]] static bool ReadInteractionRaw(const StoredInteraction& slot,
                                                 std::uint64_t sequence,
                                                 InteractionRecord& out) noexcept;
    [[nodiscard]] bool LoadInteraction(std::uint64_t sequence,
                                       InteractionRecord& out) const noexcept;
    [[nodiscard]] InteractionSummary
    ComputeInteractionSummaryImpl(std::size_t max_records) const noexcept;

    std::array<StoredRecord, kCapacity> m_records{};
    std::atomic<std::uint64_t> m_total_frames{0};
    std::atomic<std::uint64_t> m_over_budget_frames{0};
    std::atomic<std::uint64_t> m_frame_number{0};
    std::atomic<std::uint32_t> m_budget_us{kDefaultBudgetUs};
    std::atomic<bool> m_guard_enabled{false};
    std::atomic<std::uint32_t> m_last_active_us{0};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_last_guard_warn_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_total_active_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_total_blocking_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_async_pending_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_total_async_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_total_ops{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> m_total_bytes{};

    // Frame-thread state. Only the thread that called BeginFrame touches these.
    std::array<std::uint64_t, kSubsystemCount> m_active_ns{};
    std::array<std::uint64_t, kSubsystemCount> m_blocking_ns{};
    std::array<std::uint64_t, kSubsystemCount> m_ops{};
    std::array<std::uint64_t, kSubsystemCount> m_bytes{};
    std::uint64_t m_frame_start_ns = 0;
    std::uint64_t m_paused_ns = 0;
    std::uint64_t m_pause_start_ns = 0;
    std::uint32_t m_pause_depth = 0;
    bool m_frame_started = false;
    std::uint64_t m_guard_threshold_ns = kDefaultGuardThresholdNs;

    // Interaction tickets are opened and advanced on the frame thread; only
    // completed records enter the seqlock ring read by report/HUD callers.
    std::array<ActiveInteraction, kInteractionSlots> m_interactions{};
    std::array<StoredInteraction, kInteractionCapacity> m_interaction_records{};
    std::atomic<std::uint64_t> m_interaction_total{0};
    std::atomic<std::uint64_t> m_interaction_dropped{0};
    std::uint64_t m_interaction_generation = 0;
    std::uint32_t m_next_interaction_id = 0;
};

class ScopedTimer
{
public:
    explicit ScopedTimer(Subsystem subsystem) noexcept
        : m_subsystem(subsystem), m_start_ns(Telemetry::Instance().NowNs()),
          m_start_paused_ns(Telemetry::Instance().CurrentPausedNs())
    {
    }

    ~ScopedTimer() noexcept
    {
        Telemetry& telemetry = Telemetry::Instance();
        const std::uint64_t now_ns = telemetry.NowNs();
        std::uint64_t elapsed_ns = now_ns > m_start_ns ? now_ns - m_start_ns : 0U;
        if (telemetry.IsFrameThread())
        {
            const std::uint64_t paused_ns = telemetry.CurrentPausedNs();
            const std::uint64_t paused_delta =
                paused_ns > m_start_paused_ns ? paused_ns - m_start_paused_ns : 0U;
            elapsed_ns = elapsed_ns > paused_delta ? elapsed_ns - paused_delta : 0U;
        }
        telemetry.AddActiveNs(m_subsystem, elapsed_ns);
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
        : m_subsystem(subsystem), m_start_ns(Telemetry::Instance().NowNs())
    {
    }

    ~AsyncScopedTimer() noexcept
    {
        Telemetry::Instance().AddAsyncNs(m_subsystem, Telemetry::Instance().NowNs() - m_start_ns);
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
            Telemetry::Instance().Pause();
        }
    }

    ~PauseScope() noexcept
    {
        if (m_active)
        {
            Telemetry::Instance().Resume();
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
        : m_subsystem(subsystem), m_label(label), m_start_ns(Telemetry::Instance().NowNs()),
          m_active(active)
    {
    }

    ~BlockingScope() noexcept
    {
        if (m_active)
        {
            Telemetry::Instance().AddBlockingNs(
                m_subsystem, Telemetry::Instance().NowNs() - m_start_ns, m_label);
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

#define CORE_TELEMETRY_DETAIL2(subsystem, line)                                                    \
    ::core::ScopedTimer core_telemetry_scope_##line(subsystem)
#define CORE_TELEMETRY_DETAIL(subsystem, line) CORE_TELEMETRY_DETAIL2(subsystem, line)
#define CORE_TELEMETRY_SCOPE(subsystem) CORE_TELEMETRY_DETAIL(subsystem, __LINE__)
