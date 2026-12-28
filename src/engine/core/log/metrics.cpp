#include "engine/core/log/metrics.h"

#include "engine/core/log/log.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace core
{
namespace
{

constexpr std::uint64_t kNsPerUs = 1'000ULL;
constexpr int kMaxSeqlockAttempts = 4;
constexpr double kPercentileP50 = 0.50;
constexpr double kPercentileP95 = 0.95;
constexpr double kPercentileP99 = 0.99;
constexpr double kPercentileP999 = 0.999;

thread_local bool s_is_frame_thread = false;

constexpr std::array<const char*, kSubsystemCount> kSubsystemNames = {
    "frame", "pacing", "present", "gpu",   "texture",   "asset",
    "audio", "input",  "ui",      "state", "emulation", "mods",
};

[[nodiscard]] std::uint32_t ClampUs(std::uint64_t value) noexcept
{
    const std::uint64_t max = std::numeric_limits<std::uint32_t>::max();
    return static_cast<std::uint32_t>(value > max ? max : value);
}

[[nodiscard]] std::uint32_t ToUsValue(std::uint64_t ns) noexcept
{
    return ClampUs((ns + (kNsPerUs - 1ULL)) / kNsPerUs);
}

[[nodiscard]] std::uint32_t Percentile(const std::uint32_t* sorted, std::size_t count,
                                       double fraction) noexcept
{
    if (count == 0U)
    {
        return 0U;
    }
    const double rank = std::ceil(static_cast<double>(count) * fraction);
    std::size_t index = rank <= 1.0 ? 0U : static_cast<std::size_t>(rank) - 1U;
    if (index >= count)
    {
        index = count - 1U;
    }
    return sorted[index];
}

[[nodiscard]] const char* ReadEnvText(const char* name) noexcept
{
    const char* text = core::os::GetEnv(name);
    return text != nullptr && text[0] != '\0' ? text : nullptr;
}

[[nodiscard]] std::uint64_t ReadEnvU64(const char* name, std::uint64_t fallback) noexcept
{
    const char* text = ReadEnvText(name);
    if (text == nullptr)
    {
        return fallback;
    }
    const auto value = core::string::ParseInt<std::uint64_t>(text);
    if (!value || *value == 0ULL)
    {
        return fallback;
    }
    return *value;
}

[[nodiscard]] bool EnvFlagOn(const char* name) noexcept
{
    const char* text = ReadEnvText(name);
    if (text == nullptr)
    {
        return false;
    }
    return text[0] == '1' || text[0] == 't' || text[0] == 'T' || text[0] == 'y' || text[0] == 'Y';
}

struct StoredRecord
{
    std::atomic<std::uint32_t> seq{0};
    std::atomic<std::uint32_t> index{0};
    std::atomic<std::uint32_t> active_us{0};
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

struct MetricsState
{
    std::array<StoredRecord, Metrics::kCapacity> records{};
    std::atomic<std::uint64_t> total_frames{0};
    std::atomic<std::uint64_t> over_budget_frames{0};
    std::atomic<std::uint64_t> frame_number{0};
    std::atomic<std::uint32_t> budget_us{Metrics::kDefaultBudgetUs};
    std::atomic<bool> guard_enabled{false};
    std::atomic<std::uint32_t> last_active_us{0};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> last_guard_warn_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> total_active_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> total_blocking_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> async_pending_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> total_async_ns{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> total_ops{};
    std::array<std::atomic<std::uint64_t>, kSubsystemCount> total_bytes{};

    // Frame-thread state. Only the thread that called BeginFrame touches these.
    std::array<std::uint64_t, kSubsystemCount> active_ns{};
    std::array<std::uint64_t, kSubsystemCount> blocking_ns{};
    std::array<std::uint64_t, kSubsystemCount> ops{};
    std::array<std::uint64_t, kSubsystemCount> bytes{};
    std::uint64_t frame_start_ns = 0;
    std::uint64_t paused_ns = 0;
    std::uint64_t pause_start_ns = 0;
    std::uint32_t pause_depth = 0;
    bool frame_started = false;
    std::uint64_t guard_threshold_ns = Metrics::kDefaultGuardThresholdNs;
};

MetricsState s_state;

void ResetStoredRecords() noexcept
{
    for (auto& record : s_state.records)
    {
        record.seq.store(0U, std::memory_order_relaxed);
        record.index.store(0U, std::memory_order_relaxed);
        record.active_us.store(0U, std::memory_order_relaxed);
        record.blocking_us.store(0U, std::memory_order_relaxed);
        for (std::size_t i = 0; i < kSubsystemCount; ++i)
        {
            record.active[i].store(0U, std::memory_order_relaxed);
            record.blocking[i].store(0U, std::memory_order_relaxed);
            record.async[i].store(0U, std::memory_order_relaxed);
        }
    }
}

void ResetCounters() noexcept
{
    s_state.total_frames.store(0ULL, std::memory_order_relaxed);
    s_state.over_budget_frames.store(0ULL, std::memory_order_relaxed);
    s_state.frame_number.store(0ULL, std::memory_order_relaxed);
    s_state.last_active_us.store(0U, std::memory_order_relaxed);
    for (auto& warn : s_state.last_guard_warn_ns)
    {
        warn.store(0ULL, std::memory_order_relaxed);
    }
    for (std::size_t i = 0; i < kSubsystemCount; ++i)
    {
        s_state.total_active_ns[i].store(0ULL, std::memory_order_relaxed);
        s_state.total_blocking_ns[i].store(0ULL, std::memory_order_relaxed);
        s_state.async_pending_ns[i].store(0ULL, std::memory_order_relaxed);
        s_state.total_async_ns[i].store(0ULL, std::memory_order_relaxed);
        s_state.total_ops[i].store(0ULL, std::memory_order_relaxed);
        s_state.total_bytes[i].store(0ULL, std::memory_order_relaxed);
    }
}

void StoreRecord(const PlainRecord& record, std::uint64_t frame_number) noexcept
{
    StoredRecord& slot =
        s_state.records[static_cast<std::size_t>(frame_number % Metrics::kCapacity)];
    const std::uint32_t seq = slot.seq.load(std::memory_order_relaxed);
    slot.seq.store(seq + 1U, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    slot.index.store(record.index, std::memory_order_relaxed);
    slot.active_us.store(record.active_us, std::memory_order_relaxed);
    slot.blocking_us.store(record.blocking_us, std::memory_order_relaxed);
    for (std::size_t i = 0; i < kSubsystemCount; ++i)
    {
        slot.active[i].store(record.active[i], std::memory_order_relaxed);
        slot.blocking[i].store(record.blocking[i], std::memory_order_relaxed);
        slot.async[i].store(record.async[i], std::memory_order_relaxed);
    }
    slot.seq.store(seq + 2U, std::memory_order_release);
}

bool LoadRecord(std::uint64_t frame_number, PlainRecord& out) noexcept
{
    const StoredRecord& slot =
        s_state.records[static_cast<std::size_t>(frame_number % Metrics::kCapacity)];
    for (int attempt = 0; attempt < kMaxSeqlockAttempts; ++attempt)
    {
        const std::uint32_t seq1 = slot.seq.load(std::memory_order_acquire);
        if (seq1 == 0U)
        {
            return false;
        }
        if ((seq1 & 1U) != 0U)
        {
            continue;
        }
        const std::uint32_t index = slot.index.load(std::memory_order_relaxed);
        if (index != static_cast<std::uint32_t>(frame_number))
        {
            return false;
        }
        PlainRecord record{};
        record.index = index;
        record.active_us = slot.active_us.load(std::memory_order_relaxed);
        record.blocking_us = slot.blocking_us.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < kSubsystemCount; ++i)
        {
            record.active[i] = slot.active[i].load(std::memory_order_relaxed);
            record.blocking[i] = slot.blocking[i].load(std::memory_order_relaxed);
            record.async[i] = slot.async[i].load(std::memory_order_relaxed);
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        const std::uint32_t seq2 = slot.seq.load(std::memory_order_relaxed);
        if (seq1 == seq2)
        {
            out = record;
            return true;
        }
    }
    return false;
}

template <typename Record, typename Loader>
std::vector<Record> CollectRecentRecords(std::uint64_t total, std::size_t capacity,
                                         std::size_t max_records, Loader&& load)
{
    std::size_t wanted = total > capacity ? capacity : static_cast<std::size_t>(total);
    if (max_records > 0U && wanted > max_records)
    {
        wanted = max_records;
    }
    std::vector<Record> records;
    records.reserve(wanted);
    const std::uint64_t first = total > wanted ? total - wanted : 0U;
    for (std::uint64_t seq = first; seq < total; ++seq)
    {
        Record record{};
        if (load(seq, record))
        {
            records.push_back(record);
        }
    }
    return records;
}

} // namespace

const char* SubsystemName(Subsystem subsystem) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    return index < kSubsystemCount ? kSubsystemNames[index] : "unknown";
}

Metrics::Metrics() noexcept
{
    s_state.budget_us.store(ClampUs(ReadEnvU64("CORE_FRAME_BUDGET_US", kDefaultBudgetUs)),
                            std::memory_order_relaxed);
    s_state.guard_enabled.store(EnvFlagOn("CORE_HOTPATH_GUARD"), std::memory_order_relaxed);
    s_state.guard_threshold_ns =
        ReadEnvU64("CORE_HOTPATH_GUARD_US", Metrics::kDefaultGuardThresholdUs) * kNsPerUs;
}

Metrics& Metrics::Instance() noexcept
{
    static Metrics s_instance;
    return s_instance;
}

std::uint64_t Metrics::NowNs() noexcept
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void Metrics::BeginFrame() noexcept
{
    if (s_state.frame_started)
    {
        return;
    }
    s_is_frame_thread = true;
    s_state.frame_started = true;
    s_state.frame_start_ns = NowNs();
    s_state.paused_ns = 0;
    s_state.pause_start_ns = 0;
    s_state.pause_depth = 0;
    s_state.active_ns.fill(0);
    s_state.blocking_ns.fill(0);
    s_state.ops.fill(0);
    s_state.bytes.fill(0);
}

void Metrics::EndFrame() noexcept
{
    if (!s_state.frame_started)
    {
        return;
    }
    const std::uint64_t now = NowNs();
    if (s_state.pause_depth > 0U)
    {
        s_state.paused_ns += now > s_state.pause_start_ns ? now - s_state.pause_start_ns : 0U;
        s_state.pause_start_ns = now;
    }
    const std::uint64_t wall_ns = now > s_state.frame_start_ns ? now - s_state.frame_start_ns : 0U;
    const std::uint64_t active_ns = wall_ns > s_state.paused_ns ? wall_ns - s_state.paused_ns : 0U;
    const std::uint64_t frame_number = s_state.frame_number.load(std::memory_order_relaxed);

    PlainRecord record{};
    record.index = static_cast<std::uint32_t>(frame_number);
    record.active_us = ToUsValue(active_ns);
    std::uint64_t blocking_total_ns = 0;
    for (std::size_t i = 0; i < kSubsystemCount; ++i)
    {
        record.active[i] = ToUsValue(s_state.active_ns[i]);
        record.blocking[i] = ToUsValue(s_state.blocking_ns[i]);
        blocking_total_ns += s_state.blocking_ns[i];
        const std::uint64_t async =
            s_state.async_pending_ns[i].exchange(0, std::memory_order_acq_rel);
        record.async[i] = ToUsValue(async);
        s_state.total_active_ns[i].fetch_add(s_state.active_ns[i], std::memory_order_relaxed);
        s_state.total_blocking_ns[i].fetch_add(s_state.blocking_ns[i], std::memory_order_relaxed);
        s_state.total_async_ns[i].fetch_add(async, std::memory_order_relaxed);
        s_state.total_ops[i].fetch_add(s_state.ops[i], std::memory_order_relaxed);
        s_state.total_bytes[i].fetch_add(s_state.bytes[i], std::memory_order_relaxed);
    }
    record.blocking_us = ToUsValue(blocking_total_ns);
    StoreRecord(record, frame_number);
    s_state.frame_number.store(frame_number + 1U, std::memory_order_relaxed);
    s_state.total_frames.fetch_add(1U, std::memory_order_release);
    if (record.active_us > BudgetUs())
    {
        s_state.over_budget_frames.fetch_add(1U, std::memory_order_relaxed);
    }
    s_state.last_active_us.store(record.active_us, std::memory_order_relaxed);
    s_state.frame_started = false;
    s_state.pause_depth = 0;
    s_is_frame_thread = false;
}

void Metrics::Reset() noexcept
{
    ResetStoredRecords();
    ResetCounters();
    s_state.active_ns.fill(0ULL);
    s_state.blocking_ns.fill(0ULL);
    s_state.ops.fill(0ULL);
    s_state.bytes.fill(0ULL);
    s_state.frame_start_ns = 0ULL;
    s_state.paused_ns = 0ULL;
    s_state.pause_start_ns = 0ULL;
    s_state.pause_depth = 0U;
    s_state.frame_started = false;
}

void Metrics::Pause() noexcept
{
    if (!s_state.frame_started)
    {
        return;
    }
    if (s_state.pause_depth == 0U)
    {
        s_state.pause_start_ns = NowNs();
    }
    ++s_state.pause_depth;
}

void Metrics::Resume() noexcept
{
    if (!s_state.frame_started || s_state.pause_depth == 0U)
    {
        return;
    }
    --s_state.pause_depth;
    if (s_state.pause_depth == 0U)
    {
        const std::uint64_t now = NowNs();
        if (now > s_state.pause_start_ns)
        {
            s_state.paused_ns += now - s_state.pause_start_ns;
        }
    }
}

bool Metrics::IsPaused() const noexcept
{
    return s_state.pause_depth > 0U;
}

bool Metrics::IsFrameThread() const noexcept
{
    return s_is_frame_thread && s_state.frame_started;
}

std::uint64_t Metrics::CurrentFrameActiveNs() const noexcept
{
    if (!s_is_frame_thread || !s_state.frame_started)
    {
        return 0U;
    }
    const std::uint64_t now = NowNs();
    const std::uint64_t wall = now > s_state.frame_start_ns ? now - s_state.frame_start_ns : 0U;
    std::uint64_t paused = s_state.paused_ns;
    if (s_state.pause_depth > 0U && now > s_state.pause_start_ns)
    {
        paused += now - s_state.pause_start_ns;
    }
    return wall > paused ? wall - paused : 0U;
}

std::uint64_t Metrics::CurrentPausedNs() const noexcept
{
    if (!s_is_frame_thread || !s_state.frame_started)
    {
        return 0U;
    }
    std::uint64_t paused = s_state.paused_ns;
    if (s_state.pause_depth > 0U)
    {
        const std::uint64_t now = NowNs();
        if (now > s_state.pause_start_ns)
        {
            paused += now - s_state.pause_start_ns;
        }
    }
    return paused;
}

std::uint64_t Metrics::RemainingBudgetNs() const noexcept
{
    const std::uint64_t budget_ns = static_cast<std::uint64_t>(BudgetUs()) * kNsPerUs;
    const std::uint64_t active_ns = CurrentFrameActiveNs();
    return active_ns < budget_ns ? budget_ns - active_ns : 0U;
}

bool Metrics::OverBudget() const noexcept
{
    return IsFrameThread() &&
           CurrentFrameActiveNs() > static_cast<std::uint64_t>(BudgetUs()) * kNsPerUs;
}

void Metrics::AddActiveNs(Subsystem subsystem, std::uint64_t ns) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    if (index >= kSubsystemCount)
    {
        return;
    }
    if (s_is_frame_thread)
    {
        if (s_state.frame_started)
        {
            s_state.active_ns[index] += ns;
        }
        return;
    }
    s_state.async_pending_ns[index].fetch_add(ns, std::memory_order_relaxed);
}

void Metrics::AddAsyncNs(Subsystem subsystem, std::uint64_t ns) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    if (index >= kSubsystemCount)
    {
        return;
    }
    s_state.async_pending_ns[index].fetch_add(ns, std::memory_order_relaxed);
}

void Metrics::AddBlockingNs(Subsystem subsystem, std::uint64_t ns, const char* label) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    if (!s_is_frame_thread || !s_state.frame_started || index >= kSubsystemCount)
    {
        return;
    }
    s_state.blocking_ns[index] += ns;
    if (HotPathGuard() && ns >= s_state.guard_threshold_ns)
    {
        const std::uint64_t now = NowNs();
        constexpr std::uint64_t kWarnIntervalNs = 1'000'000'000ULL;
        std::uint64_t last = s_state.last_guard_warn_ns[index].load(std::memory_order_relaxed);
        if (now - last >= kWarnIntervalNs &&
            s_state.last_guard_warn_ns[index].compare_exchange_strong(last, now,
                                                                      std::memory_order_relaxed))
        {
            const char* what = label != nullptr ? label : "wait";
            Log::Warn("metrics", "hot-path block subsystem={} label={} us={}",
                      SubsystemName(subsystem), what, ToUsValue(ns));
        }
    }
}

