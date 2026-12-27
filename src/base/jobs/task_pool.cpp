#include "base/jobs/task_pool.h"

#include "base/fs/fs.h"
#include "base/os/os.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__)
  #include <cstdio>
  #include <limits>
  #include <sched.h>
#endif

namespace core::jobs
{
namespace
{

constexpr std::size_t kMaxDefaultWorkers = 8U;
constexpr std::size_t kMinQueueCapacity = 2U;
constexpr std::size_t kMinDequeCapacity = 64U;
constexpr std::size_t kMinJobPoolCapacity = 4096U;
constexpr std::size_t kJobPoolQueueMultiplier = 4U;
constexpr std::size_t kExternalWorkerIndex = static_cast<std::size_t>(-1);
constexpr std::uint32_t kRngSeedBase = 0x9E3779B9U;
constexpr std::uint32_t kXorShiftA = 13U;
constexpr std::uint32_t kXorShiftB = 17U;
constexpr std::uint32_t kXorShiftC = 5U;
constexpr std::uint32_t kWaitSpinBudget = 4U;

enum class PoolState : std::uint8_t
{
    Running = 0,
    ShuttingDown = 1,
    Stopped = 2,
};

struct JobNode
{
    TaskPool::Task task{};
    TaskCounter* raw_counter = nullptr;
    std::shared_ptr<TaskCounter> owned_counter;
};

struct Cell
{
    std::atomic<std::size_t> sequence{0};
    JobNode* job = nullptr;
};

class BoundedQueue
{
public:
    explicit BoundedQueue(std::size_t requested_capacity)
    {
        const std::size_t capacity =
            std::bit_ceil(std::max<std::size_t>(requested_capacity, kMinQueueCapacity));
        m_cells = std::make_unique<Cell[]>(capacity);
        m_mask = capacity - 1U;
        for (std::size_t i = 0; i < capacity; ++i)
        {
            m_cells[i].sequence.store(i, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] bool Enqueue(JobNode* job) noexcept
    {
        std::size_t pos = m_enqueue_pos.load(std::memory_order_relaxed);
        for (;;)
        {
            Cell& cell = m_cells[pos & m_mask];
            const std::size_t seq = cell.sequence.load(std::memory_order_acquire);
            const std::intptr_t diff =
                static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos);
            if (diff == 0)
            {
                if (m_enqueue_pos.compare_exchange_weak(pos, pos + 1U, std::memory_order_relaxed))
                {
                    cell.job = job;
                    cell.sequence.store(pos + 1U, std::memory_order_release);
                    return true;
                }
            }
            else if (diff < 0)
            {
                return false;
            }
            else
            {
                pos = m_enqueue_pos.load(std::memory_order_relaxed);
            }
        }
    }

    [[nodiscard]] bool Dequeue(JobNode*& out) noexcept
    {
        std::size_t pos = m_dequeue_pos.load(std::memory_order_relaxed);
        for (;;)
        {
            Cell& cell = m_cells[pos & m_mask];
            const std::size_t seq = cell.sequence.load(std::memory_order_acquire);
            const std::intptr_t diff =
                static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos + 1U);
            if (diff == 0)
            {
                if (m_dequeue_pos.compare_exchange_weak(pos, pos + 1U, std::memory_order_acq_rel,
                                                        std::memory_order_relaxed))
                {
                    out = cell.job;
                    cell.job = nullptr;
                    cell.sequence.store(pos + m_mask + 1U, std::memory_order_release);
                    return true;
                }
            }
            else if (diff < 0)
            {
                return false;
            }
            else
            {
                pos = m_dequeue_pos.load(std::memory_order_relaxed);
            }
        }
    }

    [[nodiscard]] std::size_t Capacity() const noexcept { return m_mask + 1U; }

private:
    std::unique_ptr<Cell[]> m_cells;
    std::size_t m_mask = 0;
    alignas(kCacheLineBytes) std::atomic<std::size_t> m_enqueue_pos{0};
    alignas(kCacheLineBytes) std::atomic<std::size_t> m_dequeue_pos{0};
};

class WorkStealingDeque
{
public:
    explicit WorkStealingDeque(std::size_t initial_capacity)
    {
        const std::size_t cap =
            std::bit_ceil(std::max<std::size_t>(initial_capacity, kMinDequeCapacity));
        auto buf = std::make_unique<RingBuffer>(cap);
        m_buffer.store(buf.get(), std::memory_order_relaxed);
        m_retired.push_back(std::move(buf));
    }

