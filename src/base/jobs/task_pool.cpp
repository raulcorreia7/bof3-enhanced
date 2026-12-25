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

struct WorkerSlot
{
    TaskPool* pool = nullptr;
    std::size_t index = kExternalWorkerIndex;
    std::uint32_t rng = kRngSeedBase;
};

thread_local WorkerSlot s_worker_slot{};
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

TaskPool::BoundedQueue::BoundedQueue(std::size_t requested_capacity)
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

bool TaskPool::BoundedQueue::Enqueue(JobNode* job) noexcept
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

bool TaskPool::BoundedQueue::Dequeue(JobNode*& out) noexcept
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

TaskPool::WorkStealingDeque::RingBuffer::RingBuffer(std::size_t cap)
    : capacity(cap), mask(cap - 1U), slots(std::make_unique<std::atomic<JobNode*>[]>(cap))
{
    for (std::size_t i = 0U; i < cap; ++i)
    {
        slots[i].store(nullptr, std::memory_order_relaxed);
    }
}

void TaskPool::WorkStealingDeque::RingBuffer::Store(std::int64_t index, JobNode* job) const noexcept
{
    slots[static_cast<std::size_t>(index) & mask].store(job, std::memory_order_relaxed);
}

TaskPool::JobNode* TaskPool::WorkStealingDeque::RingBuffer::Load(std::int64_t index) const noexcept
{
    return slots[static_cast<std::size_t>(index) & mask].load(std::memory_order_relaxed);
}

TaskPool::WorkStealingDeque::WorkStealingDeque(std::size_t initial_capacity)
{
    const std::size_t cap =
        std::bit_ceil(std::max<std::size_t>(initial_capacity, kMinDequeCapacity));
    auto buf = std::make_unique<RingBuffer>(cap);
    m_buffer.store(buf.get(), std::memory_order_relaxed);
    m_retired.push_back(std::move(buf));
}

TaskPool::WorkStealingDeque::~WorkStealingDeque() = default;