namespace
{
void RecordSubsystemCounter(Subsystem subsystem, std::uint64_t count,
                            std::array<std::atomic<std::uint64_t>, kSubsystemCount>& totals,
                            std::array<std::uint64_t, kSubsystemCount>& frame_counts) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    if (index >= kSubsystemCount)
    {
        return;
    }
    totals[index].fetch_add(count, std::memory_order_relaxed);
    if (s_is_frame_thread && s_state.frame_started)
    {
        frame_counts[index] += count;
    }
}
} // namespace

void Metrics::AddOps(Subsystem subsystem, std::uint64_t count) noexcept
{
    RecordSubsystemCounter(subsystem, count, s_state.total_ops, s_state.ops);
}

void Metrics::AddBytes(Subsystem subsystem, std::uint64_t count) noexcept
{
    RecordSubsystemCounter(subsystem, count, s_state.total_bytes, s_state.bytes);
}

void Metrics::SetBudgetUs(std::uint32_t budget_us) noexcept
{
    s_state.budget_us.store(budget_us, std::memory_order_relaxed);
}

std::uint32_t Metrics::BudgetUs() const noexcept
{
    return s_state.budget_us.load(std::memory_order_relaxed);
}

void Metrics::SetHotPathGuard(bool enabled) noexcept
{
    s_state.guard_enabled.store(enabled, std::memory_order_relaxed);
}