    ~WorkStealingDeque() = default;

    WorkStealingDeque(const WorkStealingDeque&) = delete;
    WorkStealingDeque& operator=(const WorkStealingDeque&) = delete;

    void Push(JobNode* job) noexcept
    {
        const std::int64_t b = m_bottom.load(std::memory_order_relaxed);
        const std::int64_t t = m_top.load(std::memory_order_acquire);
        RingBuffer* buf = m_buffer.load(std::memory_order_relaxed);
        if (b - t >= static_cast<std::int64_t>(buf->capacity))
        {
            buf = Grow(buf, t, b);
        }
        buf->Store(b, job);
        m_bottom.store(b + 1, std::memory_order_release);
    }

    [[nodiscard]] JobNode* Pop() noexcept
    {
        const std::int64_t b = m_bottom.load(std::memory_order_relaxed) - 1;
        RingBuffer* buf = m_buffer.load(std::memory_order_relaxed);
        m_bottom.store(b, std::memory_order_seq_cst);
        std::int64_t t = m_top.load(std::memory_order_seq_cst);
        if (t > b)
        {
            m_bottom.store(b + 1, std::memory_order_relaxed);
            return nullptr;
        }
        JobNode* job = buf->Load(b);
        if (t == b)
        {
            if (!m_top.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst,
                                               std::memory_order_relaxed))
            {
                job = nullptr;
            }
            m_bottom.store(b + 1, std::memory_order_relaxed);
        }
        return job;
    }

    [[nodiscard]] JobNode* Steal() noexcept
    {
        std::int64_t t = m_top.load(std::memory_order_seq_cst);
        const std::int64_t b = m_bottom.load(std::memory_order_seq_cst);
        if (t >= b)
        {
            return nullptr;
        }
        RingBuffer* buf = m_buffer.load(std::memory_order_acquire);
        JobNode* job = buf->Load(t);
        if (!m_top.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst,
                                           std::memory_order_relaxed))
        {
            return nullptr;
        }
        return job;
    }

private:
    struct RingBuffer
    {
        std::size_t capacity = 0U;
        std::size_t mask = 0U;
        std::unique_ptr<std::atomic<JobNode*>[]> slots;

        explicit RingBuffer(std::size_t cap)
            : capacity(cap), mask(cap - 1U), slots(std::make_unique<std::atomic<JobNode*>[]>(cap))
        {
            for (std::size_t i = 0U; i < cap; ++i)
            {
                slots[i].store(nullptr, std::memory_order_relaxed);
            }
        }

        void Store(std::int64_t index, JobNode* job) const noexcept
        {
            slots[static_cast<std::size_t>(index) & mask].store(job, std::memory_order_relaxed);
        }

        [[nodiscard]] JobNode* Load(std::int64_t index) const noexcept
        {
            return slots[static_cast<std::size_t>(index) & mask].load(std::memory_order_relaxed);
        }
    };

    [[nodiscard]] RingBuffer* Grow(RingBuffer* old_buf, std::int64_t top,
                                   std::int64_t bottom) noexcept
    {
        auto next = std::make_unique<RingBuffer>(old_buf->capacity * 2U);
        for (std::int64_t i = top; i < bottom; ++i)
        {
            next->Store(i, old_buf->Load(i));
        }
        RingBuffer* raw = next.get();
        m_retired.push_back(std::move(next));
        m_buffer.store(raw, std::memory_order_release);
        return raw;
    }

    alignas(kCacheLineBytes) std::atomic<std::int64_t> m_top{0};
    alignas(kCacheLineBytes) std::atomic<std::int64_t> m_bottom{0};
    alignas(kCacheLineBytes) std::atomic<RingBuffer*> m_buffer{nullptr};
    std::vector<std::unique_ptr<RingBuffer>> m_retired;
};

std::atomic<bool> s_shared_pool_initialized{false};