TaskPool::WorkStealingDeque::RingBuffer*
TaskPool::WorkStealingDeque::Grow(RingBuffer* old_buf, std::int64_t top,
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

void TaskPool::WorkStealingDeque::Push(JobNode* job) noexcept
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

TaskPool::JobNode* TaskPool::WorkStealingDeque::Pop() noexcept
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

TaskPool::JobNode* TaskPool::WorkStealingDeque::Steal() noexcept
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

TaskPool::TaskPool(std::size_t worker_count, std::size_t capacity_per_queue)
    : m_job_slots(std::make_unique<JobNode[]>(ComputeJobPoolCapacity(capacity_per_queue))),
      m_free_jobs(ComputeJobPoolCapacity(capacity_per_queue)), m_high(capacity_per_queue),
      m_normal(capacity_per_queue)
{
    const std::size_t pool_capacity = m_free_jobs.Capacity();
    for (std::size_t i = 0U; i < pool_capacity; ++i)
    {
        (void)m_free_jobs.Enqueue(&m_job_slots[i]);
    }
    if (worker_count == 0U)
    {
        const unsigned int hardware = AvailableHardwareThreads();
        const std::size_t available = hardware > 1U ? static_cast<std::size_t>(hardware - 1U) : 1U;
        worker_count =
            std::clamp<std::size_t>(available > 2U ? available - 1U : 1U, 1U, kMaxDefaultWorkers);
    }
    m_deques.reserve(worker_count);
    for (std::size_t i = 0; i < worker_count; ++i)
    {
        m_deques.push_back(std::make_unique<WorkStealingDeque>(kMinDequeCapacity));
    }
    m_workers.reserve(worker_count);
    for (std::size_t i = 0; i < worker_count; ++i)
    {
        m_workers.emplace_back([this, i] { WorkerLoop(i); });
    }
}

TaskPool::~TaskPool()
{
    Shutdown();
}

TaskPool::JobNode* TaskPool::AcquireJobNode() noexcept
{
    JobNode* job = nullptr;
    return m_free_jobs.Dequeue(job) ? job : nullptr;
}

void TaskPool::ReleaseJobNode(JobNode* job) noexcept
{
    if (job == nullptr)
    {
        return;
    }
    job->task = {};
    job->raw_counter = nullptr;
    job->owned_counter.reset();
    (void)m_free_jobs.Enqueue(job);
}

bool TaskPool::Submit(Task task, TaskPriority priority) noexcept
{
    if (IsShutdown() || !task)
    {
        return false;
    }
    JobNode* job = AcquireJobNode();
    if (job == nullptr)
    {
        m_dropped.fetch_add(1U, std::memory_order_relaxed);
        return false;
    }
    job->task = std::move(task);
    return SubmitNode(job, priority);
}

bool TaskPool::Submit(Task task, TaskCounter& counter, TaskPriority priority) noexcept
{
    if (IsShutdown() || !task)
    {
        return false;
    }
    counter.Add(1U);
    JobNode* job = AcquireJobNode();
    if (job == nullptr)
    {
        m_dropped.fetch_add(1U, std::memory_order_relaxed);
        CompleteDroppedJob(&counter);
        return false;
    }
    job->task = std::move(task);
    job->raw_counter = &counter;
    return SubmitNode(job, priority);
}

JobHandle TaskPool::SubmitWithHandle(Task task, TaskPriority priority)
{
    if (IsShutdown() || !task)
    {
        return {};
    }
    JobNode* job = AcquireJobNode();
    if (job == nullptr)
    {
        m_dropped.fetch_add(1U, std::memory_order_relaxed);
        return {};
    }
    auto counter = std::make_shared<TaskCounter>(1U);
    job->task = std::move(task);
    job->raw_counter = counter.get();
    job->owned_counter = counter;
    if (!SubmitNode(job, priority))
    {
        return {};
    }
    return JobHandle(std::move(counter));
}

bool TaskPool::SubmitNode(JobNode* job, TaskPriority priority) noexcept
{
    m_active_submits.fetch_add(1U, std::memory_order_acq_rel);
    if (m_state.load(std::memory_order_acquire) != PoolState::Running)
    {
        m_active_submits.fetch_sub(1U, std::memory_order_acq_rel);
        TaskCounter* counter = job->raw_counter;
        std::shared_ptr<TaskCounter> owned = std::move(job->owned_counter);
        ReleaseJobNode(job);
        CompleteDroppedJob(counter);
        return false;
    }
    m_submitted.fetch_add(1U, std::memory_order_relaxed);
    m_queued.fetch_add(1U, std::memory_order_relaxed);

    const std::size_t local_idx = CurrentWorkerIndex();
    if (priority == TaskPriority::Normal && local_idx < m_deques.size())
    {
        m_deques[local_idx]->Push(job);
    }
    else
    {
        BoundedQueue& queue = priority == TaskPriority::High ? m_high : m_normal;
        if (!queue.Enqueue(job))
        {
            if (m_queued.fetch_sub(1U, std::memory_order_acq_rel) == 1U)
            {
                m_queued.notify_all();
            }
            m_submitted.fetch_sub(1U, std::memory_order_relaxed);
            m_dropped.fetch_add(1U, std::memory_order_relaxed);
            m_active_submits.fetch_sub(1U, std::memory_order_acq_rel);
            TaskCounter* counter = job->raw_counter;
            std::shared_ptr<TaskCounter> owned = std::move(job->owned_counter);
            ReleaseJobNode(job);
            CompleteDroppedJob(counter);
            return false;
        }
    }
    m_active_submits.fetch_sub(1U, std::memory_order_acq_rel);
    NotifyWorker();
    return true;
}

std::size_t TaskPool::CurrentWorkerIndex() const noexcept
{
    return s_worker_slot.pool == this ? s_worker_slot.index : kExternalWorkerIndex;
}

TaskPool::JobNode* TaskPool::TrySteal(std::size_t thief_index) noexcept
{
    const std::size_t count = m_deques.size();
    if (count == 0U)
    {
        return nullptr;
    }
    const std::size_t start = static_cast<std::size_t>(NextVictimSeed(s_worker_slot.rng)) % count;
    for (std::size_t offset = 0U; offset < count; ++offset)
    {
        const std::size_t victim = (start + offset) % count;
        if (victim == thief_index)
        {
            continue;
        }
        if (JobNode* stolen = m_deques[victim]->Steal(); stolen != nullptr)
        {
            m_stolen.fetch_add(1U, std::memory_order_relaxed);
            return stolen;
        }
    }
    return nullptr;
}

TaskPool::JobNode* TaskPool::TryPopForWorker(std::size_t worker_index) noexcept
{
    JobNode* job = nullptr;
    if (m_high.Dequeue(job))
    {
        return job;
    }
    if (worker_index < m_deques.size())
    {
        if (JobNode* local = m_deques[worker_index]->Pop(); local != nullptr)
        {
            return local;
        }
    }
    if (m_normal.Dequeue(job))
    {
        return job;
    }
    return TrySteal(worker_index);
}

bool TaskPool::TryRunOne(std::size_t worker_index) noexcept
{
    JobNode* job = TryPopForWorker(worker_index);
    if (job == nullptr)
    {
        return false;
    }
    ExecuteJob(job);
    return true;
}

void TaskPool::ExecuteJob(JobNode* job) noexcept
{
    job->task();
    TaskCounter* raw = job->raw_counter;
    std::shared_ptr<TaskCounter> owned = std::move(job->owned_counter);
    ReleaseJobNode(job);
    m_completed.fetch_add(1U, std::memory_order_release);
    if (m_queued.fetch_sub(1U, std::memory_order_acq_rel) == 1U)
    {
        m_queued.notify_all();
    }
    if (raw != nullptr)
    {
        raw->Done(1U);
    }
}

void TaskPool::Wait(const TaskCounter& counter) noexcept
{
    const std::size_t worker_index = CurrentWorkerIndex();
    std::uint32_t idle_spins = 0U;
    while (!counter.IsComplete())
    {
        if (TryRunOne(worker_index))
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

void TaskPool::NotifyWorker() noexcept
{
    m_wake.fetch_add(1U, std::memory_order_seq_cst);
    if (m_sleeping_workers.load(std::memory_order_seq_cst) != 0U)
    {
        m_wake.notify_one();
    }
}

void TaskPool::WorkerLoop(std::size_t worker_index)
{
    core::ConfigureCurrentThreadForBackground();
    s_worker_slot.pool = this;
    s_worker_slot.index = worker_index;
    s_worker_slot.rng = kRngSeedBase ^ static_cast<std::uint32_t>(worker_index + 1U);

    for (;;)
    {
        const std::uint32_t wake = m_wake.load(std::memory_order_seq_cst);
        if (TryRunOne(worker_index))
        {
            continue;
        }
        if (m_state.load(std::memory_order_acquire) != PoolState::Running)
        {
            if (TryRunOne(worker_index))
            {
                continue;
            }
            break;
        }
        m_sleeping_workers.fetch_add(1U, std::memory_order_seq_cst);
        if (m_wake.load(std::memory_order_seq_cst) == wake &&
            m_state.load(std::memory_order_acquire) == PoolState::Running)
        {
            m_wake.wait(wake, std::memory_order_seq_cst);
        }
        m_sleeping_workers.fetch_sub(1U, std::memory_order_relaxed);
    }

    s_worker_slot.pool = nullptr;
    s_worker_slot.index = kExternalWorkerIndex;
}

void TaskPool::Drain()
{
    while (TryRunOne(kExternalWorkerIndex))
    {
    }
}

void TaskPool::DrainPending() noexcept
{
    // External callers wait until m_queued transitions to 0 (notified via notify_all on 1 -> 0).
    // If m_queued is already 0, re-check m_active_submits so in-flight SubmitNode calls finish.
    const std::size_t worker_index = CurrentWorkerIndex();
    for (;;)
    {
        const std::uint64_t q = m_queued.load(std::memory_order_acquire);
        if (q == 0U && m_active_submits.load(std::memory_order_acquire) == 0U)
        {
            return;
        }
        if (TryRunOne(worker_index))
        {
            continue;
        }
        if (q != 0U)
        {
            m_queued.wait(q, std::memory_order_acquire);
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
    if (!m_state.compare_exchange_strong(expected, PoolState::ShuttingDown,
                                         std::memory_order_acq_rel, std::memory_order_acquire))
    {
        while (m_state.load(std::memory_order_acquire) == PoolState::ShuttingDown)
        {
            m_state.wait(PoolState::ShuttingDown, std::memory_order_acquire);
        }
        return;
    }

    while (m_active_submits.load(std::memory_order_acquire) != 0U)
    {
        std::this_thread::yield();
    }
    m_wake.fetch_add(1U, std::memory_order_seq_cst);
    m_wake.notify_all();
    for (auto& worker : m_workers)
    {
        if (worker.joinable())
        {
            worker.join();
        }
    }
    Drain();
    m_state.store(PoolState::Stopped, std::memory_order_release);
    m_state.notify_all();
}

TaskPoolStats TaskPool::Stats() const noexcept
{
    TaskPoolStats stats{};
    stats.submitted = m_submitted.load(std::memory_order_acquire);
    stats.completed = m_completed.load(std::memory_order_acquire);
    stats.dropped = m_dropped.load(std::memory_order_relaxed);
    stats.queued = m_queued.load(std::memory_order_acquire);
    stats.stolen = m_stolen.load(std::memory_order_relaxed);
    stats.workers = m_workers.size();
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
