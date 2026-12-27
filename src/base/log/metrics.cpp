#include "base/log/metrics.h"

#include "base/log/log.h"
#include "base/os/os.h"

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
constexpr std::uint64_t kSlotBits = 8U;
constexpr std::uint64_t kSlotMask = (1ULL << kSlotBits) - 1ULL;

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

[[nodiscard]] std::uint64_t ElapsedNs(std::uint64_t later, std::uint64_t earlier) noexcept
{
    return later > earlier ? later - earlier : 0ULL;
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

[[nodiscard]] InteractionDistribution
MakeDistribution(const std::vector<std::uint32_t>& values) noexcept
{
    InteractionDistribution out{};
    if (values.empty())
    {
        return out;
    }
    const std::uint32_t* data = values.data();
    const std::size_t count = values.size();
    out.p50 = Percentile(data, count, kPercentileP50);
    out.p95 = Percentile(data, count, kPercentileP95);
    out.p99 = Percentile(data, count, kPercentileP99);
    out.p999 = Percentile(data, count, kPercentileP999);
    out.max = data[count - 1U];
    return out;
}

void FillInteractionDistributions(const std::vector<InteractionRecord>& records,
                                  InteractionSummary& summary) noexcept
{
    std::vector<std::uint32_t> values;
    values.reserve(records.size());
    const auto fill = [&](const auto& getter, InteractionDistribution& out) noexcept
    {
        values.clear();
        for (const InteractionRecord& record : records)
        {
            values.push_back(getter(record));
        }
        std::ranges::sort(values);
        out = MakeDistribution(values);
    };
    fill([](const InteractionRecord& record) { return record.total_us; }, summary.total_us);
    fill([](const InteractionRecord& record) { return record.queued_us; }, summary.queued_us);
    fill([](const InteractionRecord& record) { return record.mapping_us; }, summary.mapping_us);
    fill([](const InteractionRecord& record) { return record.tick_wait_us; }, summary.tick_wait_us);
    fill([](const InteractionRecord& record) { return record.simulation_us; },
         summary.simulation_us);
    fill([](const InteractionRecord& record) { return record.present_wait_us; },
         summary.present_wait_us);
    fill([](const InteractionRecord& record) { return record.total_frames; }, summary.total_frames);
    fill([](const InteractionRecord& record) { return record.tick_wait_frames; },
         summary.tick_wait_frames);
    fill([](const InteractionRecord& record) { return record.present_wait_frames; },
         summary.present_wait_frames);
}

void FillInteractionDerived(InteractionRecord& record) noexcept
{
    record.queued_us = ToUsValue(ElapsedNs(record.observed_ns, record.source_ns));
    record.mapping_us = ToUsValue(ElapsedNs(record.mapped_ns, record.observed_ns));
    record.tick_wait_us = ToUsValue(ElapsedNs(record.consumed_ns, record.mapped_ns));
    record.simulation_us = ToUsValue(ElapsedNs(record.simulated_ns, record.consumed_ns));
    record.present_wait_us = ToUsValue(ElapsedNs(record.presented_ns, record.simulated_ns));
    record.total_us = ToUsValue(ElapsedNs(record.presented_ns, record.source_ns));
    record.total_frames =
        static_cast<std::uint32_t>(ElapsedNs(record.presented_frame, record.start_frame));
    record.tick_wait_frames =
        static_cast<std::uint32_t>(ElapsedNs(record.consumed_frame, record.mapped_frame));
    record.present_wait_frames =
        static_cast<std::uint32_t>(ElapsedNs(record.presented_frame, record.simulated_frame));
}

[[nodiscard]] const char* ReadEnvText(const char* name) noexcept
{
    const char* text = core::GetEnv(name);
    return text != nullptr && text[0] != '\0' ? text : nullptr;
}

[[nodiscard]] std::uint64_t ReadEnvU64(const char* name, std::uint64_t fallback) noexcept
{
    const char* text = ReadEnvText(name);
    if (text == nullptr)
    {
        return fallback;
    }
    char* end = nullptr;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value == 0UL)
    {
        return fallback;
    }
    return static_cast<std::uint64_t>(value);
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

    // Interaction tickets are opened and advanced on the frame thread; only
    // completed records enter the seqlock ring read by report/HUD callers.
    std::array<ActiveInteraction, Metrics::kInteractionSlots> interactions{};
    std::array<StoredInteraction, Metrics::kInteractionCapacity> interaction_records{};
    std::atomic<std::uint64_t> interaction_total{0};
    std::atomic<std::uint64_t> interaction_dropped{0};
    std::uint64_t interaction_generation = 0;
    std::uint32_t next_interaction_id = 0;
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
    for (auto& record : s_state.interaction_records)
    {
        record.seq.store(0U, std::memory_order_relaxed);
        record.index.store(0ULL, std::memory_order_relaxed);
    }
    s_state.interactions = {};
}