std::uint32_t NextVictimSeed(std::uint32_t& state) noexcept
{
    if (state == 0U)
    {
        state = kRngSeedBase;
    }
    state ^= state << kXorShiftA;
    state ^= state >> kXorShiftB;
    state ^= state << kXorShiftC;
    return state;
}

std::size_t ComputeJobPoolCapacity(std::size_t capacity_per_queue) noexcept
{
    const std::size_t normalized =
        std::bit_ceil(std::max<std::size_t>(capacity_per_queue, kMinQueueCapacity));
    return std::bit_ceil(
        std::max<std::size_t>(normalized * kJobPoolQueueMultiplier, kMinJobPoolCapacity));
}

void CompleteDroppedJob(TaskCounter* counter) noexcept
{
    if (counter != nullptr)
    {
        counter->Done(1U);
    }
}

unsigned int AvailableHardwareThreads() noexcept
{
    unsigned int count = std::thread::hardware_concurrency();
#if defined(__linux__)
    cpu_set_t mask{};
    CPU_ZERO(&mask);
    if (sched_getaffinity(0, sizeof(mask), &mask) == 0)
    {
        const int aff = CPU_COUNT(&mask);
        if (aff > 0)
        {
            count = static_cast<unsigned int>(aff);
        }
    }
    // Honor cgroup v2 CPU bandwidth quota when set (e.g. "200000 100000" -> 2 CPUs).
    if (const core::memory::UniqueFile f = core::OpenFile("/sys/fs/cgroup/cpu.max", "r"); f)
    {
        unsigned long long quota = 0ULL;
        unsigned long long period = 0ULL;
        const int parsed = std::fscanf(f.get(), "%llu %llu", &quota, &period);
        if (parsed == 2 && quota > 0ULL && period > 0ULL)
        {
            const unsigned long long max_q = std::numeric_limits<unsigned long long>::max();
            const unsigned long long rounded = quota <= max_q - (period - 1ULL)
                                                   ? (quota + period - 1ULL) / period
                                                   : quota / period;
            const unsigned long long clamped = std::max<unsigned long long>(1ULL, rounded);
            const unsigned int cgroup_cpus = clamped > std::numeric_limits<unsigned int>::max()
                                                 ? std::numeric_limits<unsigned int>::max()
                                                 : static_cast<unsigned int>(clamped);
            count = count > 0U ? std::min(count, cgroup_cpus) : cgroup_cpus;
        }
    }
#endif
    return count;
}

} // namespace

struct TaskPool::Impl
{
    struct WorkerSlot
    {
        Impl* pool = nullptr;
        std::size_t index = kExternalWorkerIndex;
        std::uint32_t rng = kRngSeedBase;
    };

    static WorkerSlot& CurrentSlot() noexcept
    {
        thread_local WorkerSlot s_slot{};
        return s_slot;
    }

    Impl(std::size_t worker_count, std::size_t capacity_per_queue)
        : job_slots(std::make_unique<JobNode[]>(ComputeJobPoolCapacity(capacity_per_queue))),
          free_jobs(ComputeJobPoolCapacity(capacity_per_queue)), high(capacity_per_queue),
          normal(capacity_per_queue)
    {
        const std::size_t pool_capacity = free_jobs.Capacity();
        for (std::size_t i = 0U; i < pool_capacity; ++i)
        {
            (void)free_jobs.Enqueue(&job_slots[i]);
        }
        if (worker_count == 0U)
        {
            const unsigned int hardware = AvailableHardwareThreads();
            const std::size_t available =
                hardware > 1U ? static_cast<std::size_t>(hardware - 1U) : 1U;
            worker_count = std::clamp<std::size_t>(available > 2U ? available - 1U : 1U, 1U,
                                                   kMaxDefaultWorkers);
        }
        deques.reserve(worker_count);
        for (std::size_t i = 0; i < worker_count; ++i)
        {
            deques.push_back(std::make_unique<WorkStealingDeque>(kMinDequeCapacity));
        }
        workers.reserve(worker_count);
        for (std::size_t i = 0; i < worker_count; ++i)
        {
            workers.emplace_back([this, i] { WorkerLoop(i); });
        }
    }

    [[nodiscard]] bool IsShutdown() const noexcept
    {
        return state.load(std::memory_order_acquire) != PoolState::Running;
    }