bool Metrics::HotPathGuard() const noexcept
{
    return s_state.guard_enabled.load(std::memory_order_relaxed);
}

std::uint32_t Metrics::LastActiveUs() const noexcept
{
    return s_state.last_active_us.load(std::memory_order_relaxed);
}

FrameMetrics Metrics::LastFrame() const noexcept
{
    FrameMetrics out{};
    const std::uint64_t total = s_state.total_frames.load(std::memory_order_acquire);
    if (total == 0U)
    {
        return out;
    }
    PlainRecord record{};
    if (!LoadRecord(total - 1U, record))
    {
        return out;
    }
    out.valid = true;
    out.index = record.index;
    out.active_us = record.active_us;
    out.blocking_us = record.blocking_us;
    out.active_us_by_subsystem = record.active;
    out.blocking_us_by_subsystem = record.blocking;
    out.async_us_by_subsystem = record.async;
    return out;
}

FrameSummary Metrics::ComputeSummary(std::size_t max_frames) const noexcept
{
    FrameSummary summary{};
    summary.budget_us = BudgetUs();
    const std::uint64_t total = s_state.total_frames.load(std::memory_order_acquire);
    summary.total_frames = total;
    summary.over_budget_frames = s_state.over_budget_frames.load(std::memory_order_relaxed);
    const auto records = CollectRecentRecords<PlainRecord>(total, kCapacity, max_frames,
                                                           [](std::uint64_t frame, PlainRecord& out)
                                                           { return LoadRecord(frame, out); });
    const std::size_t count = records.size();
    summary.count = static_cast<std::uint32_t>(count);
    if (count == 0U)
    {
        return summary;
    }
    std::vector<std::uint32_t> active(count);
    std::vector<std::uint32_t> blocking(count);
    std::uint64_t active_sum = 0ULL;
    for (std::size_t i = 0; i < count; ++i)
    {
        active[i] = records[i].active_us;
        blocking[i] = records[i].blocking_us;
        active_sum += records[i].active_us;
    }
    std::ranges::sort(active);
    std::ranges::sort(blocking);
    summary.avg_us = static_cast<std::uint32_t>(active_sum / count);
    summary.p50_us = Percentile(active.data(), count, kPercentileP50);
    summary.p95_us = Percentile(active.data(), count, kPercentileP95);
    summary.p99_us = Percentile(active.data(), count, kPercentileP99);
    summary.p999_us = Percentile(active.data(), count, kPercentileP999);
    summary.max_us = active.back();
    summary.blocking_p99_us = Percentile(blocking.data(), count, kPercentileP99);
    summary.blocking_max_us = blocking.back();

    for (std::size_t subsystem = 0; subsystem < kSubsystemCount; ++subsystem)
    {
        SubsystemSummary& out = summary.subsystems[subsystem];
        for (std::size_t i = 0; i < count; ++i)
        {
            active[i] = records[i].active[subsystem];
            blocking[i] = records[i].blocking[subsystem];
        }
        std::ranges::sort(active);
        std::ranges::sort(blocking);
        out.active_p50_us = Percentile(active.data(), count, kPercentileP50);
        out.active_p95_us = Percentile(active.data(), count, kPercentileP95);
        out.active_p99_us = Percentile(active.data(), count, kPercentileP99);
        out.active_p999_us = Percentile(active.data(), count, kPercentileP999);
        out.active_max_us = active.back();
        out.blocking_p99_us = Percentile(blocking.data(), count, kPercentileP99);
        out.blocking_max_us = blocking.back();
        out.blocking_total_us =
            s_state.total_blocking_ns[subsystem].load(std::memory_order_relaxed) / kNsPerUs;
        out.active_total_us =
            s_state.total_active_ns[subsystem].load(std::memory_order_relaxed) / kNsPerUs;
        out.async_total_us =
            s_state.total_async_ns[subsystem].load(std::memory_order_relaxed) / kNsPerUs;
        out.ops = s_state.total_ops[subsystem].load(std::memory_order_relaxed);
        out.bytes = s_state.total_bytes[subsystem].load(std::memory_order_relaxed);
    }
    return summary;
}

} // namespace core