void ResetCounters() noexcept
{
    s_state.interaction_total.store(0ULL, std::memory_order_relaxed);
    s_state.interaction_dropped.store(0ULL, std::memory_order_relaxed);
    s_state.interaction_generation = 0ULL;
    s_state.next_interaction_id = 0U;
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

ActiveInteraction* FindInteraction(InteractionToken token) noexcept
{
    const std::uint64_t encoded = token & kSlotMask;
    if (token == 0U || encoded == 0U)
    {
        return nullptr;
    }
    const auto slot_index = static_cast<std::size_t>(encoded - 1ULL);
    if (slot_index >= Metrics::kInteractionSlots)
    {
        return nullptr;
    }
    ActiveInteraction& slot = s_state.interactions[slot_index];
    return slot.active && slot.token == token ? &slot : nullptr;
}

void StoreInteraction(const ActiveInteraction& interaction, std::uint64_t presented_ns,
                      std::uint64_t sequence) noexcept
{
    StoredInteraction& slot = s_state.interaction_records[static_cast<std::size_t>(
        sequence % Metrics::kInteractionCapacity)];
    const std::uint32_t seq = slot.seq.load(std::memory_order_relaxed);
    slot.seq.store(seq + 1U, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    slot.index.store(sequence, std::memory_order_relaxed);
    slot.id.store(interaction.id, std::memory_order_relaxed);
    slot.source_ns.store(interaction.source_ns, std::memory_order_relaxed);
    slot.observed_ns.store(interaction.observed_ns, std::memory_order_relaxed);
    slot.mapped_ns.store(interaction.mapped_ns, std::memory_order_relaxed);
    slot.consumed_ns.store(interaction.consumed_ns, std::memory_order_relaxed);
    slot.simulated_ns.store(interaction.simulated_ns, std::memory_order_relaxed);
    slot.presented_ns.store(presented_ns, std::memory_order_relaxed);
    slot.start_frame.store(interaction.start_frame, std::memory_order_relaxed);
    slot.mapped_frame.store(interaction.mapped_frame, std::memory_order_relaxed);
    slot.consumed_frame.store(interaction.consumed_frame, std::memory_order_relaxed);
    slot.simulated_frame.store(interaction.simulated_frame, std::memory_order_relaxed);
    slot.presented_frame.store(s_state.frame_number.load(std::memory_order_relaxed),
                               std::memory_order_relaxed);
    slot.seq.store(seq + 2U, std::memory_order_release);
}

bool ReadInteractionRaw(const StoredInteraction& slot, std::uint64_t sequence,
                        InteractionRecord& out) noexcept
{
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
        if (slot.index.load(std::memory_order_relaxed) != sequence)
        {
            return false;
        }
        InteractionRecord record{};
        record.valid = true;
        record.id = slot.id.load(std::memory_order_relaxed);
        record.source_ns = slot.source_ns.load(std::memory_order_relaxed);
        record.observed_ns = slot.observed_ns.load(std::memory_order_relaxed);
        record.mapped_ns = slot.mapped_ns.load(std::memory_order_relaxed);
        record.consumed_ns = slot.consumed_ns.load(std::memory_order_relaxed);
        record.simulated_ns = slot.simulated_ns.load(std::memory_order_relaxed);
        record.presented_ns = slot.presented_ns.load(std::memory_order_relaxed);
        record.start_frame = slot.start_frame.load(std::memory_order_relaxed);
        record.mapped_frame = slot.mapped_frame.load(std::memory_order_relaxed);
        record.consumed_frame = slot.consumed_frame.load(std::memory_order_relaxed);
        record.simulated_frame = slot.simulated_frame.load(std::memory_order_relaxed);
        record.presented_frame = slot.presented_frame.load(std::memory_order_relaxed);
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

bool LoadInteraction(std::uint64_t sequence, InteractionRecord& out) noexcept
{
    const StoredInteraction& slot = s_state.interaction_records[static_cast<std::size_t>(
        sequence % Metrics::kInteractionCapacity)];
    InteractionRecord record{};
    if (!ReadInteractionRaw(slot, sequence, record))
    {
        return false;
    }
    FillInteractionDerived(record);
    out = record;
    return true;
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

void Metrics::AddOps(Subsystem subsystem, std::uint64_t count) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    if (index >= kSubsystemCount)
    {
        return;
    }
    s_state.total_ops[index].fetch_add(count, std::memory_order_relaxed);
    if (s_is_frame_thread && s_state.frame_started)
    {
        s_state.ops[index] += count;
    }
}

void Metrics::AddBytes(Subsystem subsystem, std::uint64_t count) noexcept
{
    const auto index = static_cast<std::size_t>(subsystem);
    if (index >= kSubsystemCount)
    {
        return;
    }
    s_state.total_bytes[index].fetch_add(count, std::memory_order_relaxed);
    if (s_is_frame_thread && s_state.frame_started)
    {
        s_state.bytes[index] += count;
    }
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

InteractionToken Metrics::BeginInteraction(std::uint64_t source_timestamp_ns) noexcept
{
    const std::uint64_t now = NowNs();
    std::uint64_t source = source_timestamp_ns;
    if (source == 0U || source > now)
    {
        source = now;
    }
    std::size_t slot_index = kInteractionSlots;
    for (std::size_t i = 0; i < kInteractionSlots; ++i)
    {
        if (!s_state.interactions[i].active)
        {
            slot_index = i;
            break;
        }
    }
    if (slot_index == kInteractionSlots)
    {
        slot_index = 0;
        std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t i = 0; i < kInteractionSlots; ++i)
        {
            if (s_state.interactions[i].observed_ns < oldest)
            {
                oldest = s_state.interactions[i].observed_ns;
                slot_index = i;
            }
        }
        s_state.interaction_dropped.fetch_add(1U, std::memory_order_relaxed);
    }
    ++s_state.interaction_generation;
    const std::uint64_t token = (s_state.interaction_generation << kSlotBits) |
                                (static_cast<std::uint64_t>(slot_index) + 1ULL);
    ActiveInteraction& slot = s_state.interactions[slot_index];
    slot = {};
    slot.active = true;
    slot.token = token;
    slot.id = ++s_state.next_interaction_id;
    if (slot.id == 0U)
    {
        slot.id = ++s_state.next_interaction_id;
    }
    slot.source_ns = source;
    slot.observed_ns = now;
    slot.start_frame = s_state.frame_number.load(std::memory_order_relaxed);
    return slot.token;
}

bool Metrics::MarkInteractionMapped(InteractionToken token) noexcept
{
    ActiveInteraction* slot = FindInteraction(token);
    if (slot == nullptr || slot->mapped_ns != 0U)
    {
        return false;
    }
    const std::uint64_t now = std::max(NowNs(), slot->observed_ns);
    slot->mapped_ns = now;
    slot->mapped_frame = s_state.frame_number.load(std::memory_order_relaxed);
    return true;
}

bool Metrics::MarkInteractionConsumed(InteractionToken token) noexcept
{
    ActiveInteraction* slot = FindInteraction(token);
    if (slot == nullptr || slot->consumed_ns != 0U)
    {
        return false;
    }
    if (slot->mapped_ns == 0U)
    {
        slot->mapped_ns = slot->observed_ns;
        slot->mapped_frame = slot->start_frame;
    }
    const std::uint64_t now = std::max(NowNs(), slot->mapped_ns);
    slot->consumed_ns = now;
    slot->consumed_frame = s_state.frame_number.load(std::memory_order_relaxed);
    return true;
}

bool Metrics::MarkInteractionSimulated(InteractionToken token) noexcept
{
    ActiveInteraction* slot = FindInteraction(token);
    if (slot == nullptr || slot->simulated_ns != 0U)
    {
        return false;
    }
    if (slot->mapped_ns == 0U)
    {
        slot->mapped_ns = slot->observed_ns;
        slot->mapped_frame = slot->start_frame;
    }
    if (slot->consumed_ns == 0U)
    {
        slot->consumed_ns = slot->mapped_ns;
        slot->consumed_frame = slot->mapped_frame;
    }
    const std::uint64_t now = std::max(NowNs(), slot->consumed_ns);
    slot->simulated_ns = now;
    slot->simulated_frame = s_state.frame_number.load(std::memory_order_relaxed);
    return true;
}

bool Metrics::MarkInteractionPresented(InteractionToken token) noexcept
{
    ActiveInteraction* slot = FindInteraction(token);
    if (slot == nullptr)
    {
        return false;
    }
    if (slot->mapped_ns == 0U)
    {
        slot->mapped_ns = slot->observed_ns;
        slot->mapped_frame = slot->start_frame;
    }
    if (slot->consumed_ns == 0U)
    {
        slot->consumed_ns = slot->mapped_ns;
        slot->consumed_frame = slot->mapped_frame;
    }
    if (slot->simulated_ns == 0U)
    {
        slot->simulated_ns = slot->consumed_ns;
        slot->simulated_frame = slot->consumed_frame;
    }
    const std::uint64_t presented_ns = std::max(NowNs(), slot->simulated_ns);
    const std::uint64_t sequence = s_state.interaction_total.load(std::memory_order_relaxed);
    StoreInteraction(*slot, presented_ns, sequence);
    slot->active = false;
    slot->token = 0;
    s_state.interaction_total.store(sequence + 1ULL, std::memory_order_release);
    return true;
}

InteractionRecord Metrics::LastInteraction() const noexcept
{
    InteractionRecord out{};
    const std::uint64_t total = s_state.interaction_total.load(std::memory_order_acquire);
    if (total == 0U)
    {
        return out;
    }
    if (!LoadInteraction(total - 1ULL, out))
    {
        return InteractionRecord{};
    }
    return out;
}

InteractionSummary Metrics::ComputeInteractionSummary(std::size_t max_records) const noexcept
{
    InteractionSummary summary{};
    const std::uint64_t total = s_state.interaction_total.load(std::memory_order_acquire);
    summary.total_interactions = total;
    summary.dropped = s_state.interaction_dropped.load(std::memory_order_relaxed);
    const auto records = CollectRecentRecords<InteractionRecord>(
        total, kInteractionCapacity, max_records,
        [](std::uint64_t seq, InteractionRecord& out) { return LoadInteraction(seq, out); });
    summary.count = static_cast<std::uint32_t>(records.size());
    if (records.empty())
    {
        return summary;
    }
    FillInteractionDistributions(records, summary);
    return summary;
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