    [[nodiscard]] JobNode* AcquireJobNode() noexcept
    {
        JobNode* job = nullptr;
        return free_jobs.Dequeue(job) ? job : nullptr;
    }

    void ReleaseJobNode(JobNode* job) noexcept
    {
        if (job == nullptr)
        {
            return;
        }
        job->task = {};
        job->raw_counter = nullptr;
        job->owned_counter.reset();
        (void)free_jobs.Enqueue(job);
    }

    [[nodiscard]] bool SubmitNode(JobNode* job, TaskPriority priority) noexcept
    {
        active_submits.fetch_add(1U, std::memory_order_acq_rel);
        if (state.load(std::memory_order_acquire) != PoolState::Running)
        {
            active_submits.fetch_sub(1U, std::memory_order_acq_rel);
            TaskCounter* counter = job->raw_counter;
            std::shared_ptr<TaskCounter> owned = std::move(job->owned_counter);
            ReleaseJobNode(job);
            CompleteDroppedJob(counter);
            return false;
        }
        submitted.fetch_add(1U, std::memory_order_relaxed);
        queued.fetch_add(1U, std::memory_order_relaxed);

        const std::size_t local_idx = CurrentWorkerIndex();
        if (priority == TaskPriority::Normal && local_idx < deques.size())
        {
            deques[local_idx]->Push(job);
        }
        else
        {
            BoundedQueue& queue = priority == TaskPriority::High ? high : normal;
            if (!queue.Enqueue(job))
            {
                if (queued.fetch_sub(1U, std::memory_order_acq_rel) == 1U)
                {
                    queued.notify_all();
                }
                submitted.fetch_sub(1U, std::memory_order_relaxed);
                dropped.fetch_add(1U, std::memory_order_relaxed);
                active_submits.fetch_sub(1U, std::memory_order_acq_rel);
                TaskCounter* counter = job->raw_counter;
                std::shared_ptr<TaskCounter> owned = std::move(job->owned_counter);
                ReleaseJobNode(job);
                CompleteDroppedJob(counter);
                return false;
            }
        }
        active_submits.fetch_sub(1U, std::memory_order_acq_rel);
        NotifyWorker();
        return true;
    }

    [[nodiscard]] std::size_t CurrentWorkerIndex() const noexcept
    {
        const WorkerSlot& slot = CurrentSlot();
        return slot.pool == this ? slot.index : kExternalWorkerIndex;
    }

    [[nodiscard]] JobNode* TrySteal(std::size_t thief_index) noexcept
    {
        const std::size_t count = deques.size();
        if (count == 0U)
        {
            return nullptr;
        }
        const std::size_t start =
            static_cast<std::size_t>(NextVictimSeed(CurrentSlot().rng)) % count;
        for (std::size_t offset = 0U; offset < count; ++offset)
        {
            const std::size_t victim = (start + offset) % count;
            if (victim == thief_index)
            {
                continue;
            }
            if (JobNode* stolen_job = deques[victim]->Steal(); stolen_job != nullptr)
            {
                stolen.fetch_add(1U, std::memory_order_relaxed);
                return stolen_job;
            }
        }
        return nullptr;
    }

    [[nodiscard]] JobNode* TryPopForWorker(std::size_t worker_index) noexcept
    {
        JobNode* job = nullptr;
        if (high.Dequeue(job))
        {
            return job;
        }
        if (worker_index < deques.size())
        {
            if (JobNode* local = deques[worker_index]->Pop(); local != nullptr)
            {
                return local;
            }
        }
        if (normal.Dequeue(job))
        {
            return job;
        }
        return TrySteal(worker_index);
    }

    [[nodiscard]] bool TryRunOne(std::size_t worker_index) noexcept
    {
        JobNode* job = TryPopForWorker(worker_index);
        if (job == nullptr)
        {
            return false;
        }
        ExecuteJob(job);
        return true;
    }

    void ExecuteJob(JobNode* job) noexcept
    {
        job->task();
        TaskCounter* raw = job->raw_counter;
        std::shared_ptr<TaskCounter> owned = std::move(job->owned_counter);
        ReleaseJobNode(job);
        completed.fetch_add(1U, std::memory_order_release);
        if (queued.fetch_sub(1U, std::memory_order_acq_rel) == 1U)
        {
            queued.notify_all();
        }
        if (raw != nullptr)
        {
            raw->Done(1U);
        }
    }

    void NotifyWorker() noexcept
    {
        wake.fetch_add(1U, std::memory_order_seq_cst);
        if (sleeping_workers.load(std::memory_order_seq_cst) != 0U)
        {
            wake.notify_one();
        }
    }

    void WorkerLoop(std::size_t worker_index)
    {
        core::ConfigureCurrentThreadForBackground();
        WorkerSlot& slot = CurrentSlot();
        slot.pool = this;
        slot.index = worker_index;
        slot.rng = kRngSeedBase ^ static_cast<std::uint32_t>(worker_index + 1U);

        for (;;)
        {
            const std::uint32_t w = wake.load(std::memory_order_seq_cst);
            if (TryRunOne(worker_index))
            {
                continue;
            }
            if (state.load(std::memory_order_acquire) != PoolState::Running)
            {
                if (TryRunOne(worker_index))
                {
                    continue;
                }
                break;
            }
            sleeping_workers.fetch_add(1U, std::memory_order_seq_cst);
            if (wake.load(std::memory_order_seq_cst) == w &&
                state.load(std::memory_order_acquire) == PoolState::Running)
            {
                wake.wait(w, std::memory_order_seq_cst);
            }
            sleeping_workers.fetch_sub(1U, std::memory_order_relaxed);
        }

        slot.pool = nullptr;
        slot.index = kExternalWorkerIndex;
    }

    void Drain()
    {
        while (TryRunOne(kExternalWorkerIndex))
        {
        }
    }

    std::unique_ptr<JobNode[]> job_slots;
    BoundedQueue free_jobs;
    BoundedQueue high;
    BoundedQueue normal;
    std::vector<std::unique_ptr<WorkStealingDeque>> deques;
    alignas(kCacheLineBytes) std::atomic<PoolState> state{PoolState::Running};
    alignas(kCacheLineBytes) std::atomic<std::uint32_t> wake{0};
    alignas(kCacheLineBytes) std::atomic<std::uint32_t> sleeping_workers{0};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> submitted{0};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> completed{0};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> dropped{0};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> queued{0};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> stolen{0};
    alignas(kCacheLineBytes) std::atomic<std::uint32_t> active_submits{0};
    std::vector<std::thread> workers;
};

TaskCounter::~TaskCounter() noexcept
{
    WaitForNotifiers();
}

void TaskCounter::WaitForNotifiers() const noexcept
{
    while (m_notifying.load(std::memory_order_acquire) != 0U)
    {
        std::this_thread::yield();
    }
}

TaskPool::TaskPool(std::size_t worker_count, std::size_t capacity_per_queue)
    : m_impl(std::make_unique<Impl>(worker_count, capacity_per_queue))
{
}

TaskPool::~TaskPool()
{
    Shutdown();
}

bool TaskPool::Submit(Task task, TaskPriority priority) noexcept
{
    if (m_impl->IsShutdown() || !task)
    {
        return false;
    }
    JobNode* job = m_impl->AcquireJobNode();
    if (job == nullptr)
    {
        m_impl->dropped.fetch_add(1U, std::memory_order_relaxed);
        return false;
    }
    job->task = std::move(task);
    return m_impl->SubmitNode(job, priority);
}

bool TaskPool::Submit(Task task, TaskCounter& counter, TaskPriority priority) noexcept
{
    if (m_impl->IsShutdown() || !task)
    {
        return false;
    }
    counter.Add(1U);
    JobNode* job = m_impl->AcquireJobNode();
    if (job == nullptr)
    {
        m_impl->dropped.fetch_add(1U, std::memory_order_relaxed);
        CompleteDroppedJob(&counter);
        return false;
    }
    job->task = std::move(task);
    job->raw_counter = &counter;
    return m_impl->SubmitNode(job, priority);
}

JobHandle TaskPool::SubmitWithHandle(Task task, TaskPriority priority)
{
    if (m_impl->IsShutdown() || !task)
    {
        return {};
    }
    JobNode* job = m_impl->AcquireJobNode();
    if (job == nullptr)
    {
        m_impl->dropped.fetch_add(1U, std::memory_order_relaxed);
        return {};
    }
    auto counter = std::make_shared<TaskCounter>(1U);
    job->task = std::move(task);
    job->raw_counter = counter.get();
    job->owned_counter = counter;
    if (!m_impl->SubmitNode(job, priority))
    {
        return {};
    }
    return JobHandle(std::move(counter));
}

void TaskPool::Wait(const TaskCounter& counter) noexcept
{
    const std::size_t worker_index = m_impl->CurrentWorkerIndex();
    std::uint32_t idle_spins = 0U;
    while (!counter.IsComplete())
    {
        if (m_impl->TryRunOne(worker_index))
        {
            idle_spins = 0U;
            continue;
        }
        if (idle_spins < kWaitSpinBudget)
        {
            ++idle_spins;
            std::this_thread::yield();
            continue;
        }
        const std::uint32_t rem = counter.Remaining();
        if (rem != 0U)
        {
            counter.m_remaining.wait(rem, std::memory_order_acquire);
        }
    }
    counter.WaitForNotifiers();
}

void TaskPool::Wait(const JobHandle& handle) noexcept
{
    if (handle.m_counter != nullptr)
    {
        Wait(*handle.m_counter);
    }
}

void TaskPool::DrainPending() noexcept
{
    // External callers wait until queued transitions to 0 (notified via notify_all on 1 -> 0).
    // If queued is already 0, re-check active_submits so in-flight SubmitNode calls finish.
    const std::size_t worker_index = m_impl->CurrentWorkerIndex();
    for (;;)
    {
        const std::uint64_t q = m_impl->queued.load(std::memory_order_acquire);
        if (q == 0U && m_impl->active_submits.load(std::memory_order_acquire) == 0U)
        {
            return;
        }
        if (m_impl->TryRunOne(worker_index))
        {
            continue;
        }
        if (q != 0U)
        {
            m_impl->queued.wait(q, std::memory_order_acquire);
        }
        else
        {
            std::this_thread::yield();
        }
    }
}

void TaskPool::Shutdown() noexcept
{
    PoolState expected = PoolState::Running;
    if (!m_impl->state.compare_exchange_strong(expected, PoolState::ShuttingDown,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire))
    {
        while (m_impl->state.load(std::memory_order_acquire) == PoolState::ShuttingDown)
        {
            m_impl->state.wait(PoolState::ShuttingDown, std::memory_order_acquire);
        }
        return;
    }

    while (m_impl->active_submits.load(std::memory_order_acquire) != 0U)
    {
        std::this_thread::yield();
    }
    m_impl->wake.fetch_add(1U, std::memory_order_seq_cst);
    m_impl->wake.notify_all();
    for (auto& worker : m_impl->workers)
    {
        if (worker.joinable())
        {
            worker.join();
        }
    }
    m_impl->Drain();
    m_impl->state.store(PoolState::Stopped, std::memory_order_release);
    m_impl->state.notify_all();
}

bool TaskPool::HasWorkers() const noexcept
{
    return !m_impl->workers.empty();
}

bool TaskPool::IsShutdown() const noexcept
{
    return m_impl->IsShutdown();
}

TaskPoolStats TaskPool::Stats() const noexcept
{
    TaskPoolStats stats{};
    stats.submitted = m_impl->submitted.load(std::memory_order_acquire);
    stats.completed = m_impl->completed.load(std::memory_order_acquire);
    stats.dropped = m_impl->dropped.load(std::memory_order_relaxed);
    stats.queued = m_impl->queued.load(std::memory_order_acquire);
    stats.stolen = m_impl->stolen.load(std::memory_order_relaxed);
    stats.workers = m_impl->workers.size();
    return stats;
}

TaskPool& SharedTaskPool() noexcept
{
    static TaskPool s_shared_pool;
    s_shared_pool_initialized.store(true, std::memory_order_release);
    return s_shared_pool;
}

void DrainSharedTaskPool() noexcept
{
    if (!s_shared_pool_initialized.load(std::memory_order_acquire))
    {
        return;
    }
    SharedTaskPool().DrainPending();
}

} // namespace core::jobs
